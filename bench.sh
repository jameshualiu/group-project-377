#!/usr/bin/env bash
# Boot each scheduler build once and run schedbench inside it.
# Usage: scripts/bench.sh [runs] [workload] [schedulers...]
#   scripts/bench.sh -> 10 runs of all workloads on rr, cfs, lottery
#   scripts/bench.sh 3 skewed lottery
# Output: bench-results/<sched>-<workload>.txt (the raw console log).
set -e
runs=${1:-10}
work=${2:-all}
shift 2 2>/dev/null || shift $#
scheds=${*:-rr cfs lottery}
mkdir -p bench-results
for s in $scheds; do
  out=bench-results/$s-$work.txt
  rm -f "$out"
  echo ">> $s: building"
  make SCHED=$s kernel/kernel fs.img >/dev/null
  echo ">> $s: running 'schedbench $work $runs' (log: $out)"
  {
    sleep 5                                     
    echo "schedbench $work $runs"
    until grep -q '^DONE' "$out" 2>/dev/null; do sleep 2; done
    printf '\001x'
  } | make SCHED=$s qemu > "$out" 2>&1 || true
  grep -c '^SUMMARY' "$out" | sed "s/^/>> $s: SUMMARY lines: /"
done
