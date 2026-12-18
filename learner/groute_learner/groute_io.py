"""Deterministic groute v1 archives. Never extract untrusted ZIP entries."""

from __future__ import annotations

from base64 import b64encode
from contextlib import contextmanager
import hashlib
from io import BytesIO
import json
import math
import os
from pathlib import Path
import re
import stat
import struct
import tempfile
from zipfile import ZIP_STORED, BadZipFile, ZipFile, ZipInfo


MAX_COUNT = 4097
MAX_PACKAGE = 128 << 20
MAX_JSON = 8 << 20
MAX_THUMB = 512 << 10
ID = re.compile(r"[a-zA-Z0-9_-]{1,64}")
THUMB = re.compile(r"thumbs/[a-zA-Z0-9_-]{1,64}\.webp")
KINDS = {"chest", "oculus", "wingdrop", "button", "blueprint", "mora", "spincrystal",
         "investigate", "other"}


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def _number(value):
    return type(value) in (int, float) and -1e9 <= value <= 1e9 and math.isfinite(value)


def _unique(obj):
    result = {}
    for key, value in obj:
        if key in result:
            raise ValueError(f"Duplicate JSON field: {key!r}")
        result[key] = value
    return result


def _nonfinite(_):
    raise ValueError("Non-finite JSON number")


def json_bytes(route):
    raw = json.dumps(route, ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode("utf-8")
    if len(raw) > MAX_JSON:
        raise ValueError("route.json exceeds 8 MiB")
    return raw


def _teleport_refs(route: dict) -> set[str]:
    """Check the v1 segment-entry extension without treating anchors as points."""
    rows = route.get("teleports", [])
    if not isinstance(rows, list) or len(rows) > 4096:
        raise ValueError("Expected a teleports array of at most 4096 entries")
    if not rows:
        return set()
    starts = {}
    for key in ("waypoints", "points"):
        for sample in route[key]:
            starts.setdefault(sample["segment"], sample["layer"])
    width, height, layers = 65535, 65535, 64  # GMAP v1 maxima
    if "map_info" in route:
        info = route["map_info"]
        if not isinstance(info, dict) or any(type(info.get(k)) is not int
                                             for k in ("width", "height", "layers")):
            raise ValueError("Invalid map_info for teleports")
        width, height, layers = info["width"], info["height"], info["layers"]
        if not (32 <= width <= 65535 and 32 <= height <= 65535
                and width * height <= 268435456 and 1 <= layers <= 64):
            raise ValueError("Invalid map bounds for teleports")
    seen, paths = set(), set()
    for idx, row in enumerate(rows):
        where = f"teleports[{idx}]"
        if not isinstance(row, dict):
            raise ValueError(f"{where}: expected an object")
        segment = row.get("segment")
        if type(segment) is not int or segment not in starts or segment in seen:
            raise ValueError(f"{where}: unknown or duplicate segment")
        seen.add(segment)
        if (type(row.get("layer")) is not int or row["layer"] != starts[segment]
                or not 0 <= row["layer"] < layers or not all(_number(row.get(k)) for k in ("x", "y"))
                or not (0 <= row["x"] < width and 0 <= row["y"] < height)):
            raise ValueError(f"{where}: invalid map coordinate or segment entry layer")
        if row.get("kind") not in ("waypoint", "statue"):
            raise ValueError(f"{where}: invalid kind")
        label = row.get("label")
        if (not isinstance(label, str) or not label.strip(" ") or len(label.encode("utf-8")) > 256
                or any(ord(c) < 32 or ord(c) == 127 for c in label)):
            raise ValueError(f"{where}: invalid label")
        path = row.get("thumbnail")
        if not isinstance(path, str) or not THUMB.fullmatch(path):
            raise ValueError(f"{where}: unsafe or missing thumbnail")
        paths.add(path)
    return paths


def _teleport_shape(data: bytes):
    """Dependency-free WebP shape gate for launchers without Pillow."""
    if (len(data) < 20 or data[:4] != b"RIFF" or data[8:12] != b"WEBP"
            or struct.unpack_from("<I", data, 4)[0] != len(data)-8):
        raise ValueError("Invalid teleport WebP wrapper")
    at, frame, canvas = 12, None, None
    while at + 8 <= len(data):
        tag, length = struct.unpack_from("<4sI", data, at)
        at += 8
        b = data[at:at + length]
        if len(b) != length:
            raise ValueError("Truncated WebP chunk")
        if tag == b"VP8X":
            if canvas or frame or length != 10 or b[0] & 2:
                raise ValueError("Invalid or animated WebP canvas")
            canvas = (1 + int.from_bytes(b[4:7], "little"), 1 + int.from_bytes(b[7:10], "little"))
        elif tag == b"VP8 ":
            if frame or length < 10 or b[0] & 1 or b[3:6] != b"\x9d\x01\x2a":
                raise ValueError("Invalid WebP frame")
            frame = tuple(n & 0x3fff for n in struct.unpack_from("<HH", b, 6))
        elif tag == b"VP8L":
            if frame or length < 5 or b[0] != 0x2f:
                raise ValueError("Invalid WebP lossless frame")
            bits, = struct.unpack_from("<I", b, 1)
            frame = (1 + (bits & 0x3fff), 1 + ((bits >> 14) & 0x3fff))
        elif tag in (b"ANIM", b"ANMF"):
            raise ValueError("Animated teleport WebP")
        at += length + (length & 1)
    if at != len(data) or frame != (480, 270) or (canvas and frame != canvas):
        raise ValueError("Expected a static 480×270 teleport WebP")


def validate(route: dict, thumbs: dict[str, bytes], *, decode_images: bool = True):
    if (not isinstance(route, dict) or type(route.get("format_version")) is not int
            or route["format_version"] != 1):
        raise ValueError("Expected route format_version 1")
    name = route.get("map")
    if not (isinstance(name, str) and 6 <= len(name) <= 255
            and re.fullmatch(r'[^/\\:\x00-\x1f]+\.(?:gmap)', name)):
        raise ValueError("map must be a portable .gmap basename")
    if "map_sha256" in route and not (
        isinstance(route["map_sha256"], str) and re.fullmatch("[0-9a-f]{64}", route["map_sha256"])
    ):
        raise ValueError("Invalid map_sha256")
    if "series" in route:
        binding = route["series"]
        if not (isinstance(binding, dict) and isinstance(binding.get("bvid"), str)
                and re.fullmatch(r"BV[0-9A-Za-z]{10}", binding["bvid"])
                and type(binding.get("part")) is int and 1 <= binding["part"] <= 9999):
            raise ValueError("Invalid series binding")
    if "title" in route and not isinstance(route["title"], str):
        raise ValueError("Invalid title")
    if "source" in route and not isinstance(route["source"], (str, dict)):
        raise ValueError("Invalid source")
    if not isinstance(route.get("waypoints"), list) or len(route["waypoints"]) > 50_000:
        raise ValueError("Expected a waypoints array of at most 50000 samples")
    if not isinstance(route.get("points"), list) or len(route["points"]) > 4096:
        raise ValueError("Expected a points array of at most 4096 candidates")
    if not (route["waypoints"] or route["points"]):
        raise ValueError("Route is empty")
    ids, references = set(), set()
    for key in ("waypoints", "points"):
        for idx, p in enumerate(route[key]):
            where = f"{key}[{idx}]"
            if not isinstance(p, dict) or not all(_number(p.get(k)) for k in ("x", "y", "t")) or p["t"] < 0:
                raise ValueError(f"{where}: invalid position or time")
            if any(type(p.get(k)) is not int or not 0 <= p[k] <= 2_147_483_647
                   for k in ("layer", "segment")):
                raise ValueError(f"{where}: invalid layer or segment")
            if "realm" in p and p["realm"] != "shadow_realm":
                raise ValueError(f"{where}: invalid realm")
            if "realm_index" in p and (p.get("realm") != "shadow_realm"
                                        or type(p["realm_index"]) is not int
                                        or not 1 <= p["realm_index"] <= 5):
                raise ValueError(f"{where}: invalid shadow realm index")
            if key == "waypoints":
                continue
            if "collection_id" in p and (type(p["collection_id"]) is not int
                                           or not 1 <= p["collection_id"] <= 99999):
                raise ValueError(f"{where}: invalid collection_id")
            pid = p.get("id")
            if not isinstance(pid, str) or not ID.fullmatch(pid) or pid in ids:
                raise ValueError(f"{where}: missing, duplicate, or invalid id")
            ids.add(pid)
            if not isinstance(p.get("kind"), str) or p["kind"] not in KINDS:
                raise ValueError(f"{where}: invalid kind")
            if not isinstance(p.get("hint"), str) or len(p["hint"]) > 2048:
                raise ValueError(f"{where}: invalid hint")
            if "confidence" in p and (not _number(p["confidence"]) or not 0 <= p["confidence"] <= 1):
                raise ValueError(f"{where}: invalid confidence")
            path = p.get("thumbnail")
            if not isinstance(path, str) or (path and not THUMB.fullmatch(path)):
                raise ValueError(f"{where}: unsafe thumbnail")
            if path:
                references.add(path)
    teleports = _teleport_refs(route)
    references.update(teleports)
    if len(thumbs) >= MAX_COUNT or len({k.lower() for k in thumbs}) != len(thumbs):
        raise ValueError("Too many or duplicate thumbnail names")
    if references != thumbs.keys():
        raise ValueError("Missing or unreferenced thumbnails")
    size = len(json_bytes(route))
    for name, data in thumbs.items():
        if not THUMB.fullmatch(name) or not 0 < len(data) <= MAX_THUMB:
            raise ValueError("Invalid thumbnail name or size")
        size += len(data)
        if size > MAX_PACKAGE:
            raise ValueError("Route exceeds 128 MiB")
        if name in teleports:
            _teleport_shape(data)
        if not decode_images:
            # Launcher metadata preflight only. The normal validator still fully
            # decodes every WebP, including when writing out reviewed archives.
            if (len(data) < 20 or data[:4] != b"RIFF" or data[8:12] != b"WEBP"
                    or struct.unpack_from("<I", data, 4)[0] != len(data)-8):
                raise ValueError("Invalid WebP wrapper")
            continue
        from PIL import Image
        with Image.open(BytesIO(data), formats=("WEBP",)) as image:
            if image.size != (480, 270) or getattr(image, "is_animated", False):
                raise ValueError("Expected a single 480×270 WebP")
            image.load()


@contextmanager
def atomic_output(dest: Path, *, replace=False):
    if dest.exists() and not replace:
        raise FileExistsError(f"{dest} exists; choose another path or use --force")
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix=".groute-", delete=False, dir=dest.parent) as file:
        tmp = Path(file.name)
    try:
        yield tmp
        # The generated temporary file is always a sibling on the same filesystem.
        if replace:
            os.replace(tmp, dest)
        else:
            try:
                os.link(tmp, dest)
            except FileExistsError:
                raise
            except OSError:
                # FAT/exFAT lack hard links. Reserve the target before replacing it.
                with dest.open("xb"):
                    pass
                try:
                    os.replace(tmp, dest)
                except BaseException:
                    dest.unlink(missing_ok=True)
                    raise
    finally:
        tmp.unlink(missing_ok=True)


def write_archive(dest: Path, route, thumbs, *, replace=False):
    validate(route, thumbs)
    with atomic_output(dest, replace=replace) as tmp:
        with ZipFile(tmp, "w", compression=ZIP_STORED, allowZip64=False) as z:
            for name, payload in [("route.json", json_bytes(route)), *sorted(thumbs.items())]:
                entry = ZipInfo(name, date_time=(2000, 1, 1, 0, 0, 0))
                entry.create_system = 0
                entry.external_attr = 0x20
                z.writestr(entry, payload)
        if tmp.stat().st_size > MAX_PACKAGE:
            raise ValueError("Route exceeds 128 MiB")


def _directory(file):
    """Reject oversized central directories before zipfile allocates an entry per member."""
    size = file.seek(0, os.SEEK_END)
    if not 22 <= size <= MAX_PACKAGE:
        raise ValueError("Invalid groute file size")
    file.seek(size - 22)
    sig, disk, start, n0, n, length, pos, comment = struct.unpack("<4s4H2IH", file.read(22))
    if (sig != b"PK\x05\x06" or disk or start or n0 != n or not 1 <= n <= MAX_COUNT
            or comment or length > n * 256 or pos + length != size - 22):
        raise ValueError("Unsupported groute central directory")
    return n, pos


def validate_geometry(route: dict, atlas):
    """Check a parsed archive against a selected, not manifest-claimed, GMAP."""
    if (route["map"] != atlas.name
            or ("map_sha256" in route and route["map_sha256"] != atlas.digest)):
        raise ValueError("Route and selected map differ")
    for key in ("waypoints", "points", "teleports"):
        for i, row in enumerate(route.get(key, [])):
            if not (0 <= row["x"] < atlas.width and 0 <= row["y"] < atlas.height
                    and 0 <= row["layer"] < atlas.layers):
                raise ValueError(f"{key}[{i}]: outside selected map or layer")


def read_archive(path: Path, *, decode_images: bool = True, map_path: Path | None = None):
    with path.open("rb") as file:
        count, central = _directory(file)
        try:
            with ZipFile(file, "r") as z:
                entries = z.infolist()
                if len(entries) != count or entries[0].filename != "route.json":
                    raise ValueError("Expected route.json as first entry")
                names, expected, data = set(), 0, {}
                for entry in entries:
                    name = entry.filename
                    if (name != entry.orig_filename or name.lower() in names
                            or (name != "route.json" and not THUMB.fullmatch(name))):
                        raise ValueError("Unsafe or duplicate groute entry")
                    names.add(name.lower())
                    if (entry.compress_type != ZIP_STORED or entry.file_size != entry.compress_size
                            or entry.flag_bits & ~0x800 or entry.header_offset != expected
                            or entry.extra or entry.comment or stat.S_ISLNK(entry.external_attr >> 16)):
                        raise ValueError("Only simple contiguous stored ZIP entries are supported")
                    limit = MAX_JSON if name == "route.json" else MAX_THUMB
                    if not 0 < entry.file_size <= limit:
                        raise ValueError(f"Invalid size for {name!r}")
                    file.seek(expected)
                    local = struct.unpack("<4s5H3I2H", file.read(30))
                    if (local[0] != b"PK\x03\x04" or local[2] != entry.flag_bits or local[3] != ZIP_STORED
                            or local[6:9] != (entry.CRC, entry.file_size, entry.file_size)
                            or local[9:] != (len(name), 0)):
                        raise ValueError("Inconsistent local ZIP header")
                    expected += 30 + len(name) + entry.file_size
                    if expected > central:
                        raise ValueError("Entry overlaps central directory")
                    data[name] = z.read(entry)  # CRC checked; no extraction or filename joins.
                if expected != central:
                    raise ValueError("Unexpected bytes between entries and directory")
        except (BadZipFile, struct.error, UnicodeError) as exc:
            raise ValueError(f"Invalid groute ZIP: {exc}") from exc
    route = json.loads(data.pop("route.json").decode("utf-8"), object_pairs_hook=_unique, parse_constant=_nonfinite)
    validate(route, data, decode_images=decode_images)
    if map_path is not None:
        from .pin_snap import Map
        validate_geometry(route, Map.read(map_path))
    return route, data


def reviewer(path: Path, out: Path, replace=False):
    is_series = path.suffix.lower() == ".json"
    if is_series:
        from .series_catalog import read_doc, validate_manifest
        validate_manifest(read_doc(path))
    else:
        read_archive(path)
    template = Path(__file__).with_name("reviewer.html").read_text(encoding="utf-8")
    # Data is base64 only; not interpolated into HTML, JavaScript, URLs, or style declarations.
    payload = b64encode(path.read_bytes()).decode("ascii")
    with atomic_output(out, replace=replace) as tmp:
        target = "<!--SERIES_BYTES-->" if is_series else "<!--ROUTE_BYTES-->"
        html = template.replace(target, payload).replace("<!--ROUTE_BYTES-->", "").replace("<!--SERIES_BYTES-->", "")
        tmp.write_text(html, encoding="utf-8", newline="\n")
