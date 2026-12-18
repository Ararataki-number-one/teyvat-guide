#!/usr/bin/env python3
"""Local frozen native replay at nominal exposure and two brightness endpoints."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner.pickup_synthetic import challenge_replays, replay_cases
from learner.pickup_winter_replay import winter_replays
from compare_pickup_r3 import COMMON, apply, metrics


def modify(frames: tuple[bytes, ...], exposure: int) -> bytes:
    if exposure == 100:
        return b"".join(frames)
    lut = bytes(min((x * exposure + 50) // 100, 255) for x in range(256))
    memo = {}
    # Episodes reuse immutable packed BGRA frame objects; leave alpha unchanged.
    for frame in frames:
        if id(frame) not in memo:
            data = bytearray(frame.translate(lut))
            data[3::4] = frame[3::4]
            memo[id(frame)] = bytes(data)
    return b"".join(memo[id(frame)] for frame in frames)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--probe", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--baseline", type=Path)
    p.add_argument("--variants", type=int, default=24)
    p.add_argument("--nominal-only", action="store_true")
    a = p.parse_args()
    kinds = ("canonical", "challenge", "winter")
    variants = (100,) if a.nominal_only else (82, 100, 118)
    suites = (
        replay_cases(seed=72433, variants=4),
        challenge_replays(739412),
        winter_replays(1924882791, variants=a.variants),
    )
    output: dict = {"scope": "procedural fixtures, not independent real gameplay",
                    "input_brightness_pct": variants, "suites": {}}
    for title, cases in zip(kinds, suites):
        rows = {n: [] for n in variants}
        baseline = []
        for case in cases:
            raw = b"".join(case.frames)
            for exposure in variants:
                result = apply(a.probe.resolve(), "-", case, modify(case.frames, exposure))
                rows[exposure].append(dict(name=case.name, kind=case.kind, expected=case.expected, marks=result))
            if a.baseline:
                baseline.append(dict(name=case.name, kind=case.kind, expected=case.expected,
                                     marks=apply(a.baseline.resolve(), "-", case, raw)))
        acc = {
            str(n): {
                "all": metrics(s),
                "core": metrics([r for r in s if r["kind"] in COMMON]),
                "additional": metrics([r for r in s if r["kind"] not in COMMON]),
                "failing": [{**r, "result": "FP" if r["marks"] else "FN"}
                            for r in s if bool(r["marks"]) != bool(r["expected"])],
            } for n, s in rows.items()
        }
        if a.baseline:
            acc["baseline100"] = {"all": metrics(baseline),
                                  "decision_changes": sum(bool(old["marks"]) != bool(new["marks"])
                                                          for old, new in zip(baseline, rows[100]))}
        output["suites"][title] = acc
        print(title, {n: {k:c["all"][k] for k in ("TP","FP","TN","FN")} for n,c in acc.items()}, flush=True)
        a.output.write_text(json.dumps(output, indent=2, ensure_ascii=False)+"\n", encoding="utf-8")

if __name__ == "__main__":
    main()
