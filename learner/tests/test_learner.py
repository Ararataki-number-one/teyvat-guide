"""Offline unit suite. No compiler, media service, GPU, browser or game required."""
from __future__ import annotations

import copy
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from zipfile import ZipFile, ZIP_DEFLATED

import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from learner.groute_learner.captions import Cue, hint_at, parse_captions, parse_chapters
from learner.groute_learner.yingyueyue_parser import Glyphs, Signals, boxes, transition, reward_row
from learner.groute_learner.video_pipeline import Decoder, Video
from learner.groute_learner.motion import Fusion, Sample, Segments, simplify
from learner.groute_learner.gtrack_binding import Pose
from learner.groute_learner.groute_io import read_archive, write_archive, validate, reviewer
from learner.groute_learner.bilibili import bili_url, resolve


def pose(x=10.0, y=20.0, layer=0):
    return Pose(x, y, layer, .94, None, 1, 1.0, .0)


def sample(t, segment=0):
    return Sample(t, pose(x=20 + t), segment)


def signal(number=None, prompt=False, loot=False):
    return Signals(number, prompt, loot)


class Temp(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.tmp = Path(directory.name)

    def file(self, name, text):
        path = self.tmp / name
        path.write_text(text, encoding="utf-8")
        return path


class Sources(Temp):
    def test_canonical_url_and_part(self):
        self.assertEqual(bili_url("BV1ab4y1X7zz"), "https://www.bilibili.com/video/BV1ab4y1X7zz/?p=1")
        self.assertEqual(bili_url("http://m.bilibili.com/video/BV1ab4y1X7zz?p=2&share=abc#t=88"),
                         "https://www.bilibili.com/video/BV1ab4y1X7zz/?p=2")

    def test_reject_untrusted_url(self):
        for bad in (
            "https://www.bilibili.com.evil.test/video/BV1ab4y1X7zz",
            "https://evil.test@www.bilibili.com/video/BV1ab4y1X7zz",
            "https://www.bilibili.com/video/BV1ab4y1X7zz?p=0",
            "https://www.bilibili.com/video/BV1ab4y1X7zz?p=1&p=2",
            "https://b23.tv/abcd", "file:///tmp/video.mp4", "BV1a", "BV1ab4y1X7zz\n",
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                bili_url(bad)

    def test_local_never_fetches(self):
        video = self.file("演示.mkv", "")
        sub = self.file("演示.srt", "")
        with patch("subprocess.run") as run:
            src = resolve(str(video), self.tmp, False)
            self.assertEqual(src.subtitles, sub)
            self.assertEqual(src.reference, "local")
            with self.assertRaisesRegex(ValueError, "off by default"):
                resolve("BV1ab4y1X7zz", self.tmp, False)
            run.assert_not_called()

    def test_public_download_contract_without_network(self):
        self.file("video.mkv", "")
        self.file("video.info.json", '{"title":"Demo","chapters":[{"start_time":0}]}')
        chosen = self.file("video.zh-Hans.srt", "")
        self.file("video.ai-zh.srt", "")
        with patch("subprocess.run", return_value=subprocess.CompletedProcess([], 0)) as run:
            src = resolve("BV1ab4y1X7zz", self.tmp, True)
            cmd = run.call_args.args[0]
            self.assertTrue(all(v in cmd for v in ("--ignore-config", "--no-plugin-dirs",
                                                   "--write-auto-subs", "--write-subs", "--no-playlist")))
            self.assertNotIn("--cookies", cmd)
            self.assertTrue(cmd[-1].endswith("/?p=1"))
            self.assertEqual(src.title, "Demo")
            self.assertEqual(src.subtitles, chosen)
            self.assertEqual(src.chapters, [{"start_time": 0}])

    def test_failure_no_alternate_access_path(self):
        with patch("subprocess.run", return_value=subprocess.CompletedProcess([], 1)) as run:
            with self.assertRaisesRegex(RuntimeError, "Public download failed"):
                resolve("BV1ab4y1X7zz", self.tmp, True)
            self.assertEqual(run.call_count, 1)

    def test_cc_srt_vtt_and_whisper(self):
        expected = Cue(1.25, 3.5, "调查 宝箱")
        for file, content in (
            ("cc.json", '{"body":[{"from":1.25,"to":3.5,"content":"调查 宝箱"}]}'),
            ("cc.srt", "\ufeff1\n00:00:01,250 --> 00:00:03,500\n调查\n<i>宝箱</i>\n"),
            ("cc.vtt", "WEBVTT\n\n00:01.250 --> 00:03.500 align:start\n调查   宝箱\n")
        ):
            with self.subTest(file=file):
                self.assertEqual(parse_captions(self.file(file, content)), [expected])
        whisper = self.file("speech.json", '{"segments":[{"start":1,"end":2,"text":"神瞳"}]}')
        self.assertEqual(parse_captions(whisper), [Cue(1, 2, "神瞳", "speech")])

    def test_chapter_bounds_and_keyword_priority(self):
        chapters = parse_chapters({"chapters": [
            {"start_time": 0, "title": "调查"}, {"start_time": 7, "title": "第二段"}
        ]}, duration=15)
        self.assertEqual([c.end for c in chapters], [7, 15])
        self.assertEqual(hint_at(8, [Cue(1, 2, "宝箱")], chapters), ("第二段", "other", "chapter"))
        self.assertEqual(hint_at(8, [Cue(7, 9, "找到神瞳")], chapters), ("找到神瞳", "oculus", "caption"))
        self.assertEqual(hint_at(8, [Cue(1, 2, "宝箱")], [], floor=7), ("", "other", ""))

    def test_malformed_captions(self):
        for file, content in [("bad.vtt", "00:77.000 --> 01:04.000\nX"),
                              ("bad.srt", "garbage"), ("bad.json", '{"body":[{}]}')]:
            with self.subTest(file=file), self.assertRaises(ValueError):
                parse_captions(self.file(file, content))


class Decode(unittest.TestCase):
    def test_retry_after_partial_stream_does_not_duplicate(self):
        class Failing(Decoder):
            def _frames(self, accel):
                yield 1
                if accel == "auto":
                    raise RuntimeError("driver")
                yield 2
                yield 3
        decoder = Failing(Video(Path("."), 640, 360, None, []), 4)
        with self.assertLogs(level="WARNING"):
            self.assertEqual(list(decoder), [(0, 1), (.25, 2), (.5, 3)])
        self.assertTrue(decoder.retried)
        self.assertEqual(decoder.selected, "none")

    def test_decode_error_not_silently_accepted(self):
        class Empty(Decoder):
            def _frames(self, accel):
                return iter(())
        decoder = Empty(Video(Path("."), 640, 360, None, []), 4, "none")
        with self.assertRaises(RuntimeError):
            list(decoder)


class HUDTests(unittest.TestCase):
    def test_bounds_and_aspect(self):
        self.assertEqual(boxes(1920, 1080, {})["minimap"], (48, 30, 240, 240))
        self.assertEqual(boxes(3440, 1440, {})["minimap"], (64, 40, 320, 320))
        self.assertEqual(boxes(960, 540, {})["prompt"], (560, 252, 150, 60))
        self.assertIsNone(boxes(960, 540, {"loot": "off"})["loot"])
        with self.assertRaises(ValueError):
            boxes(960, 540, {"minimap": "-1,0,64,64"})

    def test_interstitials(self):
        for level, name in ((0, "black"), (245, "white"), (128, None)):
            self.assertEqual(transition(np.full((240, 320, 3), level, dtype="uint8")), name)

    def test_actual_digit_pixels(self):
        glyph = Glyphs()
        for value in ("021", "122", "007", "384", "659"):
            with self.subTest(value=value):
                im = Image.new("RGB", (100, 36), "#172a35")
                ImageDraw.Draw(im).text((6, 3), value, fill="white", font=ImageFont.load_default(size=24))
                self.assertEqual(glyph.number(np.asarray(im)), int(value))
        self.assertIsNone(glyph.number(np.zeros((32, 80, 3), dtype="uint8")))

    def test_icon_without_text_rejected(self):
        im = Image.new("RGB", (140, 80), "#142535")
        draw = ImageDraw.Draw(im)
        draw.ellipse((8, 25, 27, 44), fill="#fbc250")
        self.assertFalse(reward_row(np.asarray(im)))
        draw.text((40, 25), "Mora", font=ImageFont.load_default(size=16), fill="white")
        self.assertTrue(reward_row(np.asarray(im)))


class Movement(unittest.TestCase):
    def test_douglas_peucker_pins_and_loop(self):
        samples = [sample(t) for t in range(12)]
        self.assertEqual([p["t"] for p in simplify(samples, 1, {4})], [0, 4, 11])
        loop = [Sample(i, pose(x), 0) for i, x in enumerate((2, 10, 2))]
        self.assertEqual(len(simplify(loop, 1, set())), 3)
        self.assertEqual(len(simplify(samples, 0, set())), 12)

    def test_segments_never_connect_over_gaps_or_layers(self):
        motion = Segments(1, 40)
        for t, p in [(0, pose()), (1, pose()), (3, pose()), (4, pose(layer=1)), (5, pose(100, layer=1))]:
            motion.add(t, p)
        motion.cut(5.5, "black")
        motion.cut(5.7, "white")
        motion.add(6, pose())
        self.assertEqual([c["reason"] for c in motion.cuts], ["gap", "layer", "jump", "black"])
        self.assertEqual([s.segment for s in motion.samples], [0, 0, 1, 2, 3, 4])
        self.assertEqual(len(simplify(motion.samples, 1000, set())), 6)

    def test_number_requires_stability_and_increment(self):
        events = Fusion(thumbnails=False)
        for i, n in enumerate([1, 1, 2, 1, 1, 4, 4, 5, 5]):
            events.feed(sample(i / 4), signal(n), None)
        points, thumbs, _ = events.finish([], [])
        self.assertEqual(len(points), 1)
        self.assertEqual(points[0]["label"], 5)
        self.assertEqual(points[0]["t"], 1.75)
        self.assertEqual(thumbs, {})
        self.assertEqual(events.finish([], [], strict=True)[0], [])

    def test_prompt_loot_counter_dedup_and_no_flower(self):
        events = Fusion(thumbnails=False)
        for i, s in enumerate([signal(7), signal(7, True), signal(7), signal(8, False, True),
                               signal(8, False, True), signal(8, True), signal(8)]):
            events.feed(sample(i / 4), s, None)
        points, _, pins = events.finish([Cue(0, 2, "宝箱")], [], strict=True)
        self.assertEqual([p["kind"] for p in points], ["chest"])
        self.assertEqual(pins, {.5})

    def test_no_signal_across_cut_or_from_caption_alone(self):
        events = Fusion(thumbnails=False)
        events.feed(sample(0), signal(7), None)
        events.feed(sample(.25), signal(7, True), None)
        events.feed(sample(.5, 1), signal(8, False, True), None)
        events.feed(sample(.75, 1), signal(8), None)
        self.assertEqual(events.finish([Cue(0, 2, "宝箱")], [])[0], [])


class Archive(Temp):
    def setUp(self):
        super().setUp()
        self.path = self.tmp / "test.groute"
        self.route = {
            "format_version": 1, "map": "测试.gmap", "waypoints": [sample(1).record()],
            "points": [{**sample(1).record(), "kind": "chest", "hint": "点燃火把",
                        "thumbnail": "thumbs/p0001.webp", "id": "p0001"}]
        }
        buf = io.BytesIO()
        Image.new("RGB", (480, 270), "navy").save(buf, "WEBP")
        self.images = {"thumbs/p0001.webp": buf.getvalue()}

    def test_deterministic_round_trip_and_no_overwrite(self):
        write_archive(self.path, self.route, self.images)
        self.assertEqual(read_archive(self.path), (self.route, self.images))
        data = self.path.read_bytes()
        with self.assertRaises(FileExistsError):
            write_archive(self.path, self.route, self.images)
        write_archive(self.path, self.route, self.images, replace=True)
        self.assertEqual(data, self.path.read_bytes())

    def test_crc_or_header_corruption(self):
        write_archive(self.path, self.route, self.images)
        original = self.path.read_bytes()
        for index in (14, 40, len(original) - 6):
            raw = bytearray(original)
            raw[index] ^= 1
            self.path.write_bytes(raw)
            with self.assertRaises(ValueError):
                read_archive(self.path)

    def test_traversal_and_deflate_rejected(self):
        with ZipFile(self.path, "w") as z:
            z.writestr("route.json", json.dumps(self.route))
            z.writestr("../test", "x")
        with self.assertRaises(ValueError):
            read_archive(self.path)
        with ZipFile(self.path, "w", compression=ZIP_DEFLATED) as z:
            z.writestr("route.json", json.dumps(self.route))
        with self.assertRaises(ValueError):
            read_archive(self.path)

    def test_duplicate_key_rejected(self):
        with ZipFile(self.path, "w") as z:
            z.writestr("route.json", '{"map":"a.gmap","map":"b.gmap"}')
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            read_archive(self.path)

    def test_missing_thumbnail_and_invalid_fields(self):
        for key, value in (("x", float("nan")), ("y", True), ("id", "a/<"), ("kind", "any"),
                           ("layer", -1), ("t", -3), ("thumbnail", "../x.webp"), ("hint", 33)):
            with self.subTest(key=key), self.assertRaises(ValueError):
                invalid = copy.deepcopy(self.route)
                invalid["points"][0][key] = value
                validate(invalid, self.images)
        with self.assertRaises(ValueError):
            validate(self.route, {})
        self.route["points"].append(self.route["points"][0])
        with self.assertRaises(ValueError):
            validate(self.route, self.images)

    def test_generated_reviewer_never_interpolates_user_markup(self):
        payload = "</script><script>window.hijacked=1</script>"
        self.route["points"][0]["hint"] = payload
        write_archive(self.path, self.route, self.images)
        page = self.tmp / "review.html"
        reviewer(self.path, page)
        html = page.read_text(encoding="utf-8")
        self.assertNotIn(payload, html)
        self.assertNotIn("<!--ROUTE_BYTES-->", html)
        self.assertNotIn(".innerHTML", html)
        self.assertIn("connect-src 'none'", html)


if __name__ == "__main__":
    unittest.main()
