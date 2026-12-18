"""Local media and explicit, opt-in, public Bilibili imports."""

from __future__ import annotations

import json
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

_BVID = r"BV[0-9A-Za-z]{10}"
_ALLOWED_HOSTS = ("bilibili.com", "www.bilibili.com", "m.bilibili.com")
_VIDEO_EXT = {".mkv", ".mp4", ".webm", ".flv", ".mov", ".m4v", ".ts", ".avi"}
_SUB_EXT = {".vtt", ".srt", ".json"}


@dataclass(frozen=True)
class Source:
    path: Path
    reference: str
    title: str
    subtitles: Path | None = None
    chapters: list | None = None


def bili_url(value: str) -> str:
    """Canonicalize only a BV id or a direct Bilibili video link, never arbitrary URLs."""
    if not value or any(c.isspace() or ord(c) < 32 for c in value):
        raise ValueError("Invalid BV id or Bilibili link")
    if re.fullmatch(_BVID, value):
        bvid, page = value, None
    else:
        u = urlsplit(value)
        match = re.fullmatch(f"/video/({_BVID})/?", u.path)
        if u.scheme not in ("https", "http") or u.netloc.lower() not in _ALLOWED_HOSTS or not match:
            raise ValueError("Use a local video, a BV id or a direct bilibili.com/video/BV… URL")
        bvid = match[1]
        pages = parse_qs(u.query, keep_blank_values=True, max_num_fields=100).get("p", [])
        if len(pages) > 1 or (pages and not re.fullmatch("[1-9][0-9]{0,3}", pages[0])):
            raise ValueError("Invalid Bilibili part number")
        page = pages[0] if pages else None
    # Explicit p=1 avoids a multipart playlist for a bare BV.
    return f"https://www.bilibili.com/video/{bvid}/?p={page or '1'}"


def _public_download(value: str, work: Path) -> Source:
    url = bili_url(value)
    exe = shutil.which("yt-dlp.exe" if sys.platform == "win32" else "yt-dlp")
    cmd = ([exe] if exe else [sys.executable, "-m", "yt_dlp"]) + [
        "--ignore-config", "--no-plugin-dirs", "--no-cache-dir", "--no-playlist",
        "--restrict-filenames", "--no-progress", "--socket-timeout", "20",
        "--retries", "1", "--fragment-retries", "1", "--max-filesize", "8G",
        "--no-write-playlist-metafiles", "--write-info-json", "--write-subs",
        "--write-auto-subs", "--sub-langs", "zh.*,ai-zh.*,en.*,ai-en.*",
        "--sub-format", "srt/vtt/best", "--merge-output-format", "mkv",
        "-P", str(work.resolve()), "-o", "video.%(ext)s", "--", url,
    ]
    result = subprocess.run(cmd, stdin=subprocess.DEVNULL, timeout=7200)
    if result.returncode:
        raise RuntimeError(
            "Public download failed. Install yt-dlp or provide an authorized local recording. "
            "Private, region-limited, login-only or otherwise restricted videos are not supported."
        )
    files = [p for p in work.glob("video.*") if p.is_file() and not p.is_symlink()]
    videos = [p for p in files if p.suffix.lower() in _VIDEO_EXT and p.stem == "video"]
    if len(videos) != 1:
        raise RuntimeError("Expected one complete public video")
    info = work / "video.info.json"
    meta = read_json(info) if info.is_file() else {}
    captions = sorted(
        (p for p in files if p.suffix.lower() in _SUB_EXT and p.name != "video.info.json"),
        key=lambda p: ("zh" not in p.name.lower(), "ai-" in p.name.lower(), p.name)
    )
    return Source(
        videos[0], url, str(meta.get("title") or "").strip()[:180],
        captions[0] if captions else None, meta.get("chapters") or []
    )


def read_text(path: Path) -> str:
    if not path.is_file() or path.stat().st_size > 32 * 1024 * 1024:
        raise ValueError("Expected a local text file of at most 32 MiB")
    return path.read_text(encoding="utf-8-sig")


def read_json(path: Path):
    return json.loads(read_text(path))


def resolve(value: str, work: Path, allow_public_download: bool) -> Source:
    if "://" not in value:
        path = Path(value).expanduser()
        if path.is_file():
            path = path.resolve(strict=True)
            sub = next(
                (path.with_suffix(s) for s in (".zh.srt", ".srt", ".zh.vtt", ".vtt")
                 if path.with_suffix(s).is_file()), None
            )
            # Do not put local folder names into a portable route.
            return Source(path, "local", path.stem[:180], sub)
        if not re.fullmatch(_BVID, value):
            raise ValueError("Local video not found; for Bilibili supply a BV id or direct URL")
    url = bili_url(value)
    if not allow_public_download:
        raise ValueError(
            "Bilibili access is off by default. Supply --allow-public-download only for "
            "public material you have permission to download and process."
        )
    return _public_download(url, work)
