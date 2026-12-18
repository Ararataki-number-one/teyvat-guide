"""Explicit-part offline learning with optional public downloads.

The input directory is never recursively scanned. A local run never looks up
a Bilibili page. No HTML, episode title or correction note can create a point.
"""
from __future__ import annotations

from argparse import Namespace
from collections import defaultdict
import json
import logging
from pathlib import Path
import re
from subprocess import SubprocessError
from urllib.request import HTTPRedirectHandler, Request, build_opener

from .bilibili import _VIDEO_EXT
from .groute_io import read_archive, reviewer, sha256, validate_geometry
from .series_catalog import (BV, BVID, BUNDLED, MAX_SERIES, build_catalog, load_catalog, read_doc,
                             reconcile, validate_manifest, write_doc)

LOG = logging.getLogger(__name__)


def learn(args):
    # Keep the title catalog, local matching and launch UI stdlib-only.
    from .pipeline import learn as learn_video
    return learn_video(args)


def parse_parts(spec: str | None, available):
    allowed = {p["part"] for p in available}
    if spec is None or spec == "all":
        return allowed
    if spec == "main":
        return {p["part"] for p in available if p["role"] == "main"}
    result = set()
    for token in spec.split(","):
        m = re.fullmatch(r"[Pp]?([0-9]{1,4})(?:-[Pp]?([0-9]{1,4}))?", token.strip())
        if not m:
            raise ValueError("Use --parts 2-29,31 or --parts main/all")
        lo, hi = int(m[1]), int(m[2] or m[1])
        if not (1 <= lo <= hi <= 9999):
            raise ValueError("Expected an ascending range of positive part numbers")
        result.update(range(lo, hi + 1))
    if result - allowed:
        raise ValueError(f"Not in catalog: P{min(result - allowed)}")
    return result


class _NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, *unused):
        raise ValueError("Public metadata redirect rejected; supply a local pagelist")


def public_catalog(bvid: str) -> dict:
    """One fixed public view endpoint; no redirects, auth, cookies or fallback."""
    if not BV.fullmatch(bvid):
        raise ValueError("Invalid BV id")
    request = Request("https://api.bilibili.com/x/web-interface/view?bvid=" + bvid,
                      headers={"Accept": "application/json", "User-Agent": "TeyvatGuide/2"})
    with build_opener(_NoRedirect()).open(request, timeout=20) as response:
        data = response.read(MAX_SERIES + 1)
    if len(data) > MAX_SERIES:
        raise ValueError("Public catalog too large")
    doc = json.loads(data.decode("utf-8-sig"))
    if not isinstance(doc, dict) or doc.get("code") != 0:
        raise ValueError("Public metadata unavailable. Supply a local authorized catalog.")
    result = build_catalog(doc)
    if result["bvid"] != bvid:
        raise ValueError("Returned metadata does not match requested BV")
    return result


def _catalog(args):
    source = args.source
    if source and not BV.fullmatch(source):
        if args.command != "learn-series" or not Path(source).is_dir() or args.videos:
            raise ValueError("Supply a BV id, or a local video directory once")
        args.videos, source = Path(source), None
    if args.bv and source and args.bv != source:
        raise ValueError("Conflicting BV ids")
    bvid = args.bv or source
    if bvid and not BV.fullmatch(bvid):
        raise ValueError("Invalid BV id")
    if args.catalog or not bvid or bvid == BVID:
        result = load_catalog(args.catalog or BUNDLED)
    elif args.allow_public_download:
        result = public_catalog(bvid)
    else:
        raise ValueError("Supply --catalog PAGELIST.json; network access is off by default")
    if bvid and bvid != result["bvid"]:
        raise ValueError("Catalog BV id differs from the requested series")
    return result


def catalog_only(args):
    if args.catalog and args.catalog.resolve() == args.output.resolve():
        raise ValueError("Do not overwrite the pagelist")
    doc = _catalog(args)
    write_doc(doc, args.output, args.force)
    return {"output": str(args.output), "bvid": doc["bvid"], "parts": len(doc["parts"]),
            "expected": doc["expected"], "routes": 0, "evidence": doc["evidence"]}


def match_videos(folder: Path, series: dict):
    """A P-token, leading number or explicit CID, never sorted-directory position."""
    if not folder.is_dir():
        raise ValueError("--videos must be a local directory")
    found = defaultdict(list)
    cids = {str(p["cid"]): p["part"] for p in series["parts"] if "cid" in p}
    for path in sorted(folder.iterdir()):
        if path.is_symlink() or not path.is_file() or path.suffix.lower() not in _VIDEO_EXT:
            continue
        stem = path.stem
        explicit_bv = re.findall(r"BV[0-9a-zA-Z]{10}", stem)
        if explicit_bv and any(v != series["bvid"] for v in explicit_bv):
            continue
        tokens = re.findall(r"(?i)(?<![a-z0-9])p[_ -]?([0-9]{1,4})(?![a-z0-9])", stem)
        ids = set(map(int, tokens))
        if m := re.fullmatch(r"(?i)(?:cid[ _-]?)?([0-9]{1,19})", stem):
            if m[1] in cids:
                ids.add(cids[m[1]])
            elif len(m[1]) <= 4 and stem.isdigit():
                ids.add(int(m[1]))
        elif not tokens and (m := re.match(r"^([0-9]{1,4})[ _.\-]", stem)):
            ids.add(int(m[1]))
        if len(ids) > 1:
            raise ValueError(f"Conflicting P tokens in {path.name}")
        if ids:
            found[ids.pop()].append(path)
    return found


def _sidecars(path: Path, extensions):
    for extension in extensions:
        p = path.with_suffix(extension)
        if p.is_file() and not p.is_symlink():
            return p
    return None


def _one_part(args, row, video, bvid):
    number = row["part"]
    stem = f"P{number:02d}"
    binding = {"bvid": bvid, "part": number}
    if video is not None:
        captions = None if args.no_subtitles else _sidecars(
            video, (".zh.srt", ".srt", ".zh.vtt", ".vtt", ".cc.json", ".whisper.json"))
        chapters = _sidecars(video, (".chapters.json",))
        source = str(video.resolve())
    else:
        captions = chapters = None
        source = f"https://www.bilibili.com/video/{bvid}/?p={number}"
    out = args.output / (stem + ".groute")
    single = Namespace(**{**vars(args), "source": source, "title": row["title"],
                          "series_binding": binding, "output": out, "review": None, "pins": None,
                          "telemetry": args.output / (stem + ".ndjson") if args.telemetry else None,
                          "chapters": chapters, "subtitles": captions,
                          "allow_public_download": video is None and args.allow_public_download})
    result = learn(single)
    route, _ = read_archive(out)
    if route.get("series") != binding or not route["waypoints"]:
        raise ValueError("Output has no observed waypoints or mismatched series binding")
    actual, checks = reconcile(route["points"], row["expected"])
    row.update({"route": out.name, "status": "learned", "actual": actual, "reconciliation": checks,
                "media": "local" if video else "public", "samples": {
                    name: result[name] for name in ("frames", "tracked", "waypoints", "points")
                }})


def learn_series(args):
    if args.allow_public_download and not args.parts and not args.catalog_only:
        raise ValueError("For public downloads specify --parts explicitly (for example 2-3)")
    if (not args.videos and not args.allow_public_download and not args.catalog_only
            and not (args.source and Path(args.source).is_dir())):
        raise ValueError("Use --videos DIR. Public downloads are off by default.")
    if not args.catalog_only and (not args.map or not args.core or not args.map.is_file()
                                  or args.map.suffix != ".gmap" or not args.core.is_file()):
        raise ValueError("Learning requires a local --map FILE.gmap and --core LIBRARY")
    if args.review and args.review.suffix.lower() != ".html":
        raise ValueError("--review requires an HTML output")
    if args.output.is_symlink():
        raise ValueError("Refusing to write a series through an output directory symlink")
    if args.output.exists() and not args.output.is_dir():
        raise ValueError("Specify a directory with -o, not a file")
    matcher = None
    if getattr(args, "pins", None):
        if args.catalog_only:
            raise ValueError("Pin assignment requires observed routes, not --catalog-only")
        from .pin_snap import Matcher, attach_batch
        matcher = Matcher.from_args(args)
    doc = _catalog(args)
    if matcher and matcher.bvid and matcher.bvid != doc["bvid"]:
        raise ValueError("Pin table targets a different series")
    manifest = args.output / "series.json"
    selected = parse_parts(args.parts, doc["parts"])
    if not selected:
        raise ValueError("No selected parts")
    approved = selected if args.allow_public_download else set()
    if getattr(args, "public_parts", None):
        approved = parse_parts(args.public_parts, doc["parts"])
        if not args.allow_public_download or not approved or not approved <= selected:
            raise ValueError("--public-parts requires explicit download permission and must be a subset of --parts")
    matches = match_videos(args.videos, doc) if args.videos and not args.catalog_only else {}
    outputs = [manifest] + ([args.review] if args.review else [])
    for n in (() if args.catalog_only else selected):
        outputs.append(args.output / f"P{n:02d}.groute")
        if args.telemetry:
            outputs.append(args.output / f"P{n:02d}.ndjson")
    inputs = {v.resolve() for v in (args.catalog, args.map, args.core, args.prompt_template,
                                    args.loot_template, args.digit_font, BUNDLED, getattr(args, "pins", None)) if v}
    for path in outputs:
        if path.resolve() in inputs:
            raise ValueError("Output conflicts with input")
        if path.exists() and not path.is_file():
            raise ValueError(f"Output is not a file: {path}")
        if path.is_symlink() or (path.exists() and not args.force):
            raise FileExistsError(f"Output {path} unavailable; choose an empty directory")
    if not args.catalog_only:
        doc["evidence"] = "part_status_and_observed_candidates"
        doc["map"] = args.map.name
        doc["map_sha256"] = sha256(args.map)
        public_blocked = False
        for row in doc["parts"]:
            n = row["part"]
            if n not in selected:
                row["status"] = "not_selected"
                continue
            LOG.info("P%02d · %s", n, row["title"])
            videos = matches.get(n, [])
            if len(videos) > 1:
                LOG.warning("P%02d 对应多个文件，请只保留一个。", n)
                row["status"] = "ambiguous"
                continue
            if not videos and (n not in approved or public_blocked):
                LOG.warning("P%02d 未找到对应本地录像，未生成路线。", n)
                row["status"] = "missing"
                if public_blocked:
                    row["reason"] = "public_download_stopped"
                continue
            try:
                LOG.info("P%02d · %s", n, "读取本地录像" if videos else "按本次授权尝试公开下载")
                _one_part(args, row, videos[0] if videos else None, doc["bvid"])
                LOG.info("P%02d 已生成路线 · 可靠定位 %d/%d 帧 · %d 个候选，需人工核对",
                         n, row["samples"]["tracked"], row["samples"]["frames"], row["samples"]["points"])
            except (ValueError, RuntimeError, OSError, TypeError, KeyError,
                    OverflowError, SubprocessError) as exc:
                # Keep errors visible locally; never embed paths or download URLs in manifest diagnostics.
                LOG.warning("P%d: %s", n, exc)
                row["status"] = "failed"
                if not videos and (isinstance(exc, SubprocessError)
                                   or str(exc).startswith("Public download failed")):
                    # Don't turn a restriction or a timeout into a batch retry.
                    public_blocked = True
                    row["reason"] = "public_download_failed"
    by_status = {s: [p["part"] for p in doc["parts"] if p["status"] == s]
                 for s in sorted({r["status"] for r in doc["parts"]})}
    if matcher and by_status.get("learned"):
        summary = attach_batch(doc, args.output, args.output, matcher, in_place=True)
        LOG.info("跨分 P 一对一吸附 %d 个视频候选。未吸附的候选全部保留。", summary["matched_points"])
    doc["by_status"] = by_status
    write_doc(validate_manifest(doc), manifest, args.force)
    if args.review:
        reviewer(manifest, args.review, args.force)
    return {"output": str(manifest), "bvid": doc["bvid"], "parts": len(doc["parts"]),
            "routes": len(by_status.get("learned", [])), "by_status": by_status,
            **({"pin_snap": doc["pin_snap"]} if "pin_snap" in doc else {}),
            "partial": any(k in by_status for k in ("missing", "ambiguous", "failed"))}


def validate_series(path: Path, map_path: Path | None = None):
    doc = validate_manifest(read_doc(path))
    verified = []
    atlas = None
    if map_path:
        from .pin_snap import Map
        atlas = Map.read(map_path)
    digest = atlas.digest if atlas else doc.get("map_sha256")
    if map_path and (doc.get("map", map_path.name) != map_path.name
                     or doc.get("map_sha256", digest) != digest):
        raise ValueError("Series map mismatch")
    for row in doc["parts"]:
        if not row["route"]:
            continue
        file = path.parent / row["route"]
        if file.is_symlink() or not file.is_file():
            raise ValueError(f"P{row['part']}: missing or unsafe route file")
        route, _ = read_archive(file)
        if atlas:
            validate_geometry(route, atlas)
        if route.get("series") != {"bvid": doc["bvid"], "part": row["part"]}:
            raise ValueError(f"P{row['part']}: wrong series binding")
        if not digest:
            digest = route.get("map_sha256")
        if digest and route.get("map_sha256") != digest:
            raise ValueError(f"P{row['part']}: map digest mismatch")
        if route["map"] != doc.get("map", route["map"]) or (map_path and route["map"] != map_path.name):
            raise ValueError(f"P{row['part']}: map basename mismatch")
        if "expected" in row:
            actual, checks = reconcile(route["points"], row["expected"])
            if row.get("actual", actual) != actual or row.get("reconciliation", checks) != checks:
                raise ValueError(f"P{row['part']}: stale manifest accounting")
        verified.append(row["part"])
    return {"valid": True, "parts": len(doc["parts"]), "verified_routes": verified,
            "map_verified": bool(map_path and verified)}
