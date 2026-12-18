"""Strict V4 route identity, scoped disk-choice protocol and fail-closed boundaries."""
import hashlib
import json
from pathlib import Path
import unittest
from unittest.mock import patch
from learner import player


class V4Policy(unittest.TestCase):
    def setUp(self):
        folder = Path(__file__).resolve().parents[2] / "runtime/tests/fixtures/r13-meta"
        doc = json.loads((folder / "series.json").read_bytes())
        self.source = s = player.Source()
        s.doc = doc
        s.rows = {p["part"]:p for p in doc["parts"] if p["route"]}
        s.series = Path("synthetic-controller-only.json")
        parts = []
        for row in doc["parts"]:
            n = row["part"]
            available = bool(row["route"])
            raw = (folder / "routes" / f"p{n:02d}_route.json").read_bytes() if available else b""
            total = len(json.loads(raw)["points"]) if raw else 0
            parts.append(dict(number=n,available=available,markable=available,total=total,
                              remaining=total,skipped=0,completed=0,route_key=hashlib.sha256(raw).hexdigest() if raw else ""))
        self.native = dict(version=1,demo=False,bvid=doc["bvid"],current=2,parts=parts,map_sha256=player.SNEZH_SHA,
                           auto_mark_allowed=True,auto_mark_requires_opt_in=True,
                           auto_scope=player.V4_ROUTE_KEYS,saved_auto_mode="off")
        self.enterContext(patch.object(player, "discover", return_value=s))
        self.enterContext(patch.object(player.core,"default_config",return_value={"auto_mark_mode":"all"}))

    def native_request(self,op,n=None,*,item=None):
        if op == "--r4-r16-save-auto":
            self.assertEqual(item[:3],("--expect-auto-set", player.V4_ROUTE_KEYS, "--auto-mark-mode"))
            self.native["saved_auto_mode"] = item[3]
            return dict(auto_scope=player.V4_ROUTE_KEYS,saved_auto_mode=item[3])
        return self.native

    def test_positive_and_restart(self):
        for target in ("core","all","off"):
            app=player.Player();app.query=self.native_request
            app.refresh()
            self.assertTrue(self.source.anchor_verified)
            self.assertEqual(app.auto,self.native["saved_auto_mode"])
            self.assertEqual(app.action(dict(op="settings",revision=self.source.revision,theme="itto",
                                             auto=target,preview=False))["auto"],target)
            again=player.Player();again.query=self.native_request;again.refresh()
            self.assertEqual(again.auto,target)

    def test_mutated_key_manifest_and_native_map(self):
        app=player.Player(); app.query=self.native_request
        self.native["saved_auto_mode"]="all"
        for obj,field,bad in [(self.native["parts"][12],"route_key","a"*64),
                    (self.native,"auto_scope",player.V3_ROUTE_KEYS),(self.native,"map_sha256","0"*64),
                    (self.source.doc,"evidence","different"),(self.source.doc,"default_scale",1.43),
                    (self.source.doc,"review_status","unreviewed"),(self.source.doc,"bvid","BV1ZZZZZZZZZ"),
                    (self.native,"auto_mark_allowed",False)]:
            with self.subTest(field=field),patch.dict(obj,{field:bad}):
                app.refresh();self.assertTrue(self.source.manual_only);self.assertEqual(app.auto,"off")
        with patch.dict(self.native,parts=self.native["parts"][:-1]):
            app.refresh();self.assertTrue(self.source.manual_only)
        app.refresh();self.assertEqual(app.auto,"all")
