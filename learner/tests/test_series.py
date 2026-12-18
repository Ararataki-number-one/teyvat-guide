"""Independent title expectations and zero-network multi-part CLI regression."""
from __future__ import annotations

import copy
import contextlib
import hashlib
import io
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from learner.groute_learner.captions import Cue, hint_at
from learner.groute_learner.cli import main
from learner.groute_learner.groute_io import KINDS, read_archive, validate, write_archive
from learner.groute_learner.series import match_videos, parse_parts, validate_series
from learner.groute_learner.series_catalog import (
    BUNDLED, BVID, build_catalog, load_catalog, parse_title, read_doc, reconcile, validate_manifest,
)

# One hand-transcribed row per supplied page. '-' is absent, not an interpolated range.
# fields: chest, oculus, wingdrop, button, blueprint, mora, achievement counter, shadow realm.
ROWS = """- 1 - - - 1 - -
1:19 2:8 - 1:8 1 - 18 -
20:26 9:15 1:7 - 2 - 25 1
27:46 16:19 - 9:27 - - 45 -
47:66 20:23 8:12 28:43 3 - 65 2
67:79 24:28 - 44:59 - - 78 -
80:88 29:31 13:15 - 4 - 87 3
89:97 32:38 - 60:64 - - 96 -
98:114 39:45 - - - - 113 -
115:127 46:48 - 65:78 - - 126 -
128:142 49:51 - 79:83 - - 141 -
143:158 52:58 - - - - 157 -
159:169 59:62 - 84:105 - - 168 -
170:182 63:64 - 106:115 - - 181 -
183:199 65:70 - 116:124 - - 198 -
200:216 71:76 - 125:128 - - 215 -
217:235 77:86 - 129:135 - - 234 -
236:245 87:93 16:23 136:140 5 - 244 4
246:254 94:96 24:26 - 6 - 253 -
255:270 97:100 27:31 - - - 269 -
271:279 101:103 32:37 - - - 278 -
280 104:106 - - - - 279 -
281:288 107:118 - - - - 287 -
289:301 119:127 38:43 - 7 - 300 5
302:313 128:133 - - - - 312 -
314:326 134:136 44:50 - 8 - 325 -
327:342 137:140 51:58 - 9 - 341 -
343:346 - - - - - 345 -
- - - - - - - -
- - - - - - - -
- - - - - - - -""".splitlines()
QUESTS = {2: ["雪原上的猎手", "影域的遗留"], 3: ["时常于水波之下"],
          7: ["伟大的心锁于纤细之链"], 8: ["简单零工"],
          9: ["为寻一块冰镜的碎片", "如汐歌幽诉之地", "潮自回声"],
          13: ["小小霜精大大烦恼"], 15: ["林场雪原"], 16: ["沉船驶过,没有敲钟", "在回环的宁静中"],
          22: ["如迷宫囚禁她的奴仆", "为她所颂轻柔之歌"], 23: ["未谢幕者"],
          24: ["一场特殊的选拔", "像一个雪球一样"], 29: ["残香之引后续"]}


class Titles(unittest.TestCase):
    def test_supplied_31part_utf8_bom_fixture_exact(self):
        self.assertEqual(hashlib.sha256(BUNDLED.read_bytes()).hexdigest(),
                         "2365ad3e99d1c8246bd80c6b8da90e9f60e05ca3a603a9ece5d6b11d75c1c513")
        original, manifest = read_doc(BUNDLED), load_catalog()
        self.assertEqual((manifest["duration"], manifest["bvid"]), (23005, BVID))
        self.assertEqual(len(manifest["parts"]), 31)
        names = ("chest", "oculus", "wingdrop", "button", "blueprint", "mora")
        for raw, p, row in zip(original["pages"], manifest["parts"], ROWS, strict=True):
            n = raw["page"]
            with self.subTest(part=n):
                self.assertEqual((p["part"], p["cid"], p["duration"], p["title"]),
                                 (n, raw["cid"], raw["duration"], raw["part"]))
                self.assertEqual(p["role"], "summary" if n in (1, 30) else "correction" if n == 31 else "main")
                self.assertIsNone(p["route"])
                self.assertEqual(p["status"], "metadata_only")
                self.assertFalse({"actual", "reconciliation", "points", "waypoints"} & p.keys())
                exp = p["expected"]
                want = {}
                *values, achievement, realm = row.split()
                for kind, token in zip(names, values, strict=True):
                    if token == "-":
                        continue
                    pair = list(map(int, token.split(":")))
                    want[kind] = list(range(pair[0], pair[-1]+1))
                self.assertEqual(exp["ids"], want)
                self.assertEqual(exp["ranges"], {k: [v[0], v[-1]] for k, v in want.items()})
                self.assertEqual(exp["counts"], {k: len(v) for k, v in want.items()})
                self.assertEqual(exp.get("achievement_count"), None if achievement == "-" else int(achievement))
                self.assertEqual(exp["realms"], [] if realm == "-" else [int(realm)])
                self.assertEqual(exp["quests"], QUESTS.get(n, []))

    def test_unknown_totals_and_correction_are_not_invented(self):
        doc = load_catalog()
        e = doc["expected"]
        self.assertEqual(e["numbered_counts"], dict(chest=346, oculus=140, button=140,
                                                     wingdrop=58, blueprint=9, mora=1))
        self.assertEqual(e["headline_counts"], dict(oculus=140, wingdrop=58, mora=120, achievement=345))
        self.assertEqual(e["unassigned_counts"], {"mora": 119})
        self.assertEqual(e["mentioned_without_count"], ["spincrystal"])
        self.assertEqual(e["correction_repeats"], {"chest": 36})
        self.assertEqual(e["numbered_overlaps"], {})
        self.assertEqual(e["realms"], [1, 2, 3, 4, 5])
        p29, p30, p31 = [p["expected"] for p in doc["parts"][-3:]]
        self.assertEqual(p29["extra_counts"], {"启圣之尘": 3})
        self.assertTrue(p29["counts_toward_exploration"])
        self.assertEqual(p30["level_summary"], {"oculus": {"level": 6, "surplus": 15},
                                               "wingdrop": {"level": 5, "surplus": 6}})
        self.assertEqual(p31["duplicate_counts"], {"chest": 36})
        self.assertFalse(p31["ids"])

    def test_extended_ranges_without_claims_for_unknown_data(self):
        title = "任意地区 共1个（280）成就数279 冰神瞳12–14 摩拉堆4~6 旋曜玉帛7-9【影域4】"
        e = parse_title(title)
        self.assertEqual(e["ids"], dict(chest=[280], oculus=[12, 13, 14], mora=[4, 5, 6],
                                        spincrystal=[7, 8, 9]))
        self.assertEqual(e["realms"], [])
        self.assertEqual(parse_title("标题里没有编号")["counts"], {})
        for bad in ("", "共2个(1-3)", "共3个(5-3)", "共99999个(1-99999)", "神瞳8-7", "神瞳1 神瞳2"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                parse_title(bad)

    def test_reject_truncation_duplicate_or_unknown_title(self):
        raw = read_doc(BUNDLED)
        for field, value in (("page", 2), ("part", ""), ("part", None), ("cid", raw["pages"][1]["cid"])):
            doc = copy.deepcopy(raw)
            doc["pages"][0][field] = value
            with self.assertRaises(ValueError):
                build_catalog(doc)
        raw["pages"].pop()
        with self.assertRaises(ValueError):
            build_catalog(raw)

    def test_reject_unsafe_or_mismatched_manifest(self):
        for name in ("../a.groute", "A/B.groute", "a:b.groute", "file://b", "P1.zip", "C:\\P01.groute"):
            doc = load_catalog()
            doc["parts"][0].update(route=name, status="learned")
            with self.assertRaises(ValueError):
                validate_manifest(doc)
        doc = load_catalog()
        doc["parts"][1]["expected"]["ids"]["chest"].pop()
        with self.assertRaisesRegex(ValueError, "title"):
            validate_manifest(doc)

    def test_candidate_label_is_not_confirmed_or_assigned_by_order(self):
        points = [
            {"id": "a", "kind": "chest", "label": 1},
            {"id": "b", "kind": "chest", "label": 1},
            {"id": "c", "kind": "chest", "label": 5, "collection_id": 3, "reviewed": True},
            {"id": "d", "kind": "oculus", "label": 99, "reviewed": True},
            {"id": "e", "kind": "other", "label": None}]
        data, checks = reconcile(points, parse_title("共3个(1-3) 神瞳1"))
        self.assertEqual(data["confirmed_ids"], {"chest": [3]})
        self.assertEqual(checks["missing"], {"chest": [2], "oculus": [1]})
        self.assertEqual(checks["duplicates"], {"chest": [1]})
        self.assertEqual(checks["unverified"], {"chest": [1, 2], "oculus": [1]})
        self.assertEqual(checks["unexpected"], {"oculus": [99]})
        self.assertEqual(checks["unscoped_counts"], {"other": 1})
        self.assertEqual(len(checks["unresolved"]), 4)

    def test_keyword_scope(self):
        for word, kind in [("冰神瞳", "oculus"), ("影生翼滴", "wingdrop"), ("纹路精巧的纽扣", "button"),
                           ("枪械蓝图", "blueprint"), ("摩拉堆", "mora"), ("旋曜玉帛", "spincrystal"),
                           ("宝箱获得摩拉 +20", "chest"), ("摩拉 +20", "other")]:
            with self.subTest(word=word):
                self.assertEqual(hint_at(2, [Cue(1, 3, word)], [])[1], kind)

    def test_part_range_selection(self):
        rows = load_catalog()["parts"]
        self.assertEqual(parse_parts("2-29", rows), set(range(2, 30)))
        self.assertEqual(parse_parts("main", rows), set(range(2, 30)))
        self.assertEqual(parse_parts("P02,6,p8-10", rows), {2, 6, 8, 9, 10})
        for value in ("0", "32", "-1", "3-2", "1, ", "3x", "1-9999999"):
            with self.assertRaises(ValueError):
                parse_parts(value, rows)


class Local(unittest.TestCase):
    def setUp(self):
        td = TemporaryDirectory()
        self.addCleanup(td.cleanup)
        self.path = Path(td.name)
        self.videos = self.path / "recordings"
        self.videos.mkdir()
        self.map = self.path / "map.gmap"
        self.core = self.path / "core.so"
        self.map.touch()
        self.core.touch()
        self.dest = self.path / "out"
        self.options = ["learn-series", BVID, "--map", str(self.map), "--core", str(self.core),
                        "-o", str(self.dest)]

    def cmd(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = main(list(args))
        return code, json.loads(out.getvalue()) if out.getvalue() else err.getvalue()

    def test_offline_manifest_and_no_fabricated_route(self):
        with patch("subprocess.run") as run, patch("learner.groute_learner.series.public_catalog") as online:
            status, result = self.cmd("learn-series", BVID, "--catalog-only", "-o", str(self.dest))
            self.assertEqual(status, 0)
            self.assertEqual(result["routes"], 0)
            self.assertEqual(self.cmd("validate", result["output"])[1]["verified_routes"], [])
            self.assertFalse(list(self.dest.glob("*.groute")))
            self.assertEqual(self.cmd(*self.options)[0], 2)
            run.assert_not_called()
            online.assert_not_called()

    def test_no_local_guessing_no_network_for_missing_and_ambiguous(self):
        for name in ("P2-demo.mp4", "P02.mkv", "005-other.webm", "P03 notes.txt",
                     "P04 BV1xx0000000.mkv", "40889157565.mkv"):
            (self.videos / name).touch()
        files = match_videos(self.videos, load_catalog())
        self.assertEqual({n: len(v) for n, v in files.items()}, {2: 2, 5: 1, 12: 1})
        with patch("subprocess.run") as run, patch("learner.groute_learner.series.learn") as learn:
            status, result = self.cmd(*self.options, "--videos", str(self.videos), "--parts", "2-4")
            self.assertEqual(status, 3)
            self.assertEqual(result["by_status"]["ambiguous"], [2])
            self.assertEqual(result["by_status"]["missing"], [3, 4])
            self.assertFalse(list(self.dest.glob("*.groute")))
            run.assert_not_called()
            learn.assert_not_called()

    def test_download_explicit_only_correct_selected_part_no_fallback(self):
        with patch("learner.groute_learner.series.learn", side_effect=RuntimeError("restricted")) as learn:
            self.assertEqual(self.cmd(*self.options, "--allow-public-download")[0], 2)
            learn.assert_not_called()
            status, result = self.cmd(*self.options, "--allow-public-download", "--parts", "2")
            self.assertEqual(status, 3)
            self.assertEqual(result["by_status"]["failed"], [2])
            self.assertEqual(learn.call_count, 1)
            args = learn.call_args[0][0]
            self.assertTrue(args.allow_public_download)
            self.assertEqual(args.source, f"https://www.bilibili.com/video/{BVID}/?p=2")
            self.assertFalse(list(self.dest.glob("*.groute")))

    def test_all_extended_types_realm_and_manual_numbers(self):
        self.assertEqual(KINDS, {"chest", "oculus", "wingdrop", "button", "blueprint", "mora",
                                 "spincrystal", "investigate", "other"})
        point = {"x": 3., "y": 2., "layer": 0, "segment": 1, "t": 2.,
                 "realm": "shadow_realm", "realm_index": 5}
        data = {"format_version": 1, "map": "demo.gmap", "series": {"bvid": BVID, "part": 24},
                "waypoints": [point], "points": [
                    dict(point, id="p"+str(i), kind=k, thumbnail="", hint="", collection_id=1)
                    for i, k in enumerate(sorted(KINDS))]}
        dest = self.path / "P24.groute"
        write_archive(dest, data, {})
        self.assertEqual(read_archive(dest), (data, {}))
        for key, value in (("realm", "unknown"), ("realm_index", 6), ("realm_index", True),
                           ("collection_id", 0), ("collection_id", False)):
            modified = copy.deepcopy(data)
            modified["points"][0][key] = value
            with self.assertRaises(ValueError):
                validate(modified, {})

    def test_conflicts_blocked_before_processing(self):
        self.dest.mkdir()
        reserved = self.dest / "P02.groute"
        reserved.write_text("not a video")
        with patch("learner.groute_learner.series.learn") as learn:
            self.assertEqual(self.cmd(*self.options, "--videos", str(self.videos), "--parts", "2")[0], 2)
            self.assertEqual(reserved.read_text(), "not a video")
            self.assertFalse((self.dest / "series.json").exists())
            learn.assert_not_called()
        source = self.dest / "series.json"
        source.write_bytes(BUNDLED.read_bytes())
        self.assertEqual(self.cmd(*self.options, "--catalog-only", "--catalog", str(source), "--force")[0], 2)
        self.assertEqual(source.read_bytes(), BUNDLED.read_bytes())

    def test_failed_public_download_is_not_a_batch_retry(self):
        with patch("learner.groute_learner.series.learn", side_effect=RuntimeError("Public download failed")) as run:
            code, result = self.cmd(*self.options, "--allow-public-download", "--parts", "2-4")
            self.assertEqual(code, 3)
            self.assertEqual(run.call_count, 1)
            self.assertEqual(result["by_status"]["failed"], [2])
            self.assertEqual(result["by_status"]["missing"], [3, 4])

    def test_metadata_cannot_claim_candidates_or_forged_roles(self):
        for patch_values in ({"actual": {}}, {"role": "main"}, {"cid": -1},
                             {"status": "learned", "route": "NUL.groute"}):
            manifest = load_catalog()
            manifest["parts"][0].update(patch_values)
            with self.assertRaises(ValueError):
                validate_manifest(manifest)
        invalid = self.path / "dup.json"
        invalid.write_text('{"parts":[],"parts":[]}')
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            read_doc(invalid)

    def test_manifest_wrong_binding_is_rejected(self):
        doc = load_catalog()
        doc["parts"][0].update(status="learned", route="P01.groute")
        dest = self.path / "series.json"
        dest.write_text(json.dumps(doc), encoding="utf-8")
        with self.assertRaises(ValueError):
            validate_series(dest)
        write_archive(self.path / "P01.groute", {
            "format_version": 1, "map": "map.gmap", "series": {"bvid": BVID, "part": 3},
            "waypoints": [dict(x=2, y=3, layer=1, segment=0, t=0)], "points": []}, {})
        with self.assertRaisesRegex(ValueError, "binding"):
            validate_series(dest)


if __name__ == "__main__":
    unittest.main()
