"""R3 frost artifact lineage and byte-exact golden semantics, no holdout fitting."""
import base64
import hashlib
import json
from pathlib import Path
import unittest
import zlib

import numpy as np

from learner.pickup_frost import NEGATIVE, VALID, old_row_pairs
from learner.train_pickup_int8 import Gate, HEADS, features, frost_pool

ROOT=Path(__file__).resolve().parents[1]/"models"


class Frost(unittest.TestCase):
    def test_hybrid_lineage(self):
        r2=(ROOT/"r2/detector.tgint8").read_bytes().splitlines(keepends=True)
        both=(ROOT/"r3-experimental/detector.tgint8").read_bytes().splitlines(keepends=True)
        chosen=(ROOT/"r3/detector.tgint8").read_bytes()
        self.assertEqual(chosen,b"".join([r2[0],both[1],r2[2]]))
        self.assertEqual(hashlib.sha256(chosen).hexdigest(),"ca8c68d17e24d95431c3b303ba1ecfd4d8197325656815921c69af993c58fd61")

    def test_golden_and_counts(self):
        for version in ("r3","r3-experimental"):
            where=ROOT/version
            report=json.loads((where/"metrics.json").read_text(encoding="utf-8"))
            raw=(where/"detector.tgint8").read_bytes()
            self.assertEqual(hashlib.sha256(raw).hexdigest(),report["model_sha256"])
            models={k:Gate(r["bias"],r["threshold"],tuple(r["weights"])) for k,r in report["heads"].items()}
            rows=json.loads((where/"golden.json").read_text(encoding="utf-8"))
            self.assertEqual(len(rows),41)
            for r in rows:
                blob=zlib.decompress(base64.b64decode(r["bgra_zlib_base64"],validate=True))
                self.assertEqual(hashlib.sha256(blob).hexdigest(),r["sha256"])
                rgb=np.frombuffer(blob,np.uint8).reshape(r["height"],r["width"],4)[:,:,2::-1]
                f=features(rgb)
                self.assertEqual(list(f),r["features"])
                gate=models[r["head"]]
                self.assertEqual(gate.score(f),r["score"])
                self.assertEqual(gate.score(f)>=gate.threshold,r["accepted"])
            self.assertEqual(sum(report["heads"][k]["holdout"]["samples"] for k in HEADS),4640)

    def test_distinct_training_and_validation(self):
        for head in HEADS:
            train=list(frost_pool(head,419,2))
            self.assertEqual(train,list(frost_pool(head,419,2)))
            self.assertEqual({r.kind for r in train},set(VALID[head]+NEGATIVE))
            seen={r.digest for r in train}
            test=list(frost_pool(head,420,2,True,exclude=seen))
            self.assertFalse(seen.intersection(r.digest for r in test))

    def test_old_row_is_temporal_only(self):
        self.assertNotIn("old_row",NEGATIVE)
        pairs=list(old_row_pairs(21))
        self.assertEqual({k for k,_,_ in pairs},set(VALID["loot"]))
        for kind,old,drift in pairs:
            self.assertEqual(old.shape,(200,300,3))
            self.assertTrue(np.any(old!=drift),kind)


if __name__=="__main__":
    unittest.main()
