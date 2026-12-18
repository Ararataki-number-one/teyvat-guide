"""Ordered route segments, pinned Douglas-Peucker simplification and event fusion."""

from __future__ import annotations

from collections import deque
from dataclasses import dataclass
from io import BytesIO
from itertools import groupby
import math

import numpy as np
from PIL import Image, ImageOps

from .captions import hint_at
from .yingyueyue_parser import Signals
from .gtrack_binding import Pose


@dataclass(frozen=True)
class Sample:
    t: float
    pose: Pose
    segment: int

    def record(self):
        return {
            "t": round(self.t, 4), "x": round(self.pose.x, 3), "y": round(self.pose.y, 3),
            "layer": self.pose.layer, "segment": self.segment
        }


def _rdp(samples: list[Sample], tolerance: float, anchors: set[float]):
    if len(samples) < 3 or tolerance == 0:
        return samples
    # Work iteratively. A long zigzag must not exceed Python's recursion limit.
    keep = {0, len(samples) - 1}
    keep.update(i for i, s in enumerate(samples) if s.t in anchors)
    stops = sorted(keep)
    stack = list(zip(stops, stops[1:]))
    xy = np.array([(s.pose.x, s.pose.y) for s in samples], dtype=np.float64)
    while stack:
        left, right = stack.pop()
        if right - left <= 1:
            continue
        chord = xy[right] - xy[left]
        relative = xy[left + 1:right] - xy[left]
        length2 = (chord ** 2).sum()
        if length2 > 0:
            u = ((relative * chord).sum(axis=1) / length2).clip(0, 1)
            relative -= u[:, None] * chord
        distances = (relative ** 2).sum(axis=1)
        i = int(distances.argmax())
        if distances[i] > tolerance ** 2:
            split = left + 1 + i
            keep.add(split)
            stack.extend([(left, split), (split, right)])
    return [samples[idx] for idx in sorted(keep)]


def simplify(samples: list[Sample], tolerance: float, pins: set[float]) -> list[dict]:
    if tolerance < 0 or not math.isfinite(tolerance):
        raise ValueError("Invalid simplification tolerance")
    groups = groupby(samples, key=lambda s: (s.segment, s.pose.layer))
    return [s.record() for _, group in groups for s in _rdp(list(group), tolerance, pins)]


class Segments:
    def __init__(self, max_gap: float, max_jump: float):
        self.samples: list[Sample] = []
        self.cuts: list[dict] = []
        self.max_gap, self.max_jump = max_gap, max_jump
        self.pending: tuple[float, str] | None = None

    def cut(self, t: float, reason: str):
        if self.samples and not self.pending:
            self.pending = (t, reason)

    def add(self, t: float, pose: Pose) -> Sample:
        segment = 0
        if self.samples:
            last = self.samples[-1]
            segment = last.segment
            if t <= last.t:
                raise ValueError("Non-increasing sample time")
            if pose.layer != last.pose.layer:
                self.cut(t, "layer")
            if t - last.t > self.max_gap:
                self.cut(t, "gap")
            if math.hypot(pose.x - last.pose.x, pose.y - last.pose.y) > self.max_jump:
                self.cut(t, "jump")
            if self.pending:
                segment += 1
                when, reason = self.pending
                self.cuts.append({"t": round(when, 4), "reason": reason, "resume": round(t, 4)})
                self.pending = None
        sample = Sample(t, pose, segment)
        self.samples.append(sample)
        return sample


def _thumb(rgb):
    # Preserve the whole HUD on non-16:9 recordings. Do not stretch tall/ultrawide frames.
    return ImageOps.pad(Image.fromarray(rgb), (480, 270), method=Image.Resampling.BILINEAR,
                        color=(15, 22, 28))


def _webp(image):
    buf = BytesIO()
    image.save(buf, "WEBP", quality=72, method=4)
    return buf.getvalue()


@dataclass
class Anchor:
    sample: Sample
    label: int | None
    evidence: set[str]
    preview: bytes | None
    preview_t: float | None
    floor: float


class Fusion:
    """State is reset at every cut. Never use a caption alone to create a point."""

    def __init__(self, *, thumbnails=True, event_thumbnails=False):
        self.thumbnails = thumbnails
        self.preview_offset = 0 if event_thumbnails else 2
        self.anchors: list[Anchor] = []
        self.segment = -1
        self.frames: deque = deque()
        self.clear()

    def clear(self):
        self.frames.clear()
        self.counter: int | None = None
        self.pending: int | None = None
        self.first: Sample | None = None
        self.repeat = 0
        self.last_prompt = False
        self.last_loot = False
        self.fall: Sample | None = None
        self.reward: Sample | None = None
        self.reward_ocr = False
        self.floor = None

    def _add(self, sample, label, evidence):
        nearest = min(self.frames, default=None, key=lambda f: abs(f[0] - (sample.t - self.preview_offset)))
        # A delayed label and the earlier interaction describe one event. Never
        # collapse two successive counter increments into the same point.
        previous = self.anchors[-1] if self.anchors else None
        if (previous and previous.sample.segment == sample.segment
                and abs(sample.t - previous.sample.t) <= 1.6
                and not (previous.evidence & evidence)):
            previous.evidence.update(evidence)
            if label is not None:
                previous.label = label
            if "prompt:gone" in evidence:
                previous.sample = sample
                previous.preview = _webp(nearest[1]) if nearest else None
                previous.preview_t = nearest[0] if nearest else None
            return
        if len(self.anchors) >= 4096:
            raise ValueError("More than 4096 event candidates. Split the video or check HUD calibration.")
        self.anchors.append(Anchor(
            sample, label, evidence, _webp(nearest[1]) if nearest else None,
            nearest[0] if nearest else None, self.floor
        ))

    def feed(self, sample: Sample, signals: Signals, rgb):
        if sample.segment != self.segment:
            self.clear()
            self.segment = sample.segment
        if self.floor is None:
            self.floor = sample.t
        if self.thumbnails:
            # 2 seconds pre-roll + debounce delay + loot timing slack, bounded even
            # at high fps by retaining a maximum of 8 preview candidates per second.
            if not self.frames or sample.t - self.frames[-1][0] >= .125 - 1e-8:
                self.frames.append((sample.t, _thumb(rgb)))
            while self.frames and self.frames[0][0] < sample.t - 4.5:
                self.frames.popleft()
        if signals.number is None or signals.number != self.pending:
            self.first = sample
            self.pending = signals.number
            self.repeat = 1
        else:
            self.repeat += 1
        if self.pending is not None and self.repeat == 2:
            if self.counter is not None and self.pending == self.counter + 1:
                self._add(self.first, self.pending, {"counter:+1"})
            self.counter = self.pending
        if self.last_prompt and not signals.prompt:
            self.fall = sample
        if signals.loot and not self.last_loot:
            self.reward = sample
            self.reward_ocr = signals.reward_text
        self.last_prompt, self.last_loot = signals.prompt, signals.loot
        if self.fall and self.reward and -.4 <= self.reward.t - self.fall.t <= 2:
            evidence = {"prompt:gone", "loot:row"}
            if self.reward_ocr:
                evidence.add("loot:ocr")
            self._add(self.fall, None, evidence)
            self.fall = self.reward = None

    def finish(self, captions, chapters, strict=False):
        points, thumbs, pins = [], {}, set()
        # Sort by video time, not by time of confirmation. The two can differ.
        for anchor in sorted(self.anchors, key=lambda a: a.sample.t):
            sample = anchor.sample
            hint, kind, context = hint_at(sample.t, captions, chapters, floor=anchor.floor)
            evidence = set(anchor.evidence)
            paired = "prompt:gone" in evidence and "loot:row" in evidence
            increment = "counter:+1" in evidence
            if strict and not (increment and paired):
                continue
            if context:
                evidence.add(context)
            if kind == "other" and paired and increment:
                kind = "chest"
            # A prioritization score, not a calibrated probability.
            rank = .35 * increment + .4 * paired + .1 * bool(context) + .1 * ("loot:ocr" in evidence)
            pid = f"p{len(points) + 1:04d}"
            path = f"thumbs/{pid}.webp" if anchor.preview else ""
            if path:
                thumbs[path] = anchor.preview
            points.append({
                "id": pid, **sample.record(), "kind": kind, "hint": hint, "thumbnail": path,
                "thumbnail_t": round(anchor.preview_t, 4) if anchor.preview_t is not None else None,
                "confidence": round(rank, 2), "evidence": sorted(evidence),
                "label": anchor.label, "reviewed": False
            })
            pins.add(sample.t)
        return points, thumbs, pins
