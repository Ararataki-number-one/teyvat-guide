"""Read-only, bounded summary of the known local diagnostic log, never raw records."""
from __future__ import annotations

import os
from pathlib import Path
import re
import stat
import time

LIMIT = 64 * 1024
MAX_AGE = 24 * 3600
I = rb"-?[0-9]{1,10}"
U = rb"[0-9]{1,10}"
SCORE = rb"-?[0-9]{1,4}\.[0-9]{3}"
TRACK = rb"(?:pending|locked|waiting|lost)"
SEP = rb" \| "
LINE = re.compile(rb"(?P<ts>[0-9]{1,12})" + SEP + rb"fg=" + U + rb"x" + U + SEP
                  + rb"elev=(?:-1|0|1)/(?:-1|0|1)" + SEP
                  + rb"backend=(?:auto|wgc|dxgi|gdi) health=(?P<health>ok|denied|failed|elevated_fallback)"
                  + rb" phase=(?P<phase>none|affinity|geometry|elevation|wgc_start|wgc_frame|dxgi_start|dxgi_frame|gdi_frame|masked)"
                  + rb" hr=0x[0-9A-F]{8}" + SEP
                  + rb"roi=" + I + rb"," + I + rb"," + U + rb"," + U + SEP
                  + rb"mini=(?P<mini>" + TRACK + rb")/" + SCORE + rb"/" + I + rb"," + I + SEP
                  + rb"big=(?P<big>" + TRACK + rb")/" + SCORE + rb"/" + I + rb"," + I + SEP
                  + rb"shown=" + rb",".join([U]*4) + SEP
                  + rb"alt=[01] pin=[01] clicks=[0-9]{1,20}/[0-9]{1,20}")

def _ordinary(st):
    return not (stat.S_ISLNK(st.st_mode) or
                getattr(st, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT)

def _read_local(base: Path):
    if not base.is_absolute() or base.drive.startswith("\\\\") or ".." in base.parts:
        return b""
    path = base / "TeyvatGuide" / "live_diag.log"
    # Inspect all components (including the base); refuse junctions, links,
    # directories, named pipes and multi-link files. No path comes from HTTP.
    for parent in reversed(path.parents):
        st = parent.lstat()
        if not _ordinary(st) or not stat.S_ISDIR(st.st_mode):
            return b""
    st = path.lstat()
    if not (_ordinary(st) and stat.S_ISREG(st.st_mode) and st.st_nlink == 1 and 0 < st.st_size <= LIMIT):
        return b""
    fd = os.open(path, os.O_RDONLY | getattr(os, "O_BINARY", 0)
                 | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0))
    with os.fdopen(fd, "rb") as stream:
        current = os.fstat(fd)
        if not (os.path.samestat(st, current) and _ordinary(current) and stat.S_ISREG(current.st_mode)
                and current.st_nlink == 1 and current.st_size == st.st_size):
            return b""
        raw = stream.read(LIMIT + 1)
        end = os.fstat(fd)
        return raw if len(raw) == end.st_size == st.st_size and end.st_mtime_ns == current.st_mtime_ns else b""

def _summary(raw: bytes, now: int) -> str:
    if not raw or len(raw) > LIMIT or not raw.endswith(b"\n"):
        return ""
    result = ""
    for line in raw[:-1].split(b"\n"):
        m = LINE.fullmatch(line) if len(line) <= 768 else None
        if m is None:
            return ""  # unrelated, incomplete, unknown version, or injected text
        ts = int(m["ts"])
        if ts > now:
            return ""
        if now - ts > MAX_AGE:
            continue
        health, phase = m["health"], m["phase"]
        if health != b"ok" and phase in (b"affinity", b"masked"):
            result = "画面受保护，助手已停止采集；请勿尝试绕过保护。"
        elif health == b"elevated_fallback" or (health != b"ok" and phase == b"elevation"):
            result = "助手与游戏权限不一致。"
        elif health == b"denied":
            result = "系统拒绝采集。"
        elif health == b"failed":
            result = "画面采集失败。"
        elif m["mini"] == b"lost":
            result = "小地图定位丢失。"
        elif m["big"] == b"lost":
            result = "大地图定位丢失。"
    return ("最近 24 小时的本机诊断（历史记录，非当前状态）：" + result) if result else ""

def last_warning() -> str:
    # Explicit --diag-log paths are intentionally not discoverable from the browser.
    if os.name != "nt":
        return ""
    try:
        base = os.environ.get("LOCALAPPDATA")
        return _summary(_read_local(Path(base)), int(time.time())) if base else ""
    except (OSError, ValueError, OverflowError):
        return ""
