#!/usr/bin/env python3
"""Pair unchanged gtrack-bench from four builds with rotated run order."""
import argparse
import json
import os
import re
from pathlib import Path
import statistics
import sys

sys.path.insert(0,str(Path(__file__).resolve().parent))
from compare_l1 import run


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for v in ("r0","r1","r2","r3"):
        p.add_argument("--"+v,type=Path,required=True)
    p.add_argument("--cpu",type=int,nargs="+",required=True)
    p.add_argument("--repeat",type=int,default=2)
    p.add_argument("--frames",type=int,default=500)
    p.add_argument("--json",type=Path,required=True)
    a=p.parse_args()
    if not set(a.cpu)<=os.sched_getaffinity(0) or not 1<=a.repeat<=10 or not 20<=a.frames<=5000:
        p.error("invalid Linux CPU/replicate/frame limits")
    names=("R0","R1","R2","R3")
    bins={k:getattr(a,k.lower()).resolve(strict=True) for k in names}
    runs={k:[] for k in names}; seq=[]
    for i in range(a.repeat):
        for j,cpu in enumerate(a.cpu):
            shift=(i*len(a.cpu)+j)%len(names)
            order=names[shift:]+names[:shift]
            if (i+j)%2: order=tuple(reversed(order))
            seq.append(dict(cpu=cpu,order=order))
            for k in order:
                stats=run(bins[k],a.frames,cpu)
                runs[k].append(stats)
                m=stats["metrics"]["local_processing_ms"]
                print(f"{k} {cpu=} p50={m['p50']} p95={m['p95']} p99={m['p99']}",flush=True)
    summary={}
    for k,v in runs.items():
        metric=[r["metrics"]["local_processing_ms"] for r in v]
        errs=[r["metrics"]["local_position_error_px"]["max"] for r in v
              if "max" in r["metrics"]["local_position_error_px"]]
        losses=[int(re.search(r"\bL1_misses=(\d+)",r["metrics"]["header"]).group(1)) for r in v]
        summary[k]={"medians_ms":{m:statistics.median(r[m] for r in metric) for m in ("p50","p95","p99")},
                    "maxima_ms":{m:max(r[m] for r in metric) for m in ("p50","p95","p99","max")},
                    "frames":a.frames*len(v),"misses":int(sum(losses)),
                    "max_error_px":max(errs) if errs else None}
    data=dict(suite="same GCC 14.2 Release 240x240 BGRA benchmark",frames_per_run=a.frames,
              run_order=seq,summary=summary,runs=runs)
    a.json.write_text(json.dumps(data,indent=2)+"\n",encoding="utf-8")
    print(json.dumps(summary,indent=2))
    return int(any(r["returncode"] for rows in runs.values() for r in rows))


if __name__=="__main__":
    raise SystemExit(main())
