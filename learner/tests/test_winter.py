"""TGINT8 R2 wire, split isolation and event packing; no holdout fitting."""
import base64
from collections import Counter
import hashlib
import json
from pathlib import Path
import unittest
import zlib

import numpy as np

from learner.pickup_synthetic import FRAME_SIZE
from learner.pickup_winter import VALID
from learner.pickup_winter_replay import winter_replays
from learner.train_pickup_int8 import Gate, HEADS, features, winter_pool

ROOT = Path(__file__).resolve().parents[1]


class Winter(unittest.TestCase):
    def test_model_artifacts_and_golden(self):
        folder = ROOT/"models"/"r2"
        report = json.loads((folder/"metrics.json").read_text())
        gates = {key: Gate(v["bias"], v["threshold"], tuple(v["weights"]))
                 for key, v in report["heads"].items()}
        wire = (folder/"detector.tgint8").read_bytes()
        self.assertEqual(hashlib.sha256(wire).hexdigest(), report["model_sha256"])
        self.assertEqual(wire.decode(), "TGINT8 1 16 2\n"+"".join(gates[k].line(k)+"\n" for k in HEADS))
        rows = json.loads((folder/"golden.json").read_text())
        self.assertEqual(len(rows), 37)
        for row in rows:
            raw = zlib.decompress(base64.b64decode(row["bgra_zlib_base64"], validate=True))
            self.assertEqual(hashlib.sha256(raw).hexdigest(), row["sha256"])
            rgb = np.frombuffer(raw, np.uint8).reshape(row["height"], row["width"], 4)[:, :, 2::-1]
            f = features(rgb)
            self.assertEqual(list(f), row["features"])
            gate = gates[row["head"]]
            self.assertEqual(gate.score(f), row["score"])
            self.assertEqual(gate.score(f) >= gate.threshold, row["accepted"])

    def test_seeded_winter_training(self):
        for head in HEADS:
            rows = list(winter_pool(head, 1729, 2))
            self.assertEqual(rows, list(winter_pool(head, 1729, 2)))
            self.assertTrue(set(VALID[head]) <= {r.kind for r in rows})
            train = {r.digest for r in rows}
            other = list(winter_pool(head, 1730, 2, held_out=True, exclude=train))
            self.assertFalse(train.intersection(r.digest for r in other))

    def test_temporal_wire_format_only(self):
        # No native scoring or release seed used. Test only layout, synthetic
        # labels and the shared 3 + extended 5 category denominators.
        counts = Counter()
        for r in winter_replays(123, 1):
            self.assertTrue(6 <= len(r.frames) <= 9)
            self.assertTrue(all(len(f) == FRAME_SIZE for f in r.frames))
            counts[r.expected] += 1
        self.assertEqual(counts, {True: 8, False: 24})


if __name__ == "__main__":
    unittest.main()
