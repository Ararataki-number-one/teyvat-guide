"""No browser or C++ dependency: pin the learned gate's exact wire and integer semantics."""
import base64
import hashlib
import json
from pathlib import Path
import unittest
import zlib

import numpy as np

from learner.train_pickup_int8 import HEADS, Gate, corpus, features, fit_all

DATA = Path(__file__).resolve().parents[1] / "models"


class Training(unittest.TestCase):
    def test_edges_color_threshold_and_narrow_bands(self):
        pixel = np.full((1, 1, 3), 190, np.uint8)
        self.assertEqual(features(pixel), (127, 0, 0, 0, 0, 0, 127, 95, 127, 0, 0, 127, 0, 0, 0, 0))
        a = np.array([[(89, 89, 89), (129, 129, 129), (168, 168, 168)]], np.uint8)
        self.assertEqual(features(a)[2:5], (42, 127, 0))
        self.assertEqual(features(a.transpose(1, 0, 2))[2:5], (42, 0, 127))
        for rgb, gold in (((176, 120, 86), 127), ((175, 120, 86), 0),
                          ((176, 120, 87), 0), ((176, 197, 100), 0)):
            self.assertEqual(features(np.array([[rgb]], np.uint8))[1], gold)
        with self.assertRaises(ValueError):
            features(np.zeros((16, 16, 4), np.uint8))

    def test_exact_golden_and_wire(self):
        metadata = json.loads((DATA / "metrics.json").read_text())
        model = {k: Gate(v["bias"], v["threshold"], tuple(v["weights"])) for k, v in metadata["heads"].items()}
        binary = (DATA / "detector.tgint8").read_bytes()
        self.assertEqual(hashlib.sha256(binary).hexdigest(), metadata["model_sha256"])
        self.assertEqual(binary.decode(), "TGINT8 1 16 2\n" + "".join(model[k].line(k)+"\n" for k in HEADS))
        for row in json.loads((DATA / "golden.json").read_text()):
            with self.subTest(crop=row["name"]):
                raw = zlib.decompress(base64.b64decode(row["bgra_zlib_base64"], validate=True))
                self.assertEqual(hashlib.sha256(raw).hexdigest(), row["sha256"])
                pixels = np.frombuffer(raw, np.uint8).reshape(row["height"], row["width"], 4)
                f = features(pixels[:, :, 2::-1])
                self.assertEqual(list(f), row["features"])
                gate = model[row["head"]]
                self.assertEqual(gate.score(f), row["score"])
                self.assertEqual(gate.score(f) >= gate.threshold, row["accepted"])
        with self.assertRaises(ValueError):
            Gate(0, 0, (128,)*16).line("loot")

    def test_seeded_nonoverlap_and_quantization(self):
        train = corpus("interaction", 207, 3)
        test = corpus("interaction", 208, 3, held_out=True)
        self.assertFalse({r.digest for r in train} & {r.digest for r in test})
        self.assertEqual(train, corpus("interaction", 207, 3))
        raw, report, vectors = fit_all(seed=90493, counts=(12, 8, 8))
        self.assertTrue(vectors and raw.startswith(b"TGINT8 1 16 2\n"))
        for head in HEADS:
            info = report["heads"][head]
            self.assertEqual(max(map(abs, info["weights"])), 127)
            holdout = info["holdout"]
            self.assertEqual(sum(holdout["confusion"].values()), holdout["samples"])


if __name__ == "__main__":
    unittest.main()
