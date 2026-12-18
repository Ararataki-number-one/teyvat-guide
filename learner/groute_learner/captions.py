"""Bounded parsing of SRT/VTT, Bilibili JSON CC, Whisper JSON, and chapter marks."""

from __future__ import annotations

from dataclasses import dataclass
import html
import json
import math
from pathlib import Path
import re

from .bilibili import read_text


@dataclass(frozen=True, order=True)
class Cue:
    start: float
    end: float
    text: str
    source: str = "caption"


def clean(text: str) -> str:
    value = html.unescape(re.sub(r"<[^>\n]{0,300}>", "", str(text)))
    return " ".join("".join(c for c in value if c.isprintable() or c.isspace()).split())[:300]


def _cue(start, end, text, source="caption"):
    a, b = float(start), float(end)
    if not (0 <= a <= b and math.isfinite(b)):
        raise ValueError("Invalid cue/segment time")
    return Cue(a, b, clean(text), source)


def _seconds(value):
    parts = value.replace(",", ".").split(":")
    if len(parts) not in (2, 3) or float(parts[-1]) >= 60 or float(parts[-2]) >= 60:
        raise ValueError(f"Invalid subtitle timestamp: {value}")
    return sum(float(piece) * 60 ** i for i, piece in enumerate(reversed(parts)))


def parse_captions(path: Path) -> list[Cue]:
    text = read_text(path)
    result = []
    if path.suffix.lower() == ".json":
        doc = json.loads(text)
        rows = doc.get("body", doc.get("segments")) if isinstance(doc, dict) else doc
        if not isinstance(rows, list):
            raise ValueError("Expected Bilibili body[] or Whisper segments[]")
        for item in rows:
            if not isinstance(item, dict):
                raise ValueError("Invalid subtitle item")
            if {"from", "to", "content"} <= item.keys():
                result.append(_cue(item["from"], item["to"], item["content"]))
            elif {"start", "end", "text"} <= item.keys():
                result.append(_cue(item["start"], item["end"], item["text"], "speech"))
            else:
                raise ValueError("Unknown subtitle schema")
    else:
        stamp = r"(?:\d+:)?\d{1,2}:\d{2}(?:[.,]\d+)?"
        pattern = re.compile(rf"^\s*({stamp})\s*-->\s*({stamp})(?:\s+.*)?$")
        for block in re.split(r"\n[ \t]*\n", text.strip()):
            lines = block.strip().splitlines()
            for idx, line in enumerate(lines[:2]):
                match = pattern.match(line)
                if match:
                    result.append(_cue(
                        _seconds(match[1]), _seconds(match[2]), " ".join(lines[idx + 1:])
                    ))
                    break
    if not result and text.strip():
        raise ValueError(f"No recognized subtitle cues: {path.name}")
    return sorted(c for c in result if c.text)


def parse_chapters(rows: list | dict, duration: float | None) -> list[Cue]:
    if isinstance(rows, dict):
        rows = rows.get("chapters")
    if not isinstance(rows, list):
        raise ValueError("Expected a chapters array")
    start_times = [float(c["start_time"]) for c in rows]
    segments = []
    for idx, row in enumerate(rows):
        start = start_times[idx]
        end = row.get("end_time")
        if end is None:
            end = start_times[idx + 1] if idx + 1 < len(rows) else duration or start
        segments.append(_cue(start, end, row.get("title", ""), "chapter"))
    return sorted(segments)


def local_speech(decoder, model: Path, work: Path, language: str) -> list[Cue]:
    """Optional speech inference strictly from a local CTranslate2 model."""
    if not model.is_dir() or not (model / "model.bin").is_file() or not (model / "tokenizer.json").is_file():
        raise ValueError("--speech-model requires a local model directory with model.bin and tokenizer.json")
    try:
        from faster_whisper import WhisperModel
    except ImportError as exc:
        raise RuntimeError("Install the optional speech extra to use --speech-model") from exc
    audio = work / "speech.wav"
    decoder.audio(audio)
    whisper = WhisperModel(str(model.resolve()), device="cpu", compute_type="int8", local_files_only=True)
    chunks, _ = whisper.transcribe(str(audio), language=language, beam_size=3)
    return [_cue(s.start, s.end, s.text, "speech") for s in chunks if s.text.strip()]


_KEYWORDS = re.compile(
    r"影生翼滴|翼滴|纽扣|紐扣|蓝图|藍圖|摩拉堆|玉帛|"
    r"\b(?:wingdrop|button|blueprint|mora pile|spincrystal)\b|"
    r"宝箱|寶箱|神瞳|仙灵|仙靈|挑战|挑戰|火把|方碑|调查|調查|机关|解谜|"
    r"\b(?:chest|oculus|seelie|torch|totem|challenge|investigate)\b", re.I
)


def hint_at(t: float, captions: list[Cue], chapters: list[Cue], *, floor: float = 0.0):
    """Prefer a nearby relevant cue. A chapter title is context, not event evidence."""
    active_chapter = next((c for c in reversed(chapters) if c.start <= t < c.end), None)
    if active_chapter:
        floor = max(floor, active_chapter.start)
    candidates = []
    for cue in captions:
        if cue.start > t + 2:
            break
        if cue.end < max(t - 9, floor) or not _KEYWORDS.search(cue.text):
            continue
        if active_chapter and cue.start >= active_chapter.end:
            continue
        distance = max(0.0, t - cue.end, cue.start - t) + (1 if cue.start > t else 0)
        candidates.append((distance, -cue.start, cue))
    selected = min(candidates)[-1] if candidates else active_chapter
    if not selected or not selected.text:
        return "", "other", ""
    text = selected.text[:100]
    # Specific collectibles take priority over vague clues like “调查”. A
    # generic “摩拉 +20” is currency text, not evidence of a mora pile.
    for token, kind in (("影生翼滴|翼滴|wingdrop", "wingdrop"), ("纽扣|紐扣|button", "button"),
                        ("蓝图|藍圖|blueprint", "blueprint"), ("摩拉堆|mora pile", "mora"),
                        ("玉帛|spincrystal", "spincrystal")):
        if re.search(token, text, re.I):
            return text, kind, selected.source
    if re.search("神瞳|oculus", text, re.I):
        kind = "oculus"
    elif re.search("调查|調查|investigate", text, re.I):
        kind = "investigate"
    elif re.search("宝箱|寶箱|chest|挑战|挑戰|仙灵|仙靈|火把|方碑", text, re.I):
        kind = "chest"
    else:
        kind = "other"
    return text, kind, selected.source
