"""R7 physical layout and genuine V4 archive regressions; offline only."""
from copy import deepcopy
import json
import os
from pathlib import Path
import tempfile
import unittest
from zipfile import ZIP_STORED, ZipFile

from learner.groute_learner.groute_io import read_archive, validate, validate_geometry, write_archive
from learner.groute_learner.pin_snap import Map
from learner.groute_learner.yingyueyue_parser import boxes


ROOT = Path(__file__).resolve().parents[2]
LIVE = Path(os.environ.get("GT_R7_LIVE_DIR", ROOT / "tests/fixtures/genshin7_live"))


class LiveTests(unittest.TestCase):
    def test_physical_roi(self):
        for w, h, expected in (
                (1920, 1080, (48, 30, 240, 240)), (2560, 1440, (64, 40, 320, 320)),
                (1920, 1200, (63, 80, 210, 210)), (2560, 1600, (84, 107, 280, 280)),
                (3440, 1440, (64, 40, 320, 320))):
            with self.subTest(size=(w, h)):
                self.assertEqual(boxes(w, h, {})["minimap"], expected)
        self.assertEqual(boxes(2560, 1600, {"minimap": "83,107,280,280"})["minimap"],
                         (83, 107, 280, 280))
        with self.assertRaises(ValueError):
            boxes(2560, 1600, {"minimap": "2500,107,280,280"})

    @classmethod
    def setUpClass(cls):
        cls.path = LIVE / "P02_v4_tp.groute"
        cls.route, cls.images = read_archive(cls.path)

    def test_roundtrip_and_no_collection_side_effects(self):
        self.assertEqual((len(self.route["waypoints"]), len(self.route["points"]),
                          len(self.route["teleports"]), len(self.images)), (71, 27, 6, 33))
        self.assertEqual([t["segment"] for t in self.route["teleports"]], list(range(6)))
        self.assertEqual(self.route["teleports"][2]["kind"], "statue")
        self.assertNotIn(1, {p["segment"] for p in self.route["points"]})
        self.assertEqual(read_archive(self.path, decode_images=False), (self.route, self.images))
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "roundtrip.groute"
            write_archive(out, self.route, self.images)
            self.assertEqual(read_archive(out), (self.route, self.images))
        legacy = deepcopy(self.route)
        omit = {t["thumbnail"] for t in legacy.pop("teleports")}
        images = {k: v for k, v in self.images.items() if k not in omit}
        validate(legacy, images)
        self.assertEqual(legacy["points"], self.route["points"])

    def test_malformed_fields(self):
        for key, value in (
                ("layer", True), ("layer", 1), ("segment", 1), ("segment", 300),
                ("segment", 0.0), ("x", False), ("x", -1), ("x", float("nan")),
                ("y", float("inf")), ("x", 65535), ("label", " "), ("label", "\x00"),
                ("label", "中"*86), ("kind", "other"), ("thumbnail", "thumbs/no.webp"),
                ("thumbnail", "thumbs/../t.webp"), ("thumbnail", "https://invalid/a.webp")):
            doc = deepcopy(self.route)
            doc["teleports"][0][key] = value
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                validate(doc, self.images, decode_images=False)
        for key in self.route["teleports"][0]:
            doc = deepcopy(self.route)
            del doc["teleports"][0][key]
            with self.subTest(missing=key), self.assertRaises(ValueError):
                validate(doc, self.images, decode_images=False)
        for rows in (None, {}, "string", [self.route["teleports"][1]] * 4097):
            with self.assertRaises(ValueError):
                validate({**self.route, "teleports": rows}, self.images, decode_images=False)

    def test_preflight_rejects_non_image_and_unreferenced(self):
        key = self.route["teleports"][0]["thumbnail"]
        for payload in (b"not WebP", b"RIFF\x0c\x00\x00\x00WEBPVP8X\x00\x00\x00\x00"):
            with self.assertRaises(ValueError):
                validate(self.route, {**self.images, key: payload}, decode_images=False)
        with self.assertRaises(ValueError):
            validate(self.route, {**self.images, "thumbs/unused.webp": self.images[key]})
        images = dict(self.images)
        del images[key]
        with self.assertRaises(ValueError):
            validate(self.route, images, decode_images=False)

    def test_actual_geometry(self):
        atlas = Map(self.route["map"], self.route["map_sha256"], 6000, 6400, 1, 2.)
        validate_geometry(self.route, atlas)
        bad = deepcopy(self.route)
        bad["teleports"][0]["x"] = 9000
        with self.assertRaisesRegex(ValueError, "teleports"):
            validate_geometry(bad, atlas)
        with self.assertRaises(ValueError):
            validate({**bad, "map_info": dict(width=6000, height=6400, layers=1)}, self.images)
        if os.environ.get("GT_R7_FULL_MAP"):
            selected = Path(os.environ["GT_R7_FULL_MAP"])
            read_archive(self.path, map_path=selected)
            with tempfile.TemporaryDirectory() as d:
                path = Path(d) / "outside.groute"
                with ZipFile(path, "w", compression=ZIP_STORED) as z:
                    z.writestr("route.json", json.dumps(bad))
                    for name, payload in self.images.items():
                        z.writestr(name, payload)
                with self.assertRaisesRegex(ValueError, "teleports"):
                    read_archive(path, map_path=selected, decode_images=False)


if __name__ == "__main__":
    unittest.main()
