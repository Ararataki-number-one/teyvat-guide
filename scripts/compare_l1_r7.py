#!/usr/bin/env python3
"""Predefined alternating same-core R6/R7 timing, plus snow/recovery records."""
import argparse
import json
import os
from pathlib import Path
import re
from statistics import median
from compare_l1 import run
from verify_r5_regression import snow_track


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("r6","r7","out"):
        p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--cpu",type=int,required=True)
    a=p.parse_args()
    if a.cpu not in os.sched_getaffinity(0):
        p.error("CPU is not available")
    dirs={"R6":a.r6,"R7":a.r7}
    allruns={v:[] for v in dirs}
    for i in range(3):
        for v in tuple(dirs)[::(1 if i%2==0 else -1)]:
            row=run(dirs[v]/"gtrack-bench",3000,a.cpu)
            print(v,i+1,row["metrics"]["local_processing_ms"],flush=True)
            allruns[v].append(row)
    summary={}
    for v,rows in allruns.items():
        stats=[b["metrics"]["local_processing_ms"] for b in rows]
        summary[v]={"median_ms":{k:median(r[k] for r in stats) for k in ("p50","p95","p99")},
                    "p99_each_ms":[r["p99"] for r in stats],
                    "losses_each":[int(re.search(r"\bL1_misses=(\d+)",r["metrics"]["header"])[1]) for r in rows],
                    "maximum_local_error_px":max(r["metrics"]["local_position_error_px"]["max"] for r in rows),
                    "snow":snow_track(dirs[v]/"gtrack-winter",a.cpu)}
    out={"cpu":a.cpu,"frames_per_run":3000,"runs_per_build":3,
         "scope":"shared Linux VM, real scheduler/wall time, synthetic ROI, not Windows GPU time","summary":summary,"runs":allruns}
    a.out.write_text(json.dumps(out,indent=2)+"\n",encoding="utf-8")
    print(json.dumps(summary,indent=2))
    if any(r["returncode"] for vals in allruns.values() for r in vals):
        raise SystemExit(1)


if __name__=="__main__": main()
