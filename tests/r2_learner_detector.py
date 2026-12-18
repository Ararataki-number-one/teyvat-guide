#!/usr/bin/env python3
"""R2/R3 binary gate audit against the actual C++ probe. Not event-level rates."""
from __future__ import annotations

import argparse
import base64
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import sys
import zlib

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner.train_pickup_int8 import HEADS, bgra, features, winter_pool, frost_pool
from learner.pickup_winter import VALID
from r1_learner_detector import MODELS, as_bytes, check, confusion, gates, load, run, vector


def audit_vectors(probe, modes, gates_r2, folder="r2"):
    records = load(folder + "/golden.json")
    for row in records:
        head = row["head"]
        raw = zlib.decompress(base64.b64decode(row["bgra_zlib_base64"], validate=True))
        check(hashlib.sha256(raw).hexdigest() == row["sha256"], "Corrupt vector")
        height, width = row["height"], row["width"]
        pixels = np.frombuffer(raw, np.uint8).reshape(height, width, 4)
        expected = vector(gates_r2[head], features(pixels[:, :, 2::-1]))
        check(expected == (row["score"], row["threshold"], int(row["accepted"]), *row["features"]),
              ("Python and stored vector differ", head, row["name"]))
        copy = pixels.copy()
        copy[:, :, 3] = 0
        for mode in modes:
            result = run(probe, mode, (head, width, height), raw + copy.tobytes())
            check(result == [expected, expected], ("C++ alpha or integer mismatch", head, row["name"], mode))
    return len(records)


def audit_holdout(probe, modes, gates_r2, head, report, pool=winter_pool):
    # Rebuild the same splits without re-fitting either gate. Selection of
    # holdout examples does not depend on model acceptance or measured rates.
    seen = set()
    for group in ("train", "calibration", "holdout"):
        split = report["partitions"][group]
        rows = list(pool(head, split["seed"], split["n_per_class"],
                                held_out=group == "holdout", exclude=seen))
        check(len(rows) == split["samples"], "Unexpected partition size")
        check(len({s.digest for s in rows}) == len(rows), "Duplicate RGB crop")
        check(not seen.intersection(s.digest for s in rows), "Cross-partition overlap")
        seen.update(s.digest for s in rows)
    buckets = defaultdict(list)
    for s in rows:
        image = s.image(head)
        check(hashlib.sha256(image).hexdigest() == s.digest, "Image digest differs")
        h, w = image.shape[:2]
        buckets[w, h].append((s, bgra(image)))
    count = Counter()
    for (w, h), samples in buckets.items():
        for start in range(0, len(samples), 48):
            batch = samples[start:start+48]
            expected = [vector(gates_r2[head], s.f) for s, _ in batch]
            data = b"".join(payload for _, payload in batch)
            for mode in modes:
                result = run(probe, mode, (head, w, h), data)
                check(result == expected, ("Feature/score/threshold/decision mismatch", head, mode, w, h))
            for (s, _), (_, _, accepted, *_) in zip(batch, expected, strict=True):
                count[confusion(s.kind in VALID[head], bool(accepted))] += 1
    check(dict(count) == report["holdout"]["confusion"], "Stored holdout differs; check NumPy/Pillow versions")
    return {"samples": len(rows), "confusion": dict(count), "split_rgb_overlap": 0}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--candidate", choices=("r2", "r3", "r3-experimental"), default="r2")
    parser.add_argument("--check-builtin", action="store_true")
    parser.add_argument("--full", action="store_true", help="Regenerate all held-out crops for the selected model")
    parser.add_argument("--output", type=Path, help="New JSON report")
    args = parser.parse_args()
    probe = args.probe.resolve(strict=True)
    path = MODELS / args.candidate / "detector.tgint8"
    report = load(args.candidate + "/metrics.json")
    gate = gates(report)
    check(path.read_bytes() == as_bytes(gate), "Model bytes do not match gate parameters")
    check(hashlib.sha256(path.read_bytes()).hexdigest() == report["model_sha256"], "Wrong model hash")
    modes = [path, "-"] if args.check_builtin else [path]
    results = {"model_sha256": report["model_sha256"], "modes": len(modes),
               "golden_per_mode": audit_vectors(probe, modes, gate, args.candidate), "alphas": [255, 0],
               "scope": "Synthetic binary crops, NOT temporal marks or game footage"}
    if args.full:
        results["holdouts"] = {head: audit_holdout(probe, modes, gate, head, report["heads"][head],
                                                         winter_pool if args.candidate == "r2" else frost_pool)
                               for head in HEADS}
    if args.output:
        with args.output.open("x", encoding="utf-8", newline="\n") as dest:
            json.dump(results, dest, indent=2)
            dest.write("\n")
    print(json.dumps(results))


if __name__ == "__main__":
    main()
