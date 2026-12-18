"""Local-only streaming video decoder. Explicit protocol and demuxer allowlists."""

from __future__ import annotations

import json
import logging
import math
from dataclasses import dataclass
from pathlib import Path
import subprocess
from tempfile import TemporaryFile

import numpy as np

LOG = logging.getLogger(__name__)
# Do not let a local "video" file start a network stream via a playlist.
_INPUT = [
    "-protocol_whitelist", "file,pipe",
    "-format_whitelist", "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,avi,mpegts,mpeg,flv,ogg,h264,hevc",
]
HWACCELS = ("auto", "none", "cuda", "qsv", "d3d11va", "dxva2", "vaapi", "videotoolbox")


@dataclass(frozen=True)
class Video:
    path: Path
    width: int
    height: int
    duration: float | None
    chapters: list[dict]


def probe(path: Path, ffprobe: str = "ffprobe") -> Video:
    path = path.resolve(strict=True)
    if not path.is_file():
        raise ValueError(f"Not a video file: {path}")
    cmd = [
        ffprobe, "-v", "error", *_INPUT, "-select_streams", "v:0", "-show_entries",
        "stream=width,height:format=duration:chapter=start_time,end_time:chapter_tags=title",
        "-of", "json", str(path)
    ]
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=45)
    if result.returncode:
        raise RuntimeError("ffprobe: " + result.stderr.decode(errors="replace")[-1200:])
    data = json.loads(result.stdout)
    if not data.get("streams"):
        raise ValueError("No video stream in source")
    width, height = (int(data["streams"][0][key]) for key in ("width", "height"))
    if min(width, height) < 64 or width * height > 40_000_000:
        raise ValueError(f"Unsupported resolution {width}×{height}")
    duration = data.get("format", {}).get("duration")
    if duration is not None and duration != "N/A":
        duration = float(duration)
        if not math.isfinite(duration) or duration <= 0:
            duration = None
    else:
        duration = None
    chapters = [
        {"start_time": c["start_time"], "end_time": c["end_time"], "title": c.get("tags", {}).get("title", "")}
        for c in data.get("chapters", []) if {"start_time", "end_time"} <= c.keys()
    ]
    return Video(path, width, height, duration, chapters)


class Decoder:
    def __init__(
        self, video: Video, fps: int, hwaccel: str = "auto", ffmpeg: str = "ffmpeg",
        limit: int | None = None
    ):
        if hwaccel not in HWACCELS or type(fps) is not int or not 1 <= fps <= 30:
            raise ValueError("Invalid decode mode or sample rate")
        self.video, self.fps = video, fps
        self.requested, self.ffmpeg, self.limit = hwaccel, ffmpeg, limit
        self.selected = hwaccel
        self.retried = False

    def _frames(self, accel):
        v = self.video
        cmd = [
            self.ffmpeg, "-nostdin", "-v", "error", "-xerror", "-noautorotate",
            "-hwaccel", accel, *_INPUT, "-i", str(v.path), "-map", "0:v:0", "-an", "-sn", "-dn",
            "-vf", f"setpts=PTS-STARTPTS,fps={self.fps}:start_time=0:round=up,scale={v.width}:{v.height}",
            *(["-frames:v", str(self.limit)] if self.limit else []),
            "-pix_fmt", "rgb24", "-f", "rawvideo", "pipe:1",
        ]
        size = v.width * v.height * 3
        with TemporaryFile() as errors, subprocess.Popen(
            cmd, stdout=subprocess.PIPE, stderr=errors, bufsize=1 << 20
        ) as proc:
            try:
                assert proc.stdout is not None
                while True:
                    raw = proc.stdout.read(size)
                    if len(raw) != size:
                        break
                    yield np.frombuffer(raw, dtype=np.uint8).reshape(v.height, v.width, 3)
                if proc.wait() or raw:
                    errors.seek(max(0, errors.tell() - 1200))
                    raise RuntimeError(f"FFmpeg {accel}: {errors.read().decode(errors='replace').strip() or 'partial frame'}")
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()

    def __iter__(self):
        emitted = 0
        for mode in ([self.requested, "none"] if self.requested != "none" else ["none"]):
            self.selected = mode
            try:
                for idx, frame in enumerate(self._frames(mode)):
                    # A driver can fail mid-stream. Re-decode from zero in software
                    # and suppress the exact number of previously emitted samples.
                    if idx < emitted:
                        continue
                    emitted += 1
                    yield idx / self.fps, frame
                if not emitted:
                    raise RuntimeError("FFmpeg returned no frames")
                if idx + 1 < emitted:
                    raise RuntimeError("Software retry ended before the consumed prefix")
                return
            except RuntimeError as exc:
                if mode == "none":
                    raise
                self.retried = True
                LOG.warning("%s; retrying CPU decode from start", exc)

    def audio(self, output_path: Path):
        cmd = [
            self.ffmpeg, "-nostdin", "-v", "error", *_INPUT, "-i", str(self.video.path),
            "-map", "0:a:0", "-vn", "-ac", "1", "-ar", "16000", "-f", "wav", "-n", str(output_path)
        ]
        result = subprocess.run(cmd, stderr=subprocess.PIPE)
        if result.returncode:
            raise RuntimeError(f"Audio for local transcription: {result.stderr.decode(errors='replace')[-500:]}")
