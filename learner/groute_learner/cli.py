"""Command-line entry points for offline route learning and validation."""

from __future__ import annotations

import argparse
import json
import logging
import math
from pathlib import Path
import subprocess
import sys

from . import __version__
from .video_pipeline import HWACCELS
from .groute_io import read_archive, reviewer
from .pipeline import calibrate, learn
from .bilibili import bili_url
from .series import catalog_only, learn_series, validate_series


def _real(value):
    number = float(value)
    if not math.isfinite(number) or abs(number) > 1e9:
        raise argparse.ArgumentTypeError("expected a finite number")
    return number


def _rotation(value):
    return math.nan if value.lower() == "auto" else _real(value)


def _positive(value):
    number = _real(value)
    if number <= 0:
        raise argparse.ArgumentTypeError("expected a positive number")
    return number


def _nonnegative(value):
    number = _real(value)
    if number < 0:
        raise argparse.ArgumentTypeError("cannot be negative")
    return number


def _seed(value):
    try:
        x, y, layer = value.split(",")
        return _nonnegative(x), _nonnegative(y), int(layer)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("use x,y,layer") from exc


def _shared_media(parser):
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--ffprobe", default="ffprobe")
    for name in ("minimap", "counter", "prompt", "loot"):
        parser.add_argument(f"--{name}", metavar="X,Y,W,H", help="Video pixel rectangle" +
                            ("" if name == "minimap" else " or 'off'"))
    _output(parser)


def _output(parser):
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("--force", action="store_true", help="Replace existing output files")


def _series_options(p):
    p.add_argument("source", nargs="?", help="BV id (or local directory for learn-series)")
    p.add_argument("--bv", "--bvid", help="Expected BV id; default catalog BV1BMgj6MEz4")
    p.add_argument("--catalog", "--pagelist", type=Path, help="Local pagelist JSON or prior series manifest")


def _pin_options(p, *, required=False):
    p.add_argument("--pins", type=Path, required=required, help="Local, authorized and calibrated pin table v1")
    p.add_argument("--pin-radius-m", type=_positive, default=6., help="Maximum eligible radius in meters")
    p.add_argument("--pin-window-s", type=_positive, default=1.5, help="Time support window within a segment")
    p.add_argument("--pin-margin", type=_nonnegative, default=.025, help="Defer close competing assignments")


def _learning_options(p, series=False):
    _pin_options(p)
    p.add_argument("--map", type=Path, required=not series, help="Matching compiled .gmap")
    p.add_argument("--core", type=Path, required=not series, help="Trusted native gtrack_core library (ABI v1)")
    if not series:
        p.add_argument("--title")
    p.add_argument("--allow-public-download", action="store_true",
                   help="Opt in only for a public recording you may download and process")
    s = p.add_mutually_exclusive_group()
    if not series:
        s.add_argument("--subtitles", type=Path, help="UTF-8 SRT, VTT, Bilibili CC JSON or Whisper JSON")
    s.add_argument("--no-subtitles", action="store_true", help="Disable auto-discovered captions")
    if not series:
        p.add_argument("--chapters", type=Path, help="yt-dlp-style JSON chapter array")
    p.add_argument("--speech-model", type=Path, help="Local faster-whisper CTranslate2 directory (optional)")
    p.add_argument("--language", default="zh", help="Local speech language")
    p.add_argument("--hwaccel", choices=HWACCELS, default="auto")
    p.add_argument("--fps", type=int, choices=range(1, 31), default=4, metavar="1..30")
    p.add_argument("--limit", type=int, help="Maximum number of sampled frames")
    p.add_argument("--scale", type=_positive, default=1.0, help="Map pixels per minimap pixel")
    p.add_argument("--rotation", type=_rotation, default=0.0, help="Frame-to-map clockwise degrees or auto")
    p.add_argument("--layer", type=int, default=-1, help="Map layer or -1 for all")
    p.add_argument("--seed", type=_seed, metavar="X,Y,LAYER", help="Optional initial map position")
    p.add_argument("--epsilon", type=_nonnegative, default=1.5, help="Simplification tolerance (map pixels)")
    p.add_argument("--max-gap", type=_positive, default=1.5, help="Split on longer tracking gaps (seconds)")
    p.add_argument("--max-jump", type=_positive, default=100, help="Split on larger jumps (map pixels)")
    p.add_argument("--min-score", type=_real, default=.45, help="Minimum accepted native score")
    p.add_argument("--relocalize-interval", type=_nonnegative, default=.75,
                   help="Minimum seconds between expensive global attempts while lost")
    p.add_argument("--ocr", choices=("builtin", "tesseract"), default="builtin")
    p.add_argument("--digit-font", type=Path, help="Optional TrueType font matching the on-screen counter")
    p.add_argument("--loot-language", help="Require local Tesseract reward OCR, e.g. chi_sim+eng")
    p.add_argument("--prompt-template", type=Path, help="Positive reference crop of the complete prompt ROI")
    p.add_argument("--loot-template", type=Path, help="Positive reference crop of the complete loot ROI")
    p.add_argument("--strict", action="store_true", help="Require both a +1 counter and a prompt/loot pair")
    thumbs = p.add_mutually_exclusive_group()
    thumbs.add_argument("--no-thumbnails", action="store_true")
    thumbs.add_argument("--event-thumbnails", action="store_true",
                        help="Use the sampled frame closest to the event instead of the 2-second lead-in")
    if series:
        p.add_argument("--telemetry", action="store_true", help="Write a per-part Pxx.ndjson stream")
    else:
        p.add_argument("--telemetry", type=Path, help="Stream sample decisions to NDJSON")
    p.add_argument("--review", type=Path, help="Also create a self-contained HTML editor")
    _shared_media(p)


def parser():
    root = argparse.ArgumentParser(prog="groute-learner", description="Learn .groute files from authorized recordings")
    root.add_argument("--version", action="version", version=__version__)
    sub = root.add_subparsers(dest="command", required=True)
    p = sub.add_parser("learn", help="Extract a route through native gtrack_core")
    p.add_argument("source", help="Local video, BV id or direct Bilibili video URL")
    _learning_options(p)
    p = sub.add_parser("learn-series", help="Learn separate .groute files and a series.json")
    _series_options(p)
    p.add_argument("--videos", "--local-dir", type=Path, help="Local folder with P01.mp4, P02.mkv, …")
    p.add_argument("--parts", help="2-29,31 or main/all; public downloads require an explicit selection")
    p.add_argument("--public-parts", help="Narrow explicit download permission to these selected missing parts only")
    p.add_argument("--catalog-only", action="store_true", help="Only write title metadata; no video access")
    _learning_options(p, series=True)
    p = sub.add_parser("snap-pins", help="Snap observed events to a registered local table, into new files")
    p.add_argument("route", type=Path, help="A .groute archive or series.json")
    p.add_argument("--map", type=Path, required=True)
    p.add_argument("-o", "--output", type=Path, required=True, help="New .groute file or new series folder")
    _pin_options(p, required=True)
    p = sub.add_parser("series-catalog", help="Parse title metadata without opening a video")
    _series_options(p)
    p.add_argument("--allow-public-download", action="store_true", help="Opt in to public metadata only")
    _output(p)
    p = sub.add_parser("calibrate", help="Draw all four ROI rectangles on a PNG preview")
    p.add_argument("source", type=Path)
    p.add_argument("--at", type=_nonnegative, default=0, help="Time in seconds")
    _shared_media(p)
    p = sub.add_parser("validate", help="Check archive, JSON, thumbnail and optional map integrity")
    p.add_argument("route", type=Path)
    p.add_argument("--map", type=Path)
    p = sub.add_parser("review", help="Make a self-contained local HTML editor")
    p.add_argument("route", type=Path)
    _output(p)
    p = sub.add_parser("bili-url", help="Normalize a BV id or URL without contacting Bilibili")
    p.add_argument("source")
    return root


def run(args):
    if args.command == "snap-pins":
        from .pin_snap import snap_existing
        return snap_existing(args)
    if args.command == "series-catalog":
        return catalog_only(args)
    if args.command in ("learn", "learn-series"):
        if args.limit is not None and args.limit <= 0:
            raise ValueError("--limit must be positive")
        if not -1 <= args.min_score <= 1:
            raise ValueError("--min-score must be in [-1,1]")
        return learn_series(args) if args.command == "learn-series" else learn(args)
    if args.command == "calibrate":
        return calibrate(args)
    if args.command == "review":
        if args.route.resolve() == args.output.resolve() or args.output.suffix.lower() != ".html":
            raise ValueError("Choose a new .html output")
        reviewer(args.route, args.output, args.force)
        return {"output": str(args.output)}
    if args.command == "bili-url":
        return {"url": bili_url(args.source)}
    if args.route.suffix.lower() == ".json":
        return validate_series(args.route, args.map)
    route, thumbs = read_archive(args.route, map_path=args.map)
    if args.map and "map_sha256" not in route:
        raise ValueError("Missing map SHA-256")
    return {"valid": True, "map": route["map"], "waypoints": len(route["waypoints"]),
            "points": len(route["points"]), "teleports": len(route.get("teleports", [])),
            "thumbnails": len(thumbs), "map_verified": bool(args.map)}


def main(argv=None):
    logging.basicConfig(format="%(levelname)s: %(message)s", level=logging.INFO)
    args = parser().parse_args(argv)
    try:
        result = run(args)
    except (ValueError, RuntimeError, OSError, TypeError, KeyError, OverflowError,
            subprocess.SubprocessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("Cancelled", file=sys.stderr)
        return 130
    print(json.dumps(result, ensure_ascii=False))
    return 3 if result.get("partial") else 0
