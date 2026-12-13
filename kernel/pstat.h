#include "types.h"

#ifndef PSTAT_H
#define PSTAT_H

struct pstat {
  uint64 pid;
  uint64 arrival;
  uint64 first_run;
  uint64 etime;
  uint64 run_ticks;
  uint64 runnable_ticks;
  uint64 sleep_ticks;
  uint64 sched_count;
  uint64 max_wait;
  uint64 cur_wait;
  uint64 weight;
  uint64 exec_start;
  uint64 vruntime;
  uint64 tickets;
};

#endif