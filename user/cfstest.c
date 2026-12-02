#include "kernel/types.h"
#include "kernel/pstat.h"
#include "user/user.h"

#define MAXCHILDREN   8
#define TEST_DURATION 300

struct child_result {
  int pid;
  struct pstat stats;
};

static int
run_workload(int duration)
{
  int start = uptime();
  volatile uint64 x = 0;
  while (uptime() - start < duration) {
    x += 1;
  }
  return x;
}

static int
run_test(const char *name, int weights[], int n, int duration, int sleepy_index,
         struct child_result results[])
{
  int start_pipe[2];

  if (n > MAXCHILDREN || n <= 0) {
    printf("Invalid number of children\n");
    return -1;
  }

  printf("\n================================\n");
  printf("Test: %s\n", name);
  printf("================================\n");

  if (pipe(start_pipe) < 0) {
    printf("pipe failed\n");
    return -1;
  }

  for (int i = 0; i < n; i++) {
    int pid = fork();

    if (pid < 0) {
      printf("fork failed\n");
      close(start_pipe[0]);
      close(start_pipe[1]);
      return -1;
    }

    if (pid == 0) {
      char token;

      close(start_pipe[1]);

      if (setweight(weights[i]) < 0) {
        printf("setweight failed\n");
        exit(1);
      }

      if (read(start_pipe[0], &token, 1) != 1) {
        printf("start barrier failed\n");
        exit(1);
      }

      close(start_pipe[0]);

      if (i == sleepy_index) {
        run_workload(duration / 4);
        pause(duration / 2);
        run_workload(duration / 4);
      } else {
        run_workload(duration);
      }

      exit(0);
    }
  }

  close(start_pipe[0]);

  for (int i = 0; i < n; i++) {
    char token = 'S';

    if (write(start_pipe[1], &token, 1) != 1) {
      printf("Failed to release child %d\n", i);
      close(start_pipe[1]);
      return -1;
    }
  }

  close(start_pipe[1]);

  for (int i = 0; i < n; i++) {
    int status;
    results[i].pid = waitstat(&status, &results[i].stats);
  }

  uint64 total_ticks = 0;

  for (int i = 0; i < n; i++)
    total_ticks += results[i].stats.run_ticks;

  printf("\nResults:\n");
  printf("PID\tWeight\tRun ticks\tCPU share\tvruntime\n");

  for (int i = 0; i < n; i++) {
    int share = 0;

    if (total_ticks > 0) {
      share = (int)(results[i].stats.run_ticks * 100 / total_ticks);
    }

    printf("%d\t%d\t%d\t\t%d%%\t\t%d\n", results[i].pid, weights[i],
           (int)results[i].stats.run_ticks, share,
           (int)results[i].stats.vruntime);
  }

  return 0;
}

static int
check_weighted_fairness(struct child_result results[], int weights[], int n,
                        int tolerance)
{
  uint64 total_ticks = 0;
  int total_weight = 0;
  int passed = 1;

  for (int i = 0; i < n; i++) {
    total_ticks += results[i].stats.run_ticks;
    total_weight += weights[i];
  }

  if (total_ticks == 0 || total_weight == 0)
    return 0;

  printf("\nFairness evaluation:\n");

  for (int i = 0; i < n; i++) {
    int actual = (int)(results[i].stats.run_ticks * 100 / total_ticks);
    int expected = weights[i] * 100 / total_weight;
    int difference = actual- expected;

    if (difference < 0)
      difference = -difference;

    printf("Weight %d: expected %d%%, actual %d%%, "
           "difference %d%%\n",
           weights[i], expected, actual, difference);

    if (difference > tolerance)
      passed = 0;
  }

  return passed;
}

int
main(void)
{
  struct child_result results[MAXCHILDREN];

  {
    int weights[] = {1024};

    if (run_test("Single process", weights, 1, TEST_DURATION, -1, results) < 0)
      exit(1);

    if (results[0].stats.run_ticks > 0)
      printf("PASS: process received CPU time\n");
    else
      printf("FAIL: process received no CPU time\n");
  }

  {
    int weights[] = {1024, 1024, 1024};

    if (run_test("Equal-weight fairness", weights, 3, TEST_DURATION, -1,
                 results) < 0)
      exit(1);

    if (check_weighted_fairness(results, weights, 3, 5))
      printf("PASS: equal-weight fairness\n");
    else
      printf("FAIL: equal-weight fairness\n");
  }

  {
    int weights[] = {2048, 1024, 512};

    if (run_test("Weighted fairness", weights, 3, TEST_DURATION, -1, results) <
        0)
      exit(1);

    if (check_weighted_fairness(results, weights, 3, 5))
      printf("PASS: weighted fairness\n");
    else
      printf("FAIL: weighted fairness\n");
  }

  {
    int weights[] = {1024, 1024, 1024};

    if (run_test("Wakeup fairness", weights, 3, TEST_DURATION, 2, results) < 0)
      exit(1);

    int passed = 1;

    for (int i = 0; i < 3; i++) {
      if (results[i].stats.run_ticks == 0)
        passed = 0;
    }

    int sleepy_index = 2;
    uint64 min_vruntime = ~0ULL;
    for (int i = 0; i < 3; i++) {
      if (i == sleepy_index) continue;
      if (results[i].stats.vruntime < min_vruntime)
        min_vruntime = results[i].stats.vruntime;
    }

    uint64 difference = results[sleepy_index].stats.vruntime - min_vruntime;

    if (difference < 0)
      difference = -difference;

    if (difference > 5 * results[sleepy_index].stats.vruntime / 100)
      passed = 0;

    if (passed)
      printf("PASS: All processes received CPU time and vruntime is fair\n");
    else
      printf("FAIL: At least 1 process receive no CPU time or vruntime isn't fair\n");
  }

  {
    int weights[] = {1024, 1024, 1024, 1024, 1024};

    if (run_test("Five-process stress test", weights, 5, TEST_DURATION, -1,
                 results) < 0)
      exit(1);

    if (check_weighted_fairness(results, weights, 5, 5))
      printf("PASS: stress-test fairness\n");
    else
      printf("FAIL: stress-test fairness\n");
  }

  printf("\nAll CFS tests completed.\n");
  exit(0);
}
