#!/usr/bin/env python3
"""Run byte-identical registered BGRA episodes through each version's C++ probe."""
import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys

COMMON={"chest","oculus","investigate"}


def apply(probe, model, case, raw):
    res=subprocess.run([str(probe),model,"replay",case.kind,str(case.mx),str(case.my)],
                      input=raw,capture_output=True,check=True,timeout=15)
    lines=res.stdout.decode("ascii").splitlines()
    if len(lines)!=len(case.frames):
        raise ValueError(f"wrong frame count from {probe.name}: {len(lines)} / {len(case.frames)}")
    v=[int(s.split()[0]) for s in lines]
    if set(v)-{0,1}:
        raise ValueError(f"unexpected mark values: {v}")
    return [i for i,n in enumerate(v) if n]


def metrics(rows):
    m=dict(TP=0,FP=0,TN=0,FN=0,extra_marks=0)
    for row in rows:
        marks=row["marks"]
        k = ("TP" if marks else "FN") if row["expected"] else ("FP" if marks else "TN")
        m[k]+=1
        m["extra_marks"]+=max(0,len(marks)-1)
    p,n=m["TP"]+m["FN"],m["FP"]+m["TN"]
    m["recall"]=m["TP"]/p if p else None
    m["false_positive_rate"]=m["FP"]/n if n else None
    if m["FP"]==0 and n:
        m["zero_event_iid_upper95"]=1-math.exp(math.log(.05)/n)
    chunks=defaultdict(lambda:dict(TP=0,FP=0,TN=0,FN=0))
    for row in rows:
        k = ("TP" if row["marks"] else "FN") if row["expected"] else ("FP" if row["marks"] else "TN")
        chunks[row["kind"]][k]+=1
    m["by_kind"]=dict(chunks)
    return m


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--r0",type=Path,required=True)
    p.add_argument("--r1",type=Path,required=True)
    p.add_argument("--r2",type=Path,required=True)
    p.add_argument("--r3",type=Path,required=True)
    p.add_argument("--r2-model",default="-")
    p.add_argument("--r3-model",default="-")
    p.add_argument("--fixture-tree",required=True,type=Path,
                   help="unmodified R1 source tree for historical matching")
    p.add_argument("--mode",choices=("canonical","legacy-challenge","winter-frozen","winter-fresh"),default="legacy-challenge")
    p.add_argument("--winter-tree",type=Path,help="frozen R2 tree containing the independent generator")
    p.add_argument("--seed",type=int,help="winter mode requires seed chosen after candidate freeze")
    p.add_argument("--variants",type=int,default=24)
    p.add_argument("--output",type=Path,required=True)
    a=p.parse_args()
    if a.mode.startswith("winter-"):
        if a.winter_tree is None or (a.mode=="winter-fresh" and a.seed is None):
            p.error("winter modes need a generator source and a fresh mode also needs a seed")
        sys.path.insert(0,str(a.winter_tree.resolve()))
        from learner.pickup_winter_replay import winter_replays  # noqa: E402
        seed=1924882791 if a.mode=="winter-frozen" else a.seed
        cases=winter_replays(seed,variants=a.variants)
    else:
        sys.path.insert(0,str(a.fixture_tree.resolve()))
        from learner.pickup_synthetic import replay_cases, challenge_replays  # noqa: E402
        seed=72433 if a.mode=="canonical" else 739412
        cases=replay_cases(seed=seed,variants=4) if a.mode=="canonical" else challenge_replays(seed)
    brands={"R0":(a.r0.resolve(),"-"),"R1":(a.r1.resolve(),"-"),"R2":(a.r2.resolve(),a.r2_model),"R3":(a.r3.resolve(),a.r3_model)}
    outputs={k:[] for k in brands}
    h=hashlib.sha256()
    for case in cases:
        if case.kind not in COMMON and not a.mode.startswith("winter-"):
            raise ValueError(f"kind not comparable with original R0: {case.kind}")
        raw=b"".join(case.frames)
        h.update(f"{case.name}\0{case.kind}\0{int(case.expected)}\0{len(raw)}\0".encode())
        h.update(raw)
        for brand,(exe,model) in brands.items():
            if brand in ("R0","R1") and case.kind not in COMMON:
                continue
            marks=apply(exe,model,case,raw)
            outputs[brand].append(dict(name=case.name,kind=case.kind,expected=case.expected,marks=marks))
    stats={k:metrics([r for r in v if r["kind"] in COMMON]) for k,v in outputs.items()}
    if a.mode.startswith("winter-"):
        stats["R2_new_kinds"]=metrics([r for r in outputs["R2"] if r["kind"] not in COMMON])
        stats["R2_all_kinds"]=metrics(outputs["R2"])
        stats["R3_new_kinds"]=metrics([r for r in outputs["R3"] if r["kind"] not in COMMON])
        stats["R3_all_kinds"]=metrics(outputs["R3"])
    old={x["name"] for x in outputs["R2"] if x["expected"] and x["marks"]}
    new={x["name"] for x in outputs["R3"] if x["expected"] and x["marks"]}
    retained=dict(r2_correct=len(old),r3_retains=len(old&new),r3_loses=sorted(old-new),
                  r3_new_correct=sorted(new-old))
    data=dict(legacy_or_regression=(a.mode!="winter-fresh"),r2_vs_r3=retained,fixture=a.mode,seed=seed,media_and_labels_sha256=h.hexdigest(),
              groups="one replay episode per test sample; procedural variants, not independent real sessions",
              summary=stats,results=outputs)
    a.output.write_text(json.dumps(data,indent=2)+"\n",encoding="utf-8")
    print(json.dumps({k:{x:y for x,y in v.items() if x!="by_kind"} for k,v in stats.items()},indent=2))


if __name__=="__main__":
    main()
