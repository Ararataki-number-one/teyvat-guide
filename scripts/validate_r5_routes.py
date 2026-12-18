#!/usr/bin/env python3
"""Offline verification of the user-supplied BV1BMgj6MEz4 candidate bundle.

These checks refer to package integrity, not geography, in-game pickup or permission
to redistribute. The source videos are not inputs to this checker.
"""
from __future__ import annotations

import argparse
from collections import Counter
import csv
import hashlib
from math import hypot
from pathlib import Path
import json
import subprocess
import sys
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner.groute_learner.groute_io import KINDS, read_archive, sha256
from learner.groute_learner.series import validate_series
from learner.groute_learner.series_catalog import BVID, read_doc, validate_manifest, write_doc
from learner.launcher_core import map_info

MAP_SHA = "98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db"
PNG_SHA = "b9a4f546eb0d5994620ddd6cfbf038c3a000fc0c8addc2a7f0868953a568b8e6"
ADDITIONS = {"default_scale": 1.43, "evidence": "user_supplied_learned_routes_unreviewed",
             "review_status": "unreviewed", "auto_mark_allowed": False}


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
        check(src.get("evidence") == "pagelist_titles_only", "Expected supplied manifest")
        check(set(x.name for x in args.original.glob("*.groute")) ==
              {f"P{i:02}.groute" for i in range(2, 30)}, "Unexpected source archives")
        if args.annotate:
            check(not supplied.samefile(manifest) and doc in (src, {**src, **ADDITIONS}),
                  "Annotate only a separate unchanged staging copy")
            doc = {**src, **ADDITIONS}
            write_doc(doc, manifest, replace=True)
        check(doc == {**src, **ADDITIONS}, "Unexpected source manifest changes")
        original["source_manifest_sha256"] = sha256(supplied)
    check(all(doc.get(k) == v for k, v in ADDITIONS.items()), "Missing candidate safeguards")
    check(doc["bvid"] == BVID and doc["map_sha256"] == MAP_SHA == sha256(atlas),
          "Unexpected BV / map hash")
    if args.png:
        from PIL import Image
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
    calibration = []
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
              and source.get("uploader") == doc["author"] and source.get("title") == row["title"],
              f"P{n}: source metadata differs")
        check(w and pts and len(pts) == len(thumbs) and all(p["thumbnail"] for p in pts),
              f"P{n}: missing points / thumbnails")
        check(len(w) == row["samples"]["waypoints"] and len(pts) == row["samples"]["points"],
              f"P{n}: sample counts disagree")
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
            for t in (74, 76):
                sample = next(x for x in w if x["t"] == t)
                calibration.append({"second": t, "x": sample["x"], "y": sample["y"],
                                    "distance_px_to_75s_sample": round(hypot(
                                        sample["x"] - 503, sample["y"] - 4466), 2)})
        webps.update(hashlib.sha256(t).digest() for t in thumbs.values())
        kinds = Counter(p["kind"] for p in pts)
        counts.update(kinds)
        expect = row["expected"]["counts"]
        expected.update(expect)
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
                         route_json_sha256=key, source_video_scale=source["video_scale"]))
    total = {k: sum(r[k] for r in rows)
             for k in ("segments", "waypoints", "points", "thumbnails", "reviewed", "outside_segment_time")}
    check([total[k] for k in ("waypoints", "points", "thumbnails", "reviewed")] == [1922,448,448,0],
          "Unexpected candidate totals")
    cmd = subprocess.run([args.checker.resolve(strict=True), manifest, atlas], shell=False, timeout=180,
                         check=True, capture_output=True, text=True, encoding="utf-8")
    check("SERIES OK bvid=BV1BMgj6MEz4 parts=31 compiled=28 metadata_only=3 points=448 "
          "waypoints=1922 thumbnails=448 map_validated=yes" in cmd.stdout, "Native totals differ")
    for r in rows:
        check(f"P{int(r['part'][1:])} role=main points={r['points']} waypoints={r['waypoints']}"
              in cmd.stdout.splitlines(), "Native chapter counts differ")
    output = args.out
    output.mkdir(parents=True, exist_ok=True)
    summary = dict(artifact="BV1BMgj6MEz4 P02-P29 supplied candidate routes", **original,
                   manifest_changes=ADDITIONS, manifest_sha256=sha256(manifest), atlas_sha256=MAP_SHA,
                   atlas_bytes=atlas.stat().st_size, map_info=info, metadata_only=[1,30,31],
                   validation=py, native=cmd.stdout.strip().splitlines()[-1], totals=total,
                   distinct_thumbnail_payloads=len(webps), actual_candidates=dict(counts),
                   main_title_counts=dict(expected), calibration_75s_xy=[503,4466],
                   p02_adjacent_samples=calibration, field_verified_routes=0,
                   warning="Structural checks only. P02 coordinates near 75s conflict with calibration. "
                           "Candidate progress is not completeness, manual review or proof of collection.")
    (output / "r5-series-native.txt").write_text(cmd.stdout, encoding="utf-8")
    (output / "r5-series-audit.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    with (output / "r5-series-parts.csv").open("w", newline="", encoding="utf-8-sig") as fp:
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
    a.add_argument("--annotate", action="store_true", help="only on separate staging copy with --original")
    a.add_argument("--out", type=Path, default=ROOT / "docs" / "evidence")
    args = a.parse_args()
    if args.annotate and not args.original:
        a.error("--annotate requires a separate --original")
    audit(args)
