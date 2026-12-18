#!/usr/bin/env python3
"""Apply identical deterministic full-frame temporal fixtures to R0/R1."""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from learner.train_pickup_int8 import replay_cases  # noqa: E402
from learner.pickup_synthetic import challenge_replays  # noqa: E402


def run(exe, model, case):
    run = subprocess.run([str(exe.resolve()), model, "replay", case.kind,
                          str(case.mx), str(case.my)], input=b"".join(case.frames),
                         capture_output=True, timeout=15, check=True)
    lines = run.stdout.decode("ascii").splitlines()
    marks = [int(s.split()[0]) for s in lines]
    if len(marks) != len(case.frames) or set(marks) - {0, 1}:
        raise ValueError(f"{case.name}: unexpected replay response from {exe}: {lines}")
    return dict(detected=any(marks), marked_frames=[i for i,v in enumerate(marks) if v],
                duplicate=max(0, sum(marks)-1), final_inferences=int(lines[-1].split()[1]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--r0",type=Path,required=True,help="probe built against unmodified R0")
    parser.add_argument("--r1",type=Path,required=True,help="R1 tg-detector-probe")
    parser.add_argument("--model",default="-",help="optional R1 weights file; default uses built-in")
    parser.add_argument("--json",type=Path,required=True)
    parser.add_argument("--challenge", action="store_true", help="use the independent temporal image challenge")
    args = parser.parse_args()
    cases = []
    seed = 739412 if args.challenge else 72433
    fixtures = challenge_replays(seed) if args.challenge else replay_cases(seed=seed, variants=4)
    for case in fixtures:
        results = {"R0":run(args.r0, "-", case), "R1":run(args.r1,args.model,case)}
        cases.append(dict(name=case.name, expected=case.expected, kind=case.kind, **results))
    summary = {}
    for name in ("R0","R1"):
        c = Counter("TP" if x["expected"] and x[name]["detected"] else
                    "FN" if x["expected"] else "FP" if x[name]["detected"] else "TN" for x in cases)
        summary[name] = {k:c[k] for k in ("TP","TN","FP","FN")}
        summary[name]["extra_marks"] = sum(x[name]["duplicate"] for x in cases)
    doc = {"seed":seed, "fixture":"held-out challenge" if args.challenge else "canonical regression",
           "scope":"synthetic, event-level observation",
           "summary":summary, "cases":cases}
    args.json.write_text(json.dumps(doc,indent=2,ensure_ascii=False)+"\n",encoding="utf-8")
    print(json.dumps(summary,indent=2))


if __name__ == "__main__":
    main()
