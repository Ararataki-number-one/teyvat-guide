"""Video CLI orchestration. Only the explicit BV import enters the network path."""

from __future__ import annotations

from contextlib import contextmanager, closing
from dataclasses import asdict
import json
import logging
from pathlib import Path
from tempfile import TemporaryDirectory
import time

from .captions import parse_captions, parse_chapters, local_speech
from .yingyueyue_parser import boxes, calibration_image, crop, transition, HUD
from .video_pipeline import Decoder, probe
from .motion import Fusion, Segments, simplify
from .gtrack_binding import GT_AUTO, GT_LOCAL_ONLY, GT_GLOBAL, GT_LOCAL, Tracker
from .groute_io import atomic_output, reviewer, sha256, write_archive
from .bilibili import read_json, resolve

LOG = logging.getLogger(__name__)


def _regions(args, video):
    return boxes(video.width, video.height, {
        k: getattr(args, k) for k in ("minimap", "counter", "prompt", "loot")
    })


def _check_paths(args, inputs):
    outputs = [p for p in (args.output, getattr(args, "review", None), getattr(args, "telemetry", None)) if p]
    seen = {p.resolve() for p in inputs if p}
    for p in outputs:
        if p.resolve() in seen:
            raise ValueError(f"Output conflicts with an input or another output: {p}")
        if p.exists() and not args.force:
            raise FileExistsError(f"{p} exists; choose another output or pass --force")
        seen.add(p.resolve())


@contextmanager
def _log_file(path, force):
    if path is None:
        yield None
    else:
        with atomic_output(path, replace=force) as tmp, tmp.open("w", encoding="utf-8", newline="\n") as f:
            yield f


def _emit(f, data):
    if f is not None:
        f.write(json.dumps(data, separators=(",", ":"), allow_nan=False, ensure_ascii=False) + "\n")


def calibrate(args):
    if args.output.suffix.lower() != ".png":
        raise ValueError("Use --output preview.png")
    _check_paths(args, [args.source])
    video = probe(args.source, args.ffprobe)
    decoder = Decoder(video, 4, "none", args.ffmpeg, limit=round(args.at * 4) + 1)
    regions = _regions(args, video)
    last = None
    with closing(iter(decoder)) as frames:
        for t, frame in frames:
            last = t
    if last is None or last < args.at - .25:
        raise ValueError("Requested calibration timestamp is beyond the clip")
    preview = calibration_image(frame, regions)
    with atomic_output(args.output, replace=args.force) as tmp:
        preview.save(tmp, format="PNG")
    return {"output": str(args.output), "t": last, "regions": regions}


def learn(args):
    started = time.perf_counter()
    if args.output.suffix.lower() != ".groute":
        raise ValueError("Use --output NAME.groute")
    if args.review and args.review.suffix.lower() != ".html":
        raise ValueError("--review needs an .html path")
    if args.map.suffix != ".gmap" or not args.map.is_file():
        raise ValueError("Expected --map FILE.gmap")
    if args.max_gap < 1 / args.fps:
        raise ValueError("--max-gap must be at least one sampling interval")
    matcher = None
    if getattr(args, "pins", None):
        from .pin_snap import Matcher, attach
        matcher = Matcher.from_args(args)
    with TemporaryDirectory(prefix="groute-work-") as temp:
        work = Path(temp)
        src = resolve(args.source, work, args.allow_public_download)
        subtitles = args.subtitles or (None if args.no_subtitles else src.subtitles)
        _check_paths(args, [src.path, args.map, args.core, subtitles, args.chapters,
                            args.prompt_template, args.loot_template, args.digit_font, getattr(args, "pins", None)])
        video = probe(src.path, args.ffprobe)
        regions = _regions(args, video)
        decoder = Decoder(video, args.fps, args.hwaccel, args.ffmpeg, args.limit)
        captions = parse_captions(subtitles) if subtitles else []
        chapters = parse_chapters(
            read_json(args.chapters) if args.chapters else (src.chapters or video.chapters), video.duration
        )
        if args.speech_model:
            captions = sorted(captions + local_speech(decoder, args.speech_model, work, args.language))
        if not captions:
            LOG.warning("No captions loaded. Only available chapter titles can supply hints.")
        hud = HUD(regions, digit_font=args.digit_font, prompt_template=args.prompt_template,
                  loot_template=args.loot_template, ocr=args.ocr, loot_language=args.loot_language)
        segments = Segments(args.max_gap, args.max_jump)
        events = Fusion(thumbnails=not args.no_thumbnails, event_thumbnails=getattr(args, "event_thumbnails", False))
        counts = dict(frames=0, black=0, white=0, lost=0, weak=0, local=0, global_hits=0)
        with (Tracker(args.core, args.map, scale=args.scale, rotation=args.rotation, layer=args.layer) as tracker,
              _log_file(args.telemetry, args.force) as log, closing(iter(decoder)) as frames):
            if args.seed:
                tracker.seed(*args.seed)
            in_transition = False
            next_global = -1.0
            for t, frame in frames:
                counts["frames"] += 1
                if counts["frames"] == 1 or counts["frames"] % (args.fps * 15) == 0:
                    length = f"{video.duration:.0f}" if video.duration else "?"
                    LOG.info("解码 %.1f/%s 秒 · 已跟踪 %d 帧", t, length, len(segments.samples))
                color = transition(frame)
                if color:
                    if not in_transition:
                        tracker.reset()
                        segments.cut(t, color)
                        events.clear()
                    in_transition = True
                    next_global = -1.0
                    counts[color] += 1
                    _emit(log, {"t": t, "status": color})
                    continue
                in_transition = False
                mode = GT_LOCAL_ONLY if t < next_global else GT_AUTO
                pose = tracker.track(crop(frame, regions["minimap"]), t, mode)
                if pose is None or pose.score < args.min_score:
                    # Bound expensive full-map attempts while the HUD is absent.
                    if mode == GT_AUTO:
                        next_global = t + args.relocalize_interval
                    reason = "weak" if pose else "lost"
                    counts[reason] += 1
                    _emit(log, {"t": t, "status": reason, "score": pose.score if pose else None})
                    continue
                next_global = -1.0
                status = "local" if pose.status == GT_LOCAL else "global_hits"
                counts[status] += 1
                sample = segments.add(t, pose)
                signals = hud.read(frame)
                events.feed(sample, signals, frame)
                if log:
                    _emit(log, {
                        **sample.record(), "status": "global" if pose.status == GT_GLOBAL else "local",
                        "score": pose.score, "heading": pose.heading, "scale": pose.scale,
                        "rotation": pose.rotation, "view_yaw": pose.view_yaw,
                        "view_yaw_confidence": pose.view_yaw_confidence, **asdict(signals)
                    })
            info = {k: getattr(tracker.info, k) for k, _ in tracker.info._fields_}
        if not segments.samples:
            raise RuntimeError("No reliable positions. Check map, minimap crop, layer, scale and rotation.")
        points, thumbs, pins = events.finish(captions, chapters, strict=args.strict)
        waypoints = simplify(segments.samples, args.epsilon, pins)
        stats = {
            **counts, "tracked": len(segments.samples), "segments": segments.samples[-1].segment + 1,
            "waypoints": len(waypoints), "points": len(points), "captions": len(captions),
            "chapters": len(chapters), "sample_fps": args.fps,
        }
        if not points:
            LOG.warning("No event candidates. Check the HUD crops, or add points in the reviewer.")
        if stats["tracked"] < .5 * max(1, stats["frames"] - stats["black"] - stats["white"]):
            LOG.warning("Less than half the visible samples were tracked. Inspect telemetry before use.")
        route = {
            "format_version": 1, "title": args.title or src.title, "map": args.map.name,
            "map_sha256": sha256(args.map), "source": src.reference, "map_info": info,
            "waypoints": waypoints, "points": points, "stats": stats,
            "cuts": segments.cuts, "chapters": [asdict(c) for c in chapters],
        }
        if getattr(args, "series_binding", None):
            route["series"] = args.series_binding
        if matcher:
            summary = attach(route, matcher)
            stats["pin_snap"] = summary
            LOG.info("点位吸附 %d/%d；保留原始视频时间和缩略图，仍需校对。",
                     summary["matched_points"], len(points))
        write_archive(args.output, route, thumbs, replace=args.force)
        if args.review:
            reviewer(args.output, args.review, args.force)
        return {
            **stats, "bytes": args.output.stat().st_size, "output": str(args.output),
            "ffmpeg_mode": decoder.selected, "software_retry": decoder.retried,
            "regions": regions, "elapsed_seconds": round(time.perf_counter() - started, 3)
        }
