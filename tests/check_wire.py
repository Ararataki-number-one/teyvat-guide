#!/usr/bin/env python3
"""Independent route wire checks; intentionally uses only the Python stdlib."""
import json
import math
from pathlib import Path
import re
import sys
from zipfile import ZIP_STORED, ZipFile


MiB = 1024**2
THUMB = re.compile(r"thumbs/[A-Za-z0-9_-]{1,64}\.webp\Z")
ID = re.compile(r"[A-Za-z0-9_-]{1,64}\Z")


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def object_pairs(items):
    o = {}
    for k, v in items:
        require(k not in o, f"duplicate JSON key: {k}")
        o[k] = v
    return o


def timestamped(o, label):
    require(isinstance(o, dict), f"{label} is not an object")
    for key in ("x", "y", "t"):
        v = o.get(key)
        require(type(v) in (int, float) and math.isfinite(v), f"{label}.{key} non-finite")
    require(o["t"] >= 0, f"{label}.t negative")
    for key in ("layer", "segment"):
        v = o.get(key)
        require(type(v) is int and v >= 0, f"{label}.{key} invalid")


def check(path):
    require(path.is_file() and path.stat().st_size <= 144*MiB, "not a bounded route ZIP")
    with ZipFile(path) as z:
        entries = z.infolist()
        require(1 <= len(entries) <= 4097 and entries[0].filename == "route.json", "entries / order")
        known = set()
        total = 0
        for f in entries:
            nm = f.filename
            require(nm not in known, f"duplicate ZIP name: {nm}")
            known.add(nm)
            require(f.compress_type == ZIP_STORED and not (f.flag_bits & 1), f"unsupported flags: {nm}")
            require(not f.is_dir() and (nm == "route.json" or THUMB.fullmatch(nm)), f"unexpected name: {nm}")
            require(f.file_size == f.compress_size and f.file_size <= (8*MiB if nm == "route.json" else 512*1024),
                    f"oversize member: {nm}")
            total += f.file_size
        require(total <= 128*MiB, "shared byte limit")
        d = json.loads(z.read("route.json").decode("utf-8", "strict"), object_pairs_hook=object_pairs)
        require(type(d.get("format_version")) is int and d["format_version"] == 1, "version")
        nm = d.get("map")
        require(isinstance(nm, str) and re.fullmatch(r"[^/\\\x00-\x1f]{1,250}\.gmap", nm), "map basename")
        points, way = d["points"], d["waypoints"]
        require(isinstance(way, list) and len(way)<=50000 and isinstance(points, list) and len(points)<=4096, "list bounds")
        ids = set()
        refs = set()
        prev_t = -1.0
        segments = {}
        for w in way:
            timestamped(w, "waypoint")
            require(w["t"] >= prev_t, "waypoint times not ordered")
            prev_t = w["t"]
            segment = w["segment"]
            require(segments.setdefault(segment, w["layer"]) == w["layer"], "mixed layers within a segment")
        for p in points:
            timestamped(p, "point")
            require(isinstance(p.get("id"), str) and ID.fullmatch(p["id"]) and p["id"] not in ids, "point id")
            ids.add(p["id"])
            require(p.get("kind") in ("chest", "oculus", "investigate", "other"), "kind")
            require(isinstance(p.get("hint"), str), "hint")
            require(isinstance(p.get("thumbnail"), str), "thumbnail field")
            ref = p["thumbnail"]
            if ref:
                require(ref in known and THUMB.fullmatch(ref), f"thumbnail missing: {ref}")
                refs.add(ref)
        for ref in known - {"route.json"}:
            data = z.read(ref)
            require(len(data) >= 16 and data[:4] == b"RIFF" and data[8:12] == b"WEBP", f"invalid WebP: {ref}")
            require(int.from_bytes(data[4:8], "little") + 8 == len(data), f"bad WebP size: {ref}")
        require(not z.testzip(), "CRC mismatch")
        # This utility audits the synthetic fixture: verify it actually exercises the path.
        require(len(segments) >= 2 and len(points) >= 2 and len(refs) >= 2, "fixture lacks segments, events or WebP")
        return {"path": str(path), "segments": len(segments), "waypoints": len(way),
                "points": len(points), "referenced_thumbnails": len(refs), "bytes": path.stat().st_size}


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: check_wire.py SYNTHETIC.groute")
    try:
        print("GROUTE_WIRE_SMOKE", json.dumps(check(Path(sys.argv[1])), sort_keys=True))
    except (OSError, ValueError, KeyError, TypeError) as x:
        sys.exit(f"invalid route: {x}")
