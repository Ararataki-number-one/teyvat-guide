#!/usr/bin/env python3
"""Offline verification of the user-supplied BV1BMgj6MEz4 V3 bundle and one time anchor.

These checks refer to package integrity, not geography, in-game pickup or permission
to redistribute. The source videos are not inputs to this checker.
"""
from __future__ import annotations

import argparse
from collections import Counter
import csv
import hashlib
from math import hypot
from io import BytesIO
from PIL import Image
from pathlib import Path
import json
import subprocess
import sys
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner.groute_learner.groute_io import KINDS, read_archive, sha256
from learner.groute_learner.series import validate_series
from learner.groute_learner.series_catalog import BVID, read_doc, validate_manifest
from learner.launcher_core import map_info

MAP_SHA = "98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db"
PNG_SHA = "b9a4f546eb0d5994620ddd6cfbf038c3a000fc0c8addc2a7f0868953a568b8e6"
ADDITIONS = {"evidence": "v3_supplied_video_routes_anchor_checked",
             "review_status": "anchor_verified_v3", "auto_mark_allowed": True,
             "auto_mark_requires_opt_in": True}


def anchor(w, pts):
    # Never bridge layers, segment jumps, discontinuities in stored order, or extrapolate.
    pairs = [(a, b) for a, b in zip(w, w[1:]) if a["t"] <= 75 < b["t"]
             and a["segment"] == b["segment"] and a["layer"] == b["layer"]]
    check(len(pairs) == 1, "P02: no unique contiguous bracket for 75 s")
    a, b = pairs[0]
    ratio = (75 - a["t"]) / (b["t"] - a["t"])
    x, y = [a[k] + ratio * (b[k] - a[k]) for k in ("x", "y")]
    error = hypot(x - 503, y - 4466)
    check(error < 5, "P02: 75 s interpolation misses the 5 px threshold")
    first = min(pts, key=lambda p:p["t"])
    check(min(p["t"] for p in w) == 64.5 and first["t"] == 90
          and not any(p["t"] in (12, 24, 32) for p in pts), "P02: unexpected prelude")
    return dict(t_s=75, target_xy=[503,4466], adjacent_waypoints=[a,b], fraction=ratio,
                interpolated_xy=[x,y], euclidean_error_px=error, strict_threshold_px=5,
                result="PASS", first_thumbnail_s=first["t"], first_thumbnail=first["thumbnail"],
                teaser_s_not_in_pack=[12,24,32])


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def audit(args):
    data = args.data
    manifest = data / "series.json"
    atlas = data / "snezhnaya_7_0.gmap"
    doc = validate_manifest(read_doc(manifest))
    original = {}
    if args.original:
        supplied = args.original / "series.json"
        src = validate_manifest(read_doc(supplied))
        check(set(x.name for x in args.original.glob("*.groute")) ==
              {f"P{i:02}.groute" for i in range(2, 30)}, "Unexpected source archives")
        check(doc == {**src, **ADDITIONS}, "Unexpected source manifest changes")
        original["source_manifest_sha256"] = sha256(supplied)
    check(all(type(doc.get(k)) is type(v) and doc[k] == v for k, v in ADDITIONS.items()), "Missing V3 safeguards")
    check(doc["bvid"] == BVID and doc["map_sha256"] == MAP_SHA == sha256(atlas),
          "Unexpected BV / map hash")
    if args.png:
        with Image.open(args.png) as img:
            check((img.format, img.mode, img.size) == ("PNG", "L", (7936, 4864)), "Invalid luma PNG")
        check(sha256(args.png) == PNG_SHA, "Unexpected input map")
        original["source_png_sha256"] = PNG_SHA
    info = map_info(atlas)
    catalog = read_doc(ROOT / "docs" / "catalog" / (BVID + ".series.json"))
    check(all(doc[k] == v for k, v in catalog.items() if k not in {"parts", "evidence"}),
          "Series metadata differs from bundled catalog")
    py = validate_series(manifest, atlas)  # includes complete static WebP decoding
    check(py == {"valid": True, "parts": 31, "verified_routes": list(range(2, 30)),
                 "map_verified": True}, "Expected exactly 28 main routes")
    check({p.name for p in data.iterdir()} ==
          {"series.json", atlas.name} | {f"P{i:02}.groute" for i in range(2, 30)},
          "Unexpected files in release data")
    rows, counts, expected, webps = [], Counter(), Counter(), set()
    calibration = None
    early = []
    for meta, row in zip(catalog["parts"], doc["parts"], strict=True):
        n = row["part"]
        check(all(row[k] == v for k, v in meta.items() if k not in ("route", "status")),
              f"P{n}: catalog differs")
        if n in (1, 30, 31):
            check(row["route"] is None and row["status"] == "metadata_only",
                  f"P{n}: must be metadata only")
            continue
        check(row["route"] == f"P{n:02}.groute" and row["role"] == "main",
              f"P{n}: unexpected filename or role")
        path = data / row["route"]
        if args.original:
            check(sha256(path) == sha256(args.original / row["route"]), f"P{n}: archive changed")
        route, thumbs = read_archive(path, decode_images=False)
        w, pts, source = route["waypoints"], route["points"], route["source"]
        check(source.get("part") == n and source.get("bvid") == BVID
              and source.get("author") == doc["author"] and source.get("title") == row["title"],
              f"P{n}: source metadata differs")
        check(w and pts and len(pts) == len(thumbs) and all(p["thumbnail"] for p in pts),
              f"P{n}: missing points / thumbnails")
        for p in pts:
            with Image.open(BytesIO(thumbs[p["thumbnail"]])) as img:
                check(img.format == "WEBP" and img.size == (480, 270)
                      and not getattr(img, "is_animated", False), f"P{n}: nonstandard screenshot")
                img.load()
            if p["t"] <= 32:
                early.append(dict(part=n, t_s=p["t"], id=p["id"]))
        allpos = w + pts
        check(all(0 <= p["x"] < 7936 and 0 <= p["y"] < 4864 and p["layer"] == 0 and
                  0 <= p["t"] <= row["duration"] for p in allpos),
              f"P{n}: out of map, layer or time range")
        segs = {x["segment"] for x in w}
        check(all(p["segment"] in segs for p in pts), f"P{n}: unknown segment")
        windows = {s: [x["t"] for x in w if x["segment"] == s] for s in segs}
        outside = sum(not min(windows[x["segment"]]) <= x["t"] <= max(windows[x["segment"]])
                      for x in pts)
        if n == 2:
            calibration = anchor(w, pts)
        webps.update(hashlib.sha256(t).digest() for t in thumbs.values())
        kinds = Counter(p["kind"] for p in pts)
        counts.update(kinds)
        expect = row["expected"]["counts"]
        expected.update(expect)
        check(kinds == Counter(row["actual"]["counts"]), f"P{n}: actual counts mismatch")
        delta = {k: kinds[k] - v for k,v in expect.items() if kinds[k] != v}
        repeats = len(pts) - len({(p["layer"],p["x"],p["y"]) for p in pts})
        with ZipFile(path) as z:
            key = hashlib.sha256(z.read("route.json")).hexdigest()
        rows.append(dict(part=f"P{n:02}", role=row["role"], title=row["title"], duration_s=row["duration"],
                         segments=len(segs), waypoints=len(w), points=len(pts), thumbnails=len(thumbs),
                         reviewed=sum(p.get("reviewed") is True for p in pts),
                         **{k: kinds[k] for k in sorted(KINDS)},
                         **{"title_" + k: expect.get(k, "") for k in sorted(KINDS)},
                         min_x=min(p["x"] for p in allpos), max_x=max(p["x"] for p in allpos),
                         min_y=min(p["y"] for p in allpos), max_y=max(p["y"] for p in allpos),
                         first_wp_s=min(p["t"] for p in w), last_wp_s=max(p["t"] for p in w),
                         first_point_s=min(p["t"] for p in pts), last_point_s=max(p["t"] for p in pts),
                         outside_segment_time=outside, bounds="PASS", archive_sha256=sha256(path),
                         route_json_sha256=key, thumbnail_pixels="480x270",
                         repeated_xy=repeats, points_le_32s=sum(p["t"] <= 32 for p in pts),
                         delta_vs_numbered_title="; ".join(f"{k}:{v:+}" for k,v in delta.items())))
    total = {k: sum(r[k] for r in rows)
             for k in ("segments", "waypoints", "points", "thumbnails", "reviewed", "outside_segment_time",
                       "repeated_xy", "points_le_32s")}
    check([total[k] for k in ("waypoints", "points", "thumbnails", "reviewed")] == [1692,436,436,0],
          "Unexpected V3 totals")
    cmd = subprocess.run([args.checker.resolve(strict=True), manifest, atlas], shell=False, timeout=180,
                         check=True, capture_output=True, text=True, encoding="utf-8")
    check("SERIES OK bvid=BV1BMgj6MEz4 parts=31 compiled=28 metadata_only=3 points=436 "
          "waypoints=1692 thumbnails=436 map_validated=yes" in cmd.stdout, "Native totals differ")
    for r in rows:
        check(f"P{int(r['part'][1:])} role=main points={r['points']} waypoints={r['waypoints']}"
              in cmd.stdout.splitlines(), "Native chapter counts differ")
    keys = "".join(r["route_json_sha256"] for r in rows)
    ordered = hashlib.sha256(keys.encode("ascii")).hexdigest()
    check(ordered == "a092fca18784f7b5e9a00c3563baf2626995063c5fa93574234d4aba366b169c",
          "Unexpected V3 route keys")
    output = args.out
    output.mkdir(parents=True, exist_ok=True)
    summary = dict(artifact="BV1BMgj6MEz4 P02-P29 supplied V3 routes", **original,
                   manifest_changes=ADDITIONS, manifest_sha256=sha256(manifest), atlas_sha256=MAP_SHA,
                   atlas_bytes=atlas.stat().st_size, map_info=info, metadata_only=[1,30,31],
                   validation=py, native=cmd.stdout.strip().splitlines()[-1], totals=total,
                   distinct_thumbnail_payloads=len(webps), actual_counts=dict(counts),
                   thumbnail_pixels=[480,270], ordered_route_key_sha256=ordered,
                   main_title_counts=dict(expected), p02_anchor=calibration,
                   parts_with_explicit_title_count_delta=[r["part"] for r in rows if r["delta_vs_numbered_title"]],
                   thumbnails_at_or_before_32s=early,
                   limits="Only the supplied archives, atlas and one time anchor were checked. "
                          "No source videos or gameplay; absent screenshots are not evidence of absent video scenes. "
                          "Time outside a segment window means no interpolation support at that point. "
                          "Repeated XY and repeated thumbnail payloads do not prove duplicate collection events.")
    (output / "r6-routes-native.txt").write_text(cmd.stdout, encoding="utf-8")
    (output / "r6-routes-audit.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    with (output / "r6-routes-by-part.csv").open("w", newline="", encoding="utf-8-sig") as fp:
        writer = csv.DictWriter(fp, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    print(json.dumps(summary, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    a = argparse.ArgumentParser(description=__doc__)
    a.add_argument("--data", type=Path, default=ROOT / "data" / "snezhnaya_7_0")
    a.add_argument("--checker", type=Path, required=True, help="built tg-series-check")
    a.add_argument("--original", type=Path, help="original, untouched user-supplied route folder")
    a.add_argument("--png", type=Path, help="original grayscale PNG for the supplied atlas")
    a.add_argument("--out", type=Path, default=ROOT / "docs" / "evidence")
    args = a.parse_args()
    audit(args)
