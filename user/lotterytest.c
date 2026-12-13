#include "kernel/types.h"
#include "kernel/pstat.h"
#include "user/user.h"

#define MAXCHILD 8
#define DEFAULT_WINDOW 300
#define TOLERANCE 1000 // 10 percentage points, in hundredths of a percent

static int window = DEFAULT_WINDOW;
static struct pstat last[MAXCHILD];
static int last_work; // work count of the first child of the last test

// xv6 printf has no %f: print v/100 with two decimals.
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
child(int idx, int tickets, int gofd, int wfd)
{
  if (settickets(tickets) != 0) {
    printf("settickets(%d) failed\n", tickets);
    exit(1);
  }
  int end;
  if (read(gofd, &end, sizeof(end)) != sizeof(end)) // wait for the go signal
    exit(1);

  volatile uint64 x = 0;
  int work = 0; // completed blocks of 100000 additions
  while (uptime() < end) {
    for (int i = 0; i < 100000; i++)
      x += i;
    work++;
  }
  int rec[2] = { idx, work };
  write(wfd, rec, sizeof(rec)); // one small write is atomic on a pipe
  exit(0);
}

// Returns the largest |cpu share - ticket share| in hundredths of a percent.
static int
run_test(char *name, int n, int *tickets)
{
  int pids[MAXCHILD];
  int work[MAXCHILD];
  struct pstat st[MAXCHILD];
  int fds[2];
  int go[2];

  printf("\n=== %s (%d children, %d ticks) ===\n", name, n, window);

  if (pipe(fds) < 0 || pipe(go) < 0) {
    printf("pipe failed\n");
    exit(1);
  }

  for (int i = 0; i < n; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      close(fds[0]);
      close(go[1]);
      child(i, tickets[i], go[0], fds[1]);
    }
    pids[i] = pid;
  }
  close(fds[1]);
  close(go[0]);

  // Everyone exists and is waiting: open the window for all at once.
  int end = uptime() + window;
  for (int i = 0; i < n; i++)
    write(go[1], &end, sizeof(end));
  close(go[1]);

  // Each child sends {index, work} before exiting. Records can arrive in
  // any order, so the child's index travels with its count.
  for (int i = 0; i < n; i++) {
    int rec[2];
    if (read(fds[0], rec, sizeof(rec)) != sizeof(rec)) {
      printf("read failed\n");
      exit(1);
    }
    work[rec[0]] = rec[1];
  }
  close(fds[0]);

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

  int total_tickets = 0, total_work = 0;
  for (int i = 0; i < n; i++) {
    total_tickets += tickets[i];
    total_work += work[i];
  }

  printf("pid tickets work ticket%% cpu%% diff run_ticks max_wait\n");
  int worst = 0;
  for (int i = 0; i < n; i++) {
    int tshare = tickets[i] * 10000 / total_tickets;
    int cshare = total_work ? work[i] * 10000 / total_work : 0;
    int diff = cshare - tshare;
    if ((diff < 0 ? -diff : diff) > worst)
      worst = diff < 0 ? -diff : diff;
    printf("%d %d %d ", (int)st[i].pid, (int)st[i].tickets, work[i]);
    fixed2(tshare);
    printf(" ");
    fixed2(cshare);
    printf(" ");
    fixed2(diff);
    printf(" %d %d\n", (int)st[i].run_ticks, (int)st[i].max_wait);
    last[i] = st[i];
  }
  last_work = work[0];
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

// A 1-ticket child against three 10-ticket children must still run.
static void
test_starve(void)
{
  int t[] = { 1, 10, 10, 10 };
  run_test("Starvation check 1:10:10:10", 4, t);
  printf("%s: 1-ticket child completed %d work blocks, longest wait %d\n",
         last_work > 0 ? "PASS" : "FAIL", last_work,
         (int)last[0].max_wait);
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

  settickets(1000); // parent sleeps during measurement; just forks fast
  if (!strcmp(which, "equal") || !strcmp(which, "all"))
    test_equal();
  if (!strcmp(which, "skewed") || !strcmp(which, "all"))
    test_skewed();
  if (!strcmp(which, "starve") || !strcmp(which, "all"))
    test_starve();
  exit(0);
}