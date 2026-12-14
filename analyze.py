#!/usr/bin/env python3

"""
Purpose: This script reads bench-results/<sched>-<group>.txt and recomputes every CPU share from the 'work' column and writes PNGs plus a text summary.
Usage: python3 analyze.py [bench-results-dir] [output-dir]
"""

import re, sys, os, statistics as st
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

SRC = sys.argv[1] if len(sys.argv) > 1 else "bench-results"
OUT = sys.argv[2] if len(sys.argv) > 2 else "figures"
os.makedirs(OUT, exist_ok=True)
SCHEDS = ["rr", "cfs", "lottery"]
NAME = {"rr": "RR", "cfs": "CFS", "lottery": "Lottery"}
COL = {"rr": "#8b9099", "cfs": "#c2410c", "lottery": "#1d2bd8"}

def parse(path):
    """-> {workload: [run, ...]}; run = {'solo': int, 'rows': [[fields]], 'summary': {k: v}}"""
    runs, cur, wl = {}, None, None
    for ln in open(path):
        ln = ln.rstrip("\n")
        if ln.startswith("== "):
            wl = re.match(r"== (\w+)", ln).group(1)
            m = re.search(r"solo_blocks_per_tick=(\d+)", ln)
            cur = {"solo": int(m.group(1)) if m else None, "rows": [], "summary": {}}
        elif ln.startswith("SUMMARY") and cur is not None:
            cur["summary"] = dict(x.split("=") for x in ln.split()[2:])
            runs.setdefault(wl, []).append(cur); cur = None
        elif cur is not None and re.match(r"\d+ ", ln):
            cur["rows"].append(ln.split())
    return runs

DATA = {}
for s in SCHEDS:
    DATA[s] = {}
    for g in ("main", "extra", "sweep"):
        p = os.path.join(SRC, f"{s}-{g}.txt")
        if os.path.exists(p):
            DATA[s].update(parse(p))

def worst_error(run):
    """Largest |CPU share - target share| in points, from the raw work counts."""
    share = [int(r[1]) for r in run["rows"]]; work = [int(r[2]) for r in run["rows"]]
    tw, ts = sum(work), sum(share)
    return max(abs(100 * w / tw - 100 * s / ts) for w, s in zip(work, share))

def good_runs(s, w):
    """Drop a run whose calibrated speed is under half the log's median (cold-start run)."""
    R = DATA[s][w]
    med = st.median(r["solo"] for r in R)
    return [r for r in R if r["solo"] >= 0.5 * med]

def ms(v): return st.mean(v), (st.pstdev(v) if len(v) > 1 else 0.0)

def style(ax):
    for sp in ("top", "right"): ax.spines[sp].set_visible(False)
    ax.yaxis.grid(True, color="#e3e5e8", linewidth=.7); ax.set_axisbelow(True)

def grouped(ax, groups, vals, errs=None, fmt="{:.1f}"):
    """vals[s][i] for scheduler s, group i."""
    w = .26
    for k, s in enumerate(SCHEDS):
        xs = [i + (k - 1) * w for i in range(len(groups))]
        ax.bar(xs, vals[s], w * .92, color=COL[s], label=NAME[s],
               yerr=None if errs is None else errs[s], capsize=2, error_kw={"lw": 1})
        for j, (x, v) in enumerate(zip(xs, vals[s])):
            top = v + (errs[s][j] if errs is not None else 0)
            ax.text(x, top + ax.get_ylim()[1] * .012, fmt.format(v), ha="center", va="bottom", fontsize=7)
    ax.set_xticks(range(len(groups))); ax.set_xticklabels(groups); style(ax)

report = []

# Figure 1a. share accuracy: worst-case error per workload
WL = [("skewed", "skewed\n30:20:10"), ("starve", "starve\n1:10:10:10"),
      ("ratio4", "ratio4\n10:20:30:40"), ("ratio118", "ratio118\n10:10:80")]
fig, ax = plt.subplots(figsize=(4.4, 2.45))
vals = {s: [] for s in SCHEDS}; errs = {s: [] for s in SCHEDS}
for s in SCHEDS:
    for w, _ in WL:
        m, sd = ms([worst_error(r) for r in DATA[s][w]]); vals[s].append(m); errs[s].append(sd)
        report.append(f"share error  {w:9s} {NAME[s]:8s} {m:5.2f} +- {sd:4.2f}")
ax.set_ylim(0, 55)
grouped(ax, [l for _, l in WL], vals, errs)
ax.set_ylabel("Worst share error (points)\nlower is better"); ax.legend(frameon=False, fontsize=8)
fig.tight_layout(); fig.savefig(f"{OUT}/fig1_share_error.png", dpi=200); plt.close(fig)

# Figure 1b. error vs run length
fig, ax = plt.subplots(figsize=(4.4, 2.45))
for s in SCHEDS:
    pts = [(100, "skewed100"), (300, "skewed"), (1000, "skewed1000")]
    means = [ms([worst_error(r) for r in DATA[s][w]])[0] for _, w in pts]
    ax.plot([p for p, _ in pts], means, "-o", color=COL[s], label=NAME[s], lw=1.8, ms=5)
    report.append(f"run length   {NAME[s]:8s} " + " ".join(f"{m:5.2f}" for m in means))
ax.set_xscale("log"); ax.set_xticks([100, 300, 1000]); ax.set_xticklabels(["100", "300", "1000"])
ax.set_xlabel("Run length (ticks)"); ax.set_ylabel("Worst share error (points)\nlower is better")
ax.set_ylim(0, 20); ax.legend(frameon=False, fontsize=8); style(ax)
fig.tight_layout(); fig.savefig(f"{OUT}/fig2_run_length.png", dpi=200); plt.close(fig)

# Figure 2. starvation

fig, (a, b) = plt.subplots(1, 2, figsize=(7.4, 3.0))
sh, wt = [], []
for s in SCHEDS:
    R = DATA[s]["starve"]
    c0 = [100 * int(r["rows"][0][2]) / sum(int(x[2]) for x in r["rows"]) for r in R]
    mw = [max(int(x[7]) for x in r["rows"]) for r in R]
    sh.append(ms(c0)); wt.append(ms(mw))
    report.append(f"starve       {NAME[s]:8s} 1-share child {sh[-1][0]:5.2f}%  longest wait {wt[-1][0]:5.1f} (max {max(mw)})")
for ax, d, yl, t in ((a, sh, "CPU share of the 1-share child (%)", "(a) Does it get its share?"),
                     (b, wt, "Longest wait of any child (ticks)", "(b) How long does it wait?")):
    ax.bar([NAME[s] for s in SCHEDS], [m for m, _ in d], .6, color=[COL[s] for s in SCHEDS],
           yerr=[sd for _, sd in d], capsize=3, error_kw={"lw": 1})
    for i, (m, _) in enumerate(d): ax.text(i, m + max(x for x, _ in d) * .02, f"{m:.1f}", ha="center", fontsize=8)
    ax.set_ylabel(yl); ax.set_title(t, fontsize=10); style(ax)
a.axhline(100 / 31, color="k", ls="--", lw=1); a.text(1.5, 8.5, "dashed line = target 3.2%", ha="center", fontsize=8)
fig.tight_layout(); fig.savefig(f"{OUT}/fig5_starvation.png", dpi=200); plt.close(fig)

# Figure 3a. I/O-bound wait
fig, ax = plt.subplots(figsize=(4.4, 2.45))
vals = {s: [] for s in SCHEDS}; errs = {s: [] for s in SCHEDS}
for s in SCHEDS:
    for w in ("io", "ioheavy"):
        v = [float(r["summary"]["avg_io_extra_wait"]) for r in DATA[s][w]]
        m, sd = ms(v); vals[s].append(m); errs[s].append(sd)
        n_io = sum(1 for x in DATA[s][w][0]["rows"] if x[1] == "io")
        it = st.mean(int(r["summary"]["io_iters"]) for r in DATA[s][w]) / n_io
        report.append(f"io wait      {w:9s} {NAME[s]:8s} {m:4.2f} +- {sd:4.2f}   cycles/child {it:5.1f}")
ax.set_ylim(0, 2.6)
grouped(ax, ["io\n(2 CPU + 2 I/O)", "ioheavy\n(2 CPU + 6 I/O)"], vals, errs, "{:.2f}")
ax.set_ylabel("Extra wait after sleep (ticks)\nlower is better"); ax.legend(frameon=False, fontsize=8, loc="upper left")
fig.tight_layout(); fig.savefig(f"{OUT}/fig3_io_wait.png", dpi=200); plt.close(fig)

# Figure 3b. mixed: turnaround 
fig, ax = plt.subplots(figsize=(4.4, 2.45))
vals = {s: [] for s in SCHEDS}; errs = {s: [] for s in SCHEDS}
for s in SCHEDS:
    R = good_runs(s, "mixed")
    for k in ("avg_turn_short", "avg_turn_long"):
        m, sd = ms([float(r["summary"][k]) for r in R]); vals[s].append(m); errs[s].append(sd)
        report.append(f"mixed        {k:15s} {NAME[s]:8s} {m:5.2f} +- {sd:4.2f}  (n={len(R)})")
ax.set_ylim(0, 42)
grouped(ax, ["short jobs (4)", "long jobs (2)"], vals, errs)
ax.set_ylabel("Mean turnaround (ticks)\nlower is better"); ax.legend(frameon=False, fontsize=8, loc="upper left")
fig.tight_layout(); fig.savefig(f"{OUT}/fig4_mixed_turnaround.png", dpi=200); plt.close(fig)

open(f"{OUT}/summary.txt", "w").write("\n".join(report) + "\n")
print("\n".join(report)); print("wrote figures to", OUT)
