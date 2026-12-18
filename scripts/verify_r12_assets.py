#!/usr/bin/env python3
"""Independently check the three offline navigation sidecars against the real atlas."""
from argparse import ArgumentParser
from collections import Counter, deque
import hashlib
import json
from pathlib import Path
import struct
from zipfile import ZipFile

FMT = struct.Struct("<8s5I32s")
EXPECTED = "98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db"
PINS = {"chest": 407, "oculus": 145, "wingdrop": 42, "mora": 113, "spincrystal": 18}
ANCHORS = {"waypoint": 102, "statue": 7}

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def main():
    p = ArgumentParser(description=__doc__)
    p.add_argument("--atlas", required=True, type=Path)
    p.add_argument("--data", type=Path, default=Path("data/snezhnaya_7_0"))
    p.add_argument("--routes", type=Path, help="Optional verified route series directory")
    p.add_argument("--out", type=Path)
    a = p.parse_args()
    atlas = digest(a.atlas)
    if atlas != EXPECTED:
        raise ValueError(f"Atlas SHA-256 mismatch: {atlas}")
    file = a.data / "nav_grid.bin"
    blob = file.read_bytes()
    magic, w, h, step, mw, mh, key = FMT.unpack_from(blob)
    weights = blob[FMT.size:]
    if (magic, w, h, step, mw, mh, key.hex(), len(weights)) != (
            b"TGNAV1\0\0", 992, 608, 8, 7936, 4864, atlas, 992 * 608):
        raise ValueError("Invalid TGNAV1 header or payload length")

    # Orthogonal components equal safe eight-way components when no diagonal
    # corner cutting is allowed. No claim about real-world climbability.
    component = [-1] * len(weights)
    q = deque()
    counts = []
    for i, cost in enumerate(weights):
        if cost >= 180 or component[i] != -1:
            continue
        label = len(counts)
        component[i] = label
        q.append(i)
        count = 0
        while q:
            k = q.popleft()
            count += 1
            for n in (k-1 if k % w else -1, k+1 if k % w < w-1 else -1,
                      k-w if k >= w else -1, k+w if k < len(weights)-w else -1):
                if n >= 0 and weights[n] < 180 and component[n] == -1:
                    component[n] = label
                    q.append(n)
        counts.append(count)

    def loc(item):
        x, y = item["x"], item["y"]
        if not (0 <= x < mw and 0 <= y < mh):
            raise ValueError(f"Outside atlas: {item}")
        return int(y // step) * w + int(x // step)

    tele_component = set()
    report = {
        "atlas_sha256": atlas, "grid": [w, h], "step": step,
        "grid_sha256": digest(file), "dry_cells": sum(counts), "dry_components": len(counts),
        "largest_dry_component": max(counts),
    }
    for filename, field, expected in (("official_teleports.json", "teleports", ANCHORS),
                                       ("official_collectibles.json", "pins", PINS)):
        full = a.data / filename
        doc = json.loads(full.read_text(encoding="utf-8"))
        pts = doc[field]
        kinds = dict(Counter(t["kind"] for t in pts))
        if doc["format_version"] != 1 or doc["map_sha256"] != atlas or kinds != expected:
            raise ValueError(f"Invalid {field} catalog")
        if len({t["id"] for t in pts}) != len(pts):
            raise ValueError(f"Duplicate {field} ID")
        for x in pts:
            if x["layer"] != 0 or component[loc(x)] < 0:
                raise ValueError(f"{field}: point needs a matching terrain layer or dry cell")
        if field == "teleports":
            tele_component = {component[loc(x)] for x in pts}
        report[field] = {
            "count": len(pts), "kinds": kinds, "sha256": digest(full),
            "on_components_with_teleport": sum(component[loc(x)] in tele_component for x in pts),
        }
    if a.routes:
        parts = tuple(sorted(a.routes.glob("P*.groute")))
        levels = Counter()
        for part in parts:
            with ZipFile(part) as z:
                route = json.loads(z.read("route.json"))
            if route["map_sha256"] != atlas:
                raise ValueError(f"Wrong atlas in {part.name}")
            for x in route["points"]:
                if x["layer"] != 0:
                    levels["non_surface"] += 1
                elif component[loc(x)] < 0:
                    levels["surface_blocked"] += 1
                else:
                    levels["surface_dry"] += 1
        report["route_inventory"] = {"parts": len(parts), **levels}
    text = json.dumps(report, ensure_ascii=False, indent=2) + "\n"
    if a.out:
        a.out.write_text(text, encoding="utf-8")
    print(text, end="")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
