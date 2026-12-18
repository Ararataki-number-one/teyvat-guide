#!/usr/bin/env python3
"""Cross-language TGINT8 and temporal tests on the portable native probe.

No model is refit here. Golden data is always checked; --full additionally
regenerates both held-out crop pools and a fresh image-sequence challenge.
The candidate-2 weights are reconstructed only in a temporary directory.
"""
from __future__ import annotations

import argparse
import base64
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zlib

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner.pickup_challenge import TEMPORAL_SEED  # noqa: E402
from learner.pickup_synthetic import FRAME_SIZE, challenge_replays  # noqa: E402
from learner.train_pickup_int8 import (  # noqa: E402
    Gate, HEADS, POSITIVES, bgra, corpus, features, replay_cases,
)

MODELS = ROOT / "learner" / "models"


def check(condition, detail):
    if not condition:
        raise AssertionError(detail)


def load(name):
    return json.loads((MODELS / name).read_text(encoding="utf-8"))


def gates(report):
    return {h: Gate(r["bias"], r["threshold"], tuple(r["weights"])) for h, r in report["heads"].items()}


def as_bytes(model):
    return ("TGINT8 1 16 2\n" + "".join(model[h].line(h)+"\n" for h in HEADS)).encode("ascii")


def run(probe, model, args, data):
    p = subprocess.run([str(probe), str(model), *map(str, args)], input=data,
                       capture_output=True, timeout=30)
    check(p.returncode == 0, (args, p.returncode, p.stderr.decode(errors="replace")))
    return [tuple(map(int, line.split())) for line in p.stdout.splitlines()]


def vector(gate, f):
    score = gate.score(f)
    return score, gate.threshold, int(score >= gate.threshold), *f


def golden(probe, model, params):
    rows = load("golden.json")
    for row in rows:
        raw = zlib.decompress(base64.b64decode(row["bgra_zlib_base64"], validate=True))
        name = row["head"], row["name"]
        check(hashlib.sha256(raw).hexdigest() == row["sha256"], name)
        h, w = row["height"], row["width"]
        pixels = np.frombuffer(raw, np.uint8).reshape(h, w, 4)
        f = features(pixels[:, :, 2::-1])
        expected = (row["score"], row["threshold"], int(row["accepted"]), *row["features"])
        check(vector(params[row["head"]], f) == expected, ("Python golden", name))
        # Alpha is intentionally mutated on a second copy: the extractor must ignore it.
        duplicate = pixels.copy()
        duplicate[:, :, 3] = 0
        result = run(probe, model, (row["head"], w, h), raw + duplicate.tobytes())
        check(result == [expected, expected], ("native golden", name, result, expected))
    return len(rows)


def confusion(expected, actual):
    return ("TP" if actual else "FN") if expected else ("FP" if actual else "TN")


def totals():
    return {"TP": 0, "FP": 0, "TN": 0, "FN": 0}


def crop_results(probe, model, params, head, samples):
    buckets = defaultdict(list)
    count = totals()
    kinds = {}
    for s in samples:
        rgb = s.image(head)
        check(hashlib.sha256(rgb).hexdigest() == s.digest, "Image regeneration is not deterministic")
        h, w, _ = rgb.shape
        buckets[w, h].append((s, bgra(rgb)))
    for (w, h), items in buckets.items():
        # Small bounded subprocess inputs also exercise the probe's repeated-frame path.
        for i in range(0, len(items), 48):
            batch = items[i:i+48]
            result = run(probe, model, (head, w, h), b"".join(row[1] for row in batch))
            check(len(result) == len(batch), (head, w, h, "frame count"))
            for (s, _), actual in zip(batch, result):
                expected = vector(params[head], s.f)
                check(actual == expected, (head, w, h, s.seed, expected, actual))
                accepted = bool(actual[2])
                count[confusion(s.kind in POSITIVES[head], accepted)] += 1
                kind = kinds.setdefault(s.kind, {"accept": 0, "reject": 0})
                kind["accept" if accepted else "reject"] += 1
    return {"confusion": count, "classes": kinds}


def temporal(probe, model, cases, strict):
    count, classes, mismatches = totals(), defaultdict(totals), []
    for case in cases:
        check(all(len(f) == FRAME_SIZE for f in case.frames), case.name)
        lines = run(probe, model, ("replay", case.kind, case.mx, case.my), b"".join(case.frames))
        check(len(lines) == len(case.frames), case.name)
        check(all(len(row) == 2 and row[0] in (0, 1) and row[1] >= 0 for row in lines), case.name)
        marks = sum(row[0] for row in lines)
        check(marks <= 1 and not any(row[0] for row in lines[:3]), ("early/duplicate", case.name, lines))
        if marks != int(case.expected):
            mismatches.append(case.name)
        key = confusion(case.expected, bool(marks))
        count[key] += 1
        classes[case.name.split("/")[1]][key] += 1
    if strict:
        check(not mismatches, ("regression failures", mismatches))
    return {"confusion": count, "by_class": dict(classes), "mismatches": mismatches}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--probe", required=True, type=Path)
    p.add_argument("--check-builtin", action="store_true", help="Also verify the compiled gate constants")
    p.add_argument("--full", action="store_true")
    p.add_argument("--output", type=Path, help="Optional JSON report; must not already exist")
    args = p.parse_args()
    probe = args.probe.resolve(strict=True)
    deployed = MODELS / "detector.tgint8"
    first = load("metrics.json")
    config = gates(first)
    check(as_bytes(config) == deployed.read_bytes(), "Deployed bytes differ from calibration metadata")
    check(first["model_sha256"] == hashlib.sha256(deployed.read_bytes()).hexdigest(), "Model digest")
    result = {"data": "Synthetic only; no live game claims. Regression cases are not held-out sensitivity.",
              "model_sha256": first["model_sha256"], "built_in_checked": args.check_builtin,
              "golden": golden(probe, deployed, config),
              "regression": temporal(probe, deployed, replay_cases(), True)}
    if args.check_builtin:
        check(golden(probe, "-", config) == result["golden"], "Embedded weights differ")
        check(temporal(probe, "-", replay_cases(), True) == result["regression"], "Embedded regression")
    if args.full:
        second = load("diagnostics/candidate2.json")
        challenge = (ROOT / "learner/pickup_challenge.py").read_text(encoding="utf-8")
        check(hashlib.sha256(challenge.encode()).hexdigest() == second["challenge_sha256"], "Challenge digest")
        alt = gates(second)
        with tempfile.TemporaryDirectory() as folder:
            diagnostic = Path(folder) / "candidate2.tgint8"
            diagnostic.write_bytes(as_bytes(alt))
            check(hashlib.sha256(diagnostic.read_bytes()).hexdigest() == second["model_sha256"], "V2 digest")
            for pool, record in (("stress", first), ("mixed", second)):
                results = result[pool] = {}
                for head in HEADS:
                    data = record["heads"][head]
                    split = data["partitions"]["holdout"]
                    samples = corpus(head, split["seed"], split["n_per_class"], held_out=True,
                                     family="mixed" if pool == "mixed" else "base")
                    measured = results[head] = {}
                    for label, model, param in (("V1", deployed, config), ("V2", diagnostic, alt)):
                        measured[label] = crop_results(probe, model, param, head, samples)
                    key = "V1" if pool == "stress" else "V2"
                    check(measured[key]["confusion"] == data["holdout"]["confusion"],
                          (head, pool, "stored fixture mismatch: check NumPy/Pillow versions"))
                    if args.check_builtin:
                        check(crop_results(probe, "-", config, head, samples) == measured["V1"],
                              (head, pool, "embedded weights differ"))
            result["temporal_challenge"] = temporal(probe, deployed, challenge_replays(TEMPORAL_SEED), False)
            if args.check_builtin:
                check(temporal(probe, "-", challenge_replays(TEMPORAL_SEED), False)
                      == result["temporal_challenge"], "Compiled temporal challenge")
    if args.output:
        with args.output.open("x", encoding="utf-8", newline="\n") as output:
            json.dump(result, output, indent=2)
            output.write("\n")
    print("PASS: Python/C++ features, scores, thresholds and acceptance agree;",
          result["golden"], "golden vectors x two alpha values.")
    for name in ("stress", "mixed"):
        for head, candidates in result.get(name, {}).items():
            for version, entry in candidates.items():
                print(name, head, version, entry["confusion"])
    for name in ("regression", "temporal_challenge"):
        if name in result:
            print(name, result[name]["confusion"])


if __name__ == "__main__":
    main()
