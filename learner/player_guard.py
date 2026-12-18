"""Launcher-only guards. No network access and no general path/command API."""
from __future__ import annotations

from hashlib import sha256
import json
import os
import secrets
import stat
import struct
from zipfile import BadZipFile, ZipFile, ZIP_STORED

from .groute_learner.groute_io import MAX_JSON, MAX_THUMB, THUMB, _directory, _unique, _nonfinite


class StopSignal:
    """Fresh, non-inheritable event for exactly one child. Never look up a PID."""

    def __init__(self):
        import ctypes as ct
        from ctypes import wintypes as w
        self.kernel = k = ct.WinDLL("kernel32", use_last_error=True)
        k.CreateEventW.argtypes = (ct.c_void_p, w.BOOL, w.BOOL, w.LPCWSTR)
        k.CreateEventW.restype = w.HANDLE
        k.SetEvent.argtypes = k.CloseHandle.argtypes = (w.HANDLE,)
        k.SetEvent.restype = k.CloseHandle.restype = w.BOOL
        self.handle = None
        for _ in range(4):
            token = secrets.token_hex(16)
            ct.set_last_error(0)
            h = k.CreateEventW(None, True, False, "Local\\TeyvatGuideStop_" + token)
            if not h:
                raise ct.WinError(ct.get_last_error())
            if ct.get_last_error() == 183:  # ERROR_ALREADY_EXISTS
                k.CloseHandle(h)
                continue
            self.handle, self.token = h, token
            return
        raise OSError("无法创建独立停止信号。")

    def send(self):
        if not self.handle or not self.kernel.SetEvent(self.handle):
            raise ValueError("未能发送停止请求，请从此引导的托盘菜单退出。")

    def close(self):
        h, self.handle = self.handle, None
        if h:
            self.kernel.CloseHandle(h)


def _require(ok):
    if not ok:
        raise ValueError("截图与本次点位清单不符，请刷新后重试。")


def _static_webp(raw):
    # Standard-library header preflight for a small, single-frame WebP. Never
    # feed an oversized canvas or an animated track to the browser decoder.
    _require(20 <= len(raw) <= MAX_THUMB and raw[:4] == b"RIFF" and raw[8:12] == b"WEBP"
             and int.from_bytes(raw[4:8], "little") == len(raw) - 8)
    pos, canvas, frame = 12, None, None
    while pos + 8 <= len(raw):
        kind, length = struct.unpack_from("<4sI", raw, pos)
        pos += 8
        end = pos + length
        _require(end + (length & 1) <= len(raw) and kind not in (b"ANIM", b"ANMF"))
        data = memoryview(raw)[pos:end]
        if kind == b"VP8X":
            _require(not canvas and not frame and length == 10 and not data[0] & 2)
            canvas = (1 + int.from_bytes(data[4:7], "little"), 1 + int.from_bytes(data[7:10], "little"))
        elif kind == b"VP8 ":
            _require(not frame and length >= 10 and not data[0] & 1 and data[3:6] == b"\x9d\x01\x2a")
            frame = tuple(v & 0x3fff for v in struct.unpack_from("<HH", data, 6))
        elif kind == b"VP8L":
            _require(not frame and length >= 5 and data[0] == 0x2f)
            packed = int.from_bytes(data[1:5], "little")
            frame = (1 + (packed & 0x3fff), 1 + ((packed >> 14) & 0x3fff))
        pos = end + (length & 1)
    _require(pos == len(raw) and frame == (480, 270) and (not canvas or canvas == frame))
    return raw


def route_stamp(path):
    """Bind a checklist to the same regular file, not a user-supplied URL."""
    info = path.lstat()
    _require(stat.S_ISREG(info.st_mode) and path.resolve(strict=True).parent == path.parent)
    return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns


def read_thumbnail(source, n, item, stamp, *, teleport=False):
    """Read only the requested image, matching route.json and native list identity."""
    source.args()  # recheck the pinned manifest and reject stale links
    path = source.series.parent / source.rows[n]["route"]
    name = (item["teleport"] if teleport else item)["thumbnail"]
    _require(THUMB.fullmatch(name) and route_stamp(path) == stamp)
    try:
        with path.open("rb") as f:
            info = os.fstat(f.fileno())
            _require((info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns) == stamp)
            count, central = _directory(f)
            with ZipFile(f) as z:
                entries = z.infolist()
                _require(len(entries) == count and entries[0].filename == "route.json")
                seen, offset = set(), 0
                for entry in entries:
                    key = entry.filename
                    _require(key == entry.orig_filename and key.lower() not in seen
                             and (key == "route.json" or THUMB.fullmatch(key))
                             and entry.compress_type == ZIP_STORED and not entry.flag_bits & ~0x800
                             and entry.file_size == entry.compress_size
                             and 0 < entry.file_size <= (MAX_JSON if key == "route.json" else MAX_THUMB)
                             and entry.header_offset == offset and not entry.extra and not entry.comment
                             and not stat.S_ISLNK(entry.external_attr >> 16))
                    seen.add(key.lower())
                    offset += 30 + len(key) + entry.file_size
                _require(offset == central)
                raw = z.read("route.json")  # CRC checked, no extraction
                doc = json.loads(raw.decode("utf-8"), object_pairs_hook=_unique, parse_constant=_nonfinite)
                digest = sha256(raw).hexdigest()
                bv = source.doc["bvid"]
                if "series" not in doc:
                    digest = sha256(f"{bv}:{n}:{digest}".encode("ascii")).hexdigest()
                else:
                    _require(doc["series"]["bvid"] == bv and doc["series"]["part"] == n)
                _require(digest == source.status[n]["route_key"])
                p = doc["points"][item["ordinal"] - 1]
                _require((p.get("id"), p.get("thumbnail"), p.get("t")) ==
                         (item["id"], item["thumbnail"], item["time"]))
                if teleport:
                    _require(p.get("segment") == item["segment"])
                    matches = [t for t in doc["teleports"] if t["segment"] == p["segment"]]
                    _require(len(matches) == 1 and matches[0]["layer"] == p["layer"])
                    _require(all(matches[0][k] == item["teleport"][k]
                                 for k in ("kind", "label", "thumbnail")))
                return _static_webp(z.read(name))
    except (BadZipFile, KeyError, TypeError, IndexError, ValueError, struct.error, RuntimeError) as e:
        raise ValueError("此点截图暂不可用。") from e
