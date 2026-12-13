// schedbench: one benchmark for the RR, CFS and lottery builds.
// Usage: schedbench equal|skewed|starve|mixed|io|all [runs]
// Shares are given as "share units": lottery tickets = share,
// CFS weight = share * 1024 / 10 (10 units = default weight 1024).
// RR ignores shares. All children are forked first and wait on a pipe,
// then the parent releases them at the same tick.
#include "kernel/types.h"
#include "kernel/pstat.h"
#include "user/user.h"

#define MAXC 10
#define WINDOW 300
#define BLOCK 100000

// Every build has both syscalls; each scheduler only reads its own field.
static void
setshare(int s)
{
  setweight(s * 1024 / 10);
  settickets(s);
}

static void
spin(int blocks)
{
  volatile uint64 x = 0;
  for(int b = 0; b < blocks; ++b)
    for(int i = 0; i < BLOCK; ++i)
      x += i;
}

static void
fixed2(int v)
{
  if(v < 0) {
    printf("-");
    v = -v;
  }
  printf("%d.%d%d", v / 100, (v / 10) % 10, v % 10);
}

// rec layout sent child -> parent
struct rec { int idx, work, first, done, iters, lat; };

// kind: 0 = spin until end tick, 1 = do `amount` blocks, 2 = io loop until end tick
static void
child(int idx, int share, int kind, int amount, int gofd, int wfd)
{
  struct rec r = { idx, 0, 0, 0, 0, 0 };
  int go[2];
  setshare(share);
  if(read(gofd, go, sizeof(go)) != sizeof(go))
    exit(1);
  r.first = uptime() - go[0];           // response: ticks from release to first run
  if(kind == 0) {
    while(uptime() < go[1]) {
      spin(1);
      ++r.work;
    }
  } else if(kind == 1) {
    spin(amount);
    r.work = amount;
  } else {
    while(uptime() < go[1]) {
      spin(amount);                      // short CPU burst
      r.work += amount;
      int t0 = uptime();
      pause(1);                          // "I/O": block for one tick
      r.lat += uptime() - t0 - 1;        // extra ticks waiting to run again
      ++r.iters;
    }
  }
  r.done = uptime() - go[0];            // turnaround from release
  write(wfd, &r, sizeof(r));
  exit(0);
}

struct res { struct rec r[MAXC]; struct pstat st[MAXC]; int n; };

static void
run(int n, int *share, int *kind, int *amount, int window, struct res *out)
{
  int fds[2], gp[2], pids[MAXC];
  pipe(fds); pipe(gp);
  for(int i = 0; i < n; ++i) {
    int pid = fork();
    if(pid == 0) {
      close(fds[0]); close(gp[1]);
      child(i, share[i], kind[i], amount[i], gp[0], fds[1]);
    }
    pids[i] = pid;
  }
  close(fds[1]); close(gp[0]);
  pause(2);                               // let every child block on the pipe
  int go[2];
  go[0] = uptime();
  go[1] = go[0] + window;
  for(int i = 0; i < n; ++i)
    write(gp[1], go, sizeof(go));
  close(gp[1]);
  for(int i = 0; i < n; ++i) {
    struct rec r;
    read(fds[0], &r, sizeof(r));
    out->r[r.idx] = r;
  }
  close(fds[0]);
  for(int i = 0; i < n; ++i) {
    struct pstat s; int status;
    int pid = waitstat(&status, &s);
    for(int j = 0; j < n; ++j)
      if(pids[j] == pid)
        out->st[j] = s;
  }
  out->n = n;
}

// Shares workloads: CPU-bound children for a fixed window.
static void
shares(char *name, int n, int *share, int window)
{
  int kind[MAXC] = {0}, amount[MAXC] = {0};
  struct res R;
  run(n, share, kind, amount, window, &R);
  int tw = 0, ts = 0, sw = 0;
  for(int i = 0; i < n; ++i) {
    tw += R.r[i].work;
    ts += share[i];
    sw += (int)R.st[i].sched_count;
  }
  printf("== %s window=%d ==\n", name, window);
  printf("idx share work target%% cpu%% err run_ticks max_wait dispatches\n");
  int worst = 0;
  uint64 num = 0, den = 0;  // Jain index on work/share (scaled)
  for(int i = 0; i < n; ++i) {
    int t = share[i] * 10000 / ts;
    int c = tw ? ((uint64)R.r[i].work * 10000 / tw) : 0;
    int e = c - t;
    if((e < 0 ? -e : e) > worst)
      worst = e < 0 ? -e : e;
    uint64 x = (uint64)R.r[i].work * 100 / share[i];
    num += x; den += x * x;
    printf("%d %d %d ", i, share[i], R.r[i].work); fixed2(t); printf(" "); fixed2(c);
    printf(" "); fixed2(e); printf(" %d %d %d\n", (int)R.st[i].run_ticks,
           (int)R.st[i].max_wait, (int)R.st[i].sched_count);
  }
  int jain = den ? (int)(num * num * 10000 / (n * den)) : 0;
  printf("SUMMARY %s total_work=%d worst_err=", name, tw); fixed2(worst);
  printf(" jain="); fixed2(jain); printf(" dispatches=%d\n", sw);
}

// Job sizes are fixed in blocks so every scheduler gets identical work.
// BPT is about one tick of CPU on our QEMU host (RR/CFS measured 370-380).
#define BPT 350

// Blocks of work the parent completes per tick while running alone
// (reported only: shows how much of the CPU one runnable process gets).
static int
calibrate(void)
{
  int t = uptime() + 1, b = 0;
  while(uptime() < t)
    ;
  t += 10;
  while(uptime() < t) {
    spin(1);
    ++b;
  }
  return b / 10 > 0 ? b / 10 : 1;
}

static void
mixed(void)
{
  int solo = calibrate(), bpt = BPT;
  int n = 6;
  int share[MAXC] = {10,10,10,10,10,10}, kind[MAXC] = {1,1,1,1,1,1};
  int amount[MAXC] = { 40*bpt, 40*bpt, 4*bpt, 4*bpt, 4*bpt, 4*bpt }; // 2 long, 4 short
  struct res R;
  run(n, share, kind, amount, 0, &R);
  printf("== mixed: 2 long (%d ticks solo) + 4 short (%d ticks solo), solo_blocks_per_tick=%d ==\n", 40*bpt, 4*bpt, solo);
  printf("idx type turnaround response dispatches\n");
  int tl = 0, ts = 0, rl = 0, rs = 0, mk = 0, sw = 0;
  for(int i = 0; i < n; ++i) {
    int L = i < 2;
    printf("%d %s %d %d %d\n", i, L ? "long" : "short", R.r[i].done, R.r[i].first, (int)R.st[i].sched_count);
    if(L) {
      tl += R.r[i].done;
      rl += R.r[i].first;
    } else {
      ts += R.r[i].done;
      rs += R.r[i].first;
    }
    if(R.r[i].done > mk)
      mk = R.r[i].done;
    sw += (int)R.st[i].sched_count;
  }
  printf("SUMMARY mixed avg_turn_short="); fixed2(ts * 100 / 4);
  printf(" avg_turn_long="); fixed2(tl * 100 / 2);
  printf(" avg_turn_all="); fixed2((ts + tl) * 100 / 6);
  printf(" avg_resp="); fixed2((rs + rl) * 100 / 6);
  printf(" makespan=%d throughput_jobs_per_100ticks=", mk); fixed2(n * 10000 / (mk ? mk : 1));
  printf(" dispatches=%d\n", sw);
}

static void
ioload(char *name, int ncpu, int nio)
{
  int solo = calibrate(), bpt = BPT;
  int burst = bpt / 10 > 0 ? bpt / 10 : 1;  // about 0.1 tick of CPU per I/O
  int n = ncpu + nio;
  int share[MAXC], kind[MAXC], amount[MAXC];
  for(int i = 0; i < n; ++i) {
    share[i] = 10;
    kind[i] = i < ncpu ? 0 : 2;
    amount[i] = i < ncpu ? 0 : burst;
  }
  struct res R;
  run(n, share, kind, amount, WINDOW, &R);
  printf("== %s: %d CPU-bound + %d I/O-bound (burst=%d blocks, pause 1), window=%d, solo_blocks_per_tick=%d ==\n", name, ncpu, nio, burst, WINDOW, solo);
  printf("idx type work io_iters avg_extra_wait_x100 dispatches\n");
  int it = 0, lat = 0, cw = 0;
  for(int i = 0; i < n; ++i) {
    int isio = i >= ncpu;
    int al = R.r[i].iters ? R.r[i].lat * 100 / R.r[i].iters : 0;
    printf("%d %s %d %d %d %d\n", i, isio ? "io" : "cpu", R.r[i].work, R.r[i].iters, al, (int)R.st[i].sched_count);
    if(isio) {
      it += R.r[i].iters;
      lat += R.r[i].lat;
    } else {
      cw += R.r[i].work;
    }
  }
  printf("SUMMARY %s io_iters=%d avg_io_extra_wait=", name, it); fixed2(it ? lat * 100 / it : 0);
  printf(" cpu_work=%d\n", cw);
}

static int
one(char *w)
{
  if(!strcmp(w, "equal")) {
    int s[] = {10,10,10};
    shares("equal", 3, s, WINDOW);
  } else if(!strcmp(w, "skewed")) {
    int s[] = {30,20,10};
    shares("skewed", 3, s, WINDOW);
  } else if(!strcmp(w, "starve")) {
    int s[] = {1,10,10,10};
    shares("starve", 4, s, WINDOW);
  } else if(!strcmp(w, "mixed")) {
    mixed();
  } else if(!strcmp(w, "io")) {
    ioload("io", 2, 2);
  } else if(!strcmp(w, "many")) {
    int s[] = {10,10,10,10,10,10,10,10,10,10};
    shares("many", 10, s, WINDOW);
  } else if(!strcmp(w, "ratio4")) {
    int s[] = {10,20,30,40};
    shares("ratio4", 4, s, WINDOW);
  } else if(!strcmp(w, "ratio118")) {
    int s[] = {10,10,80};
    shares("ratio118", 3, s, WINDOW);
  } else if(!strcmp(w, "ioheavy")) {
    ioload("ioheavy", 2, 6);
  } else if(!strcmp(w, "skewed100")) {
    int s[] = {30,20,10};
    shares("skewed100", 3, s, 100);
  } else if(!strcmp(w, "skewed1000")) {
    int s[] = {30,20,10};
    shares("skewed1000", 3, s, 1000);
  } else if(!strcmp(w, "skewed3000")) {
    int s[] = {30,20,10};
    shares("skewed3000", 3, s, 3000);
  } else {
    printf("unknown workload %s\n", w);
    return -1;
  }
  return 0;
}

// Run each workload in the list once, printing a RUN marker before each.
static void
runlist(char **list, int count, int r)
{
  for(int k = 0; k < count; ++k) {
    printf("RUN %d\n", r);
    one(list[k]);
  }
}

int
main(int argc, char *argv[])
{
  static char *mainw[] = { "equal", "skewed", "starve", "mixed", "io" };
  static char *extraw[] = { "many", "ratio4", "ratio118", "ioheavy" };
  static char *sweepw[] = { "skewed100", "skewed1000" };
  if(argc < 2) {
    printf("usage: schedbench <workload>|main|extra|sweep|all [runs]\n");
    printf("workloads: equal skewed starve mixed io many ratio4 ratio118 ioheavy\n");
    printf("           skewed100 skewed1000 skewed3000\n");
    exit(1);
  }
  int runs = argc > 2 ? atoi(argv[2]) : 1;
  if(runs < 1)
    runs = 1;
  for(int r = 1; r <= runs; ++r) {
    if(!strcmp(argv[1], "main")) {
      runlist(mainw, 5, r);
    } else if(!strcmp(argv[1], "extra")) {
      runlist(extraw, 4, r);
    } else if(!strcmp(argv[1], "sweep")) {
      runlist(sweepw, 2, r);
    } else if(!strcmp(argv[1], "all")) {
      runlist(mainw, 5, r);
      runlist(extraw, 4, r);
    } else {
      printf("RUN %d\n", r);
      if(one(argv[1]) < 0)
        exit(1);
    }
  }
  printf("DONE\n");
  exit(0);
}