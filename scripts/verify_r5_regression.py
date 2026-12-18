#!/usr/bin/env python3
"""Run unchanged R4/R5 native trackers and frozen winter detector side by side."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys

from compare_l1 import run
from compare_pickup_r3 import apply, metrics, COMMON


def snow_track(exe, cpu):
    args = ["taskset", "-c", str(cpu), str(exe), "1000"]
    result = subprocess.run(args, capture_output=True, text=True, check=True, timeout=80)
    row=dict(re.findall(r"(\w+)=([^ \n]+)",result.stdout))
    return {k:(int(v) if v.isdecimal() else float(v)) for k,v in row.items() if k!="SIMD"}


def winter_replay(base, new, fixture):
    sys.path.insert(0, str(fixture.resolve(strict=True)))
    from learner.pickup_winter_replay import winter_replays
    seed=1924882791
    rows={k:[] for k in ("R4","R5")}
    for case in winter_replays(seed,variants=24):
        raw=b"".join(case.frames)
        for k,bin_dir in (("R4",base),("R5",new)):
            rows[k].append(dict(kind=case.kind,expected=case.expected,
                                marks=apply(bin_dir/"tg-detector-probe","-",case,raw)))
    identical_mark_frames=rows["R4"]==rows["R5"]
    for base_row,new_row in zip(rows["R4"],rows["R5"]):
        if bool(base_row["marks"])!=bool(new_row["marks"]):
            raise ValueError("R5 changed an event decision on the frozen pickup baseline")
    result={name:{"core":metrics([x for x in data if x["kind"] in COMMON]),
                  "additional":metrics([x for x in data if x["kind"] not in COMMON])}
            for name,data in rows.items()}
    expected=result["R5"]["additional"]
    if (expected["TP"],expected["FP"],expected["TN"],expected["FN"])!=(120,0,360,0):
        raise ValueError("The frozen new-kind R4 baseline was not reproduced")
    return result,identical_mark_frames


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--baseline",type=Path,required=True)
    p.add_argument("--candidate",type=Path,required=True)
    p.add_argument("--r2-fixture-tree",type=Path,required=True)
    p.add_argument("--output",type=Path,required=True)
    a=p.parse_args()
    r3=a.baseline.resolve(strict=True);r4=a.candidate.resolve(strict=True)
    # Import the fixture before running any project local learner imports.
    replay,identical_mark_frames=winter_replay(r3,r4,a.r2_fixture_tree)
    cpus=sorted(os.sched_getaffinity(0)); picked=cpus[:min(3,len(cpus))]
    raw={k:[] for k in ("R4","R5")}
    for i in range(2):
        for j,cpu in enumerate(picked):
            pairs=[("R4",r3),("R5",r4)]
            if (i+j)%2: pairs.reverse()
            for k,b in pairs:
                result=run(b/"gtrack-bench",500,cpu)
                if result["returncode"]: raise RuntimeError(f"{k} local tracking regression")
                raw[k].append(result["metrics"])
    summary={}
    for k,v in raw.items():
        summary[k]={x:statistics.median(r["local_processing_ms"][x] for r in v)
                    for x in ("p50","p95","p99")}
        summary[k]["misses"]=sum(int(re.search(r"\bL1_misses=(\d+)",r["header"]).group(1)) for r in v)
        summary[k]["frames"]=500*len(v)
        summary[k]["max_error_px"]=max(r["local_position_error_px"]["max"] for r in v)
    if summary["R5"]["misses"]>summary["R4"]["misses"]:
        raise ValueError("R5 incurred more L1 losses than R4")
    snow={k:snow_track(b/"gtrack-winter",picked[0]) for k,b in (("R4",r3),("R5",r4))}
    if any(x["L1_misses"] or x["L3_bad_of_10"] or x["max_px"]>=.5 for x in snow.values()):
        raise ValueError("Heavy snow regression")
    result={"local":summary,"local_runs":raw,"snow":snow,"winter_pickup":replay,"identical_pickup_mark_frames":identical_mark_frames,
            "fixture_scope":"same frozen R2 synthetic data; not real gameplay"}
    a.output.write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")
    print(json.dumps({"local":summary,"snow":snow,"winter_pickup":{k:{p:{m:v for m,v in metrics.items()
                if m in ("TP","FP","TN","FN")} for p,metrics in detail.items()}
                for k,detail in replay.items()}},indent=2))

if __name__=="__main__":
    main()
