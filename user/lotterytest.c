#include "kernel/types.h"
#include "kernel/pstat.h"
#include "user/user.h"

#define MAXCHILD 8
#define DEFAULT_WINDOW 300
#define START_DELAY 5
#define TOLERANCE 1000 // 10 percentage points, in hundredths of a percent

static int window = DEFAULT_WINDOW;
static struct pstat last[MAXCHILD];

static void
fixed2(int v)
{
  if (v < 0) {
    printf("-");
    v = -v;
  }
  printf("%d.%d%d", v / 100, (v / 10) % 10, v % 10);
}

static void
child(int tickets, int start, int end)
{
  if (settickets(tickets) != 0) {
    printf("settickets(%d) failed\n", tickets);
    exit(1);
  }
  int now = uptime();
  if (start > now)
    pause(start - now);

  volatile uint64 x = 0;
  while (uptime() < end)
    for (int i = 0; i < 100000; i++)
      x += i;
  exit(0);
}

// Returns the largest |cpu share - ticket share| in hundredths of a percent.
static int
run_test(char *name, int n, int *tickets)
{
  int pids[MAXCHILD];
  struct pstat st[MAXCHILD];
  int start = uptime() + START_DELAY;
  int end = start + window;

  printf("\n=== %s (%d children, %d ticks) ===\n", name, n, window);

  for (int i = 0; i < n; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      exit(1);
    }
    if (pid == 0)
      child(tickets[i], start, end);
    pids[i] = pid;
  }

  for (int done = 0; done < n; done++) {
    struct pstat s;
    int status;
    int pid = waitstat(&status, &s);
    if (pid < 0) {
      printf("waitstat failed\n");
      exit(1);
    }
    for (int i = 0; i < n; i++)
      if (pids[i] == pid)
        st[i] = s;
  }

  int total_tickets = 0, total_run = 0;
  for (int i = 0; i < n; i++) {
    total_tickets += tickets[i];
    total_run += (int)st[i].run_ticks;
  }

  printf("pid tickets run_ticks ticket%% cpu%% diff max_wait\n");
  int worst = 0;
  for (int i = 0; i < n; i++) {
    int tshare = tickets[i] * 10000 / total_tickets;
    int cshare = total_run ? (int)st[i].run_ticks * 10000 / total_run : 0;
    int diff = cshare - tshare;
    if ((diff < 0 ? -diff : diff) > worst)
      worst = diff < 0 ? -diff : diff;
    printf("%d %d %d ", (int)st[i].pid, (int)st[i].tickets,
           (int)st[i].run_ticks);
    fixed2(tshare);
    printf(" ");
    fixed2(cshare);
    printf(" ");
    fixed2(diff);
    printf(" %d\n", (int)st[i].max_wait);
    last[i] = st[i];
  }
  return worst;
}

static void
test_equal(void)
{
  int t[] = { 10, 10, 10 };
  int worst = run_test("Equal tickets 10:10:10", 3, t);
  printf("%s: each child within 10 points of 33.33%%\n",
         worst <= TOLERANCE ? "PASS" : "FAIL");
}

static void
test_skewed(void)
{
  int t[] = { 30, 20, 10 };
  int worst = run_test("Skewed tickets 30:20:10", 3, t);
  printf("%s: shares within 10 points of ticket shares\n",
         worst <= TOLERANCE ? "PASS" : "FAIL");
}

// A 1-ticket child against three 10-ticket children must run.
static void
test_starve(void)
{
  int t[] = { 1, 10, 10, 10 };
  run_test("Starvation check 1:10:10:10", 4, t);
  printf("%s: 1-ticket child ran %d ticks, longest wait %d\n",
         last[0].run_ticks > 0 ? "PASS" : "FAIL",
         (int)last[0].run_ticks, (int)last[0].max_wait);
}

int
main(int argc, char *argv[])
{
  char *which = argc > 1 ? argv[1] : "all";
  if (argc > 2)
    window = atoi(argv[2]);
  if (window <= 0)
    window = DEFAULT_WINDOW;

  if (strcmp(which, "equal") && strcmp(which, "skewed") &&
      strcmp(which, "starve") && strcmp(which, "all")) {
    printf("usage: lotterytest [equal|skewed|starve|all] [window_ticks]\n");
    exit(1);
  }

  settickets(1000); // parent sleeps during measurement, just forks fast
  if (!strcmp(which, "equal") || !strcmp(which, "all"))
    test_equal();
  if (!strcmp(which, "skewed") || !strcmp(which, "all"))
    test_skewed();
  if (!strcmp(which, "starve") || !strcmp(which, "all"))
    test_starve();

  printf("\nLottery tests completed.\n");
  exit(0);
}