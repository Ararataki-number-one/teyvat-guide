"""R6: fail-closed status, anchor provenance, and fresh opt-in without Windows or a user DB."""
from __future__ import annotations

import csv
from pathlib import Path
import subprocess
import unittest
from unittest.mock import MagicMock, patch

from learner import player
from learner.groute_learner.series_catalog import validate_manifest


class PlayerPolicy(unittest.TestCase):
    def setUp(self):
        # Use the route.json identities from the reproducible audit. No test must
        # discover a user's own series or open a production progress database.
        source = player.Source()
        self.source = source
        source.doc = {**source.doc, "review_status":"anchor_verified_v3",
                      "evidence":"v3_supplied_video_routes_anchor_checked",
                      "map_sha256":player.SNEZH_SHA, "map":"snezhnaya_7_0.gmap", "default_scale":1.43,
                      "auto_mark_allowed":True, "auto_mark_requires_opt_in":True}
        report = Path(__file__).resolve().parents[2] / "docs" / "evidence" / "r6-routes-by-part.csv"
        with report.open(encoding="utf-8-sig", newline="") as fp:
            rows = {int(r["part"][1:]): r for r in csv.DictReader(fp)}
        self.assertEqual(list(rows), list(range(2, 30)))
        result = []
        for meta in source.doc["parts"]:
            n = meta["part"]
            if n in rows:
                meta["route"] = f"P{n:02}.groute"
            count = int(rows[n]["points"]) if n in rows else 0
            result.append(dict(number=n,available=n in rows,markable=n in rows,completed=0,
                               total=count,remaining=count,skipped=0,
                               route_key=rows[n]["route_json_sha256"] if n in rows else ""))
        self.response = dict(version=1,bvid=source.doc["bvid"],demo=False,current=2,
                             auto_mark_allowed=True,auto_mark_requires_opt_in=True,parts=result,
                             map_sha256=player.SNEZH_SHA,auto_scope=player.V3_ROUTE_KEYS,saved_auto_mode="off")
        source.series = Path("test-only.json")
        self.enterContext(patch.object(player,"discover",return_value=source))
        self.enterContext(patch.object(player.core,"default_config",return_value={"theme":"minimal","auto_mark_mode":"all"}))
        self.app = player.Player()
        def native(op, n=None, *, item=None):
            if op == "--r4-r16-save-auto":
                self.assertEqual(item[:3], ("--expect-auto-set",player.V3_ROUTE_KEYS,"--auto-mark-mode"))
                self.response["saved_auto_mode"]=item[-1]
                return {"auto_scope":player.V3_ROUTE_KEYS,"saved_auto_mode":item[-1]}
            return self.response
        self.query = self.enterContext(patch.object(self.app,"query",side_effect=native))

    def mode(self, mode):
        return self.app.action(dict(op="settings", revision=self.source.revision, theme="minimal",
                                    preview=False, auto=mode))["auto"]

    def test_fresh_opt_in_and_scope_switch(self):
        self.assertTrue(self.source.manual_only)
        self.assertEqual(self.mode("core"),"off")
        self.app.refresh()
        self.assertTrue(self.source.anchor_verified)
        self.assertFalse(self.source.manual_only or self.source.candidate or self.source.r5_p02)
        self.assertEqual((self.app.auto, self.app.theme),("off","minimal"))
        for mode in ("core","all","off","core"):
            self.assertEqual(self.mode(mode),mode)
        self.app.action(dict(op="switch",revision=self.source.revision,scope="real"))
        self.assertEqual(self.app.auto,"core")  # same verified set; not global consent

    def test_missing_policy_and_malformed_flags_do_not_enable(self):
        for flag in ("auto_mark_allowed","auto_mark_requires_opt_in"):
            for invalid in ("true",1,None,[]):
                with self.subTest(flag=flag, invalid=invalid), self.assertRaises(ValueError):
                    validate_manifest({**player.core.load_catalog(),flag:invalid})
            with patch.dict(self.response):
                del self.response[flag]
                self.app.refresh()
                self.assertTrue(self.source.manual_only)
                self.assertEqual(self.mode("all"),"off")
            with patch.dict(self.source.doc,{flag:False}):
                self.app.refresh()
                self.assertTrue(self.source.manual_only)
                self.assertEqual(self.mode("core"),"off")
        for key,bad in (("review_status","reviewed"),("evidence","forged"),("review_status","unreviewed")):
            with patch.dict(self.source.doc,{key:bad}):
                self.app.refresh()
                self.assertFalse(self.source.anchor_verified)
                self.assertTrue(self.source.manual_only)

    def test_no_stale_r5_warning_or_unverified_release_override(self):
        self.app.refresh()
        self.mode("all")
        with patch.dict(self.response["parts"][1], route_key=player.R5_P02_KEY):
            self.app.refresh()
            self.assertTrue(self.source.r5_p02 and self.source.candidate and self.source.manual_only)
            self.assertEqual(self.app.auto,"off")
        for change in ({"route_key":"a"*64},{"markable":False}):
            with patch.dict(self.response["parts"][21],change):
                self.app.refresh()
                self.assertFalse(self.source.r5_p02 or self.source.anchor_verified)
                self.assertTrue(self.source.manual_only)
                self.assertEqual(self.mode("all"),"off")
        self.app.refresh()
        self.assertFalse(self.source.r5_p02 or self.source.manual_only)
        self.assertEqual(self.app.auto,"all")  # original set restored after re-verification

    def test_policy_lost_before_launch_does_not_forward_consent(self):
        self.app.refresh()
        self.assertEqual(self.mode("core"),"core")
        with patch.object(player.subprocess,"Popen") as start, patch.dict(self.response,auto_mark_allowed=False):
            with self.assertRaises(ValueError):
                self.app.start(2)
            start.assert_not_called()
        self.assertEqual(self.app.auto,"off")
        self.query.side_effect = subprocess.TimeoutExpired("test",1)
        self.app.refresh()
        self.assertFalse(self.source.status)
        self.assertTrue(self.source.manual_only)
        self.assertEqual(self.mode("all"),"off")

    def test_running_disallows_new_consent(self):
        self.app.refresh()
        self.app.native=MagicMock()
        self.app.native.poll.return_value=None
        with self.assertRaises(ValueError):
            self.mode("all")
        self.assertEqual(self.app.auto,"off")

    def test_non_pinned_legacy_profile_cannot_import_consent(self):
        with patch.dict(self.source.doc, bvid="BV1test00000",map_sha256="0"*64,
                        review_status="reviewed", auto_mark_requires_opt_in=False):
            old = player.Player()
            self.assertEqual(old.auto,"off")
            status = {7:dict(markable=True)}
            self.source.apply_policy({"auto_mark_allowed":True},status)
            self.assertTrue(self.source.manual_only)
            self.source.apply_policy({"auto_mark_allowed":False},status)
            self.assertTrue(self.source.manual_only)
            self.source.apply_policy({"auto_mark_allowed":True},{})
            self.assertTrue(self.source.manual_only)


if __name__ == "__main__":
    unittest.main()
