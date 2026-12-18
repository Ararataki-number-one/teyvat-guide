#!/usr/bin/env python3
"""Same-core R5/R6 comparison, three alternating 3000-frame runs each."""
from __future__ import annotations
import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
from statistics import median
from compare_l1 import run
from verify_r5_regression import snow_track


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--r5", type=Path, required=True, help="R5 build bin directory")
    p.add_argument("--r6", type=Path, required=True, help="R6 build bin directory")
    p.add_argument("--cpu", type=int, required=True)
    p.add_argument("--out", type=Path, required=True)
    a=p.parse_args()
    if a.cpu not in os.sched_getaffinity(0):
        p.error("CPU is not allowed for this process")
    builds={"R5":a.r5.resolve(strict=True),"R6":a.r6.resolve(strict=True)}
    results={name:[] for name in builds}
    started=datetime.now(timezone.utc).isoformat()
    order=[]
    for i in range(3):
        cohort=list(builds)
        if i&1:
            cohort.reverse()
        order.append(cohort)
        for name in cohort:
            outcome=run(builds[name]/"gtrack-bench",3000,a.cpu)
            results[name].append(outcome)
            print(name,i+1,outcome["metrics"]["local_processing_ms"],flush=True)
    summary={}
    for name,vals in results.items():
        summary[name] = {
            "median_ms":{key:median(o["metrics"]["local_processing_ms"][key] for o in vals)
                         for key in ("p50","p95","p99")},
            "p99_ms_per_run":[o["metrics"]["local_processing_ms"]["p99"] for o in vals],
            "p99_within_target_runs":sum(o["metrics"]["local_processing_ms"]["p99"] <= .65 for o in vals),
            "lost_frames":[int(o["metrics"]["loss"]["misses"]) if "misses" in o["metrics"]["loss"]
                           else int(o["metrics"]["header"].split("L1_misses=")[1].split()[0]) for o in vals],
            "max_error_px":max(o["metrics"]["local_position_error_px"]["max"] for o in vals),
        }
    snow={name:snow_track(build/"gtrack-winter",a.cpu) for name,build in builds.items()}
    result={"started_utc":started,"cpu":a.cpu,"order":order,"frames_per_run":3000,
            "summary":summary,"runs":results,"snow":snow,"scope":"Pinned logical CPU in a shared Linux VM; synthetic fixtures; not Windows runtime performance"}
    a.out.write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")
    print(json.dumps({"summary":summary,"snow":snow},indent=2))
    return int(any(o["returncode"] for os_ in results.values() for o in os_))


if __name__=="__main__":
    raise SystemExit(main())
