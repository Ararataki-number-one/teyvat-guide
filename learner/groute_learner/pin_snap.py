"""Optional, offline registration against an authorized pin table.

Only video-supported point candidates can move; no pin synthesizes a point,
a label, a review decision, game progress, a timestamp or image. Coordinates
are GMAP pixels, either supplied directly or registered with control points.
"""
from __future__ import annotations

from bisect import bisect_left, bisect_right
from collections import Counter, defaultdict
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import tempfile

from .groute_io import KINDS, _nonfinite, _unique, read_archive, sha256, write_archive
from .series_catalog import BV, read_doc, validate_manifest, write_doc

PIN_KINDS = (KINDS - {"other"}) | {"shrine", "teleport"}
MAX_BYTES = 32 << 20
MAX_PINS = 120_000
MAX_EVENTS = 30_000
# Bounded component search. Dense problem clusters are sent to human review.
MAX_CELLS = 2048
MAX_COMPONENT = 32
MAX_SUPPORT = 256
UNMATCHED = .88
INF = 1e6


def _real(v, lo, hi):
    return type(v) in (float, int) and lo <= v <= hi and math.isfinite(v)


def _integer(v, lo, hi):
    return type(v) is int and lo <= v <= hi


def _local(path, suffix):
    path = Path(path)
    if (str(path).startswith(("//", "\\\\")) or "://" in str(path) or path.suffix.lower() != suffix
            or path.is_symlink() or not path.is_file() or str(path.resolve()).startswith(("//", "\\\\"))):
        raise ValueError(f"Expected a regular local {suffix} input")
    return path


@dataclass(frozen=True)
class Map:
    name: str
    digest: str
    width: int
    height: int
    layers: int
    ppm: float

    @classmethod
    def read(cls, path):
        path = _local(path, ".gmap")
        with path.open("rb") as f:
            header = f.read(64)
        if len(header) != 64 or header[:8] != b"GMAP1\r\n\x00":
            raise ValueError("Expected a GMAP v1 header")
        v, w, h, z, levels, tile, ppm, size = struct.unpack_from("<6IdQ", header, 8)
        if not (v == 1 and levels == 4 and tile == 128 and 32 <= w <= 65535 and 32 <= h <= 65535
                and 1 <= z <= 64 and w*h <= 268435456 and .001 <= ppm <= 1e5 and size == path.stat().st_size):
            raise ValueError("Invalid GMAP dimensions, scale or length")
        return cls(path.name, sha256(path), w, h, z, ppm)


def _transform(doc, atlas):
    """Require an explicit pixel coordinate system or three anchors plus independent check(s)."""
    if doc.get("coordinate_system") == "gmap_pixels" and "controls" not in doc:
        return lambda x, y: (x, y)
    controls = doc.get("controls")
    if (doc.get("coordinate_system") != "affine" or not isinstance(controls, list)
            or not 4 <= len(controls) <= 256):
        raise ValueError("Use gmap_pixels or affine with at least 4 paired control points")
    seen = set()
    for c in controls:
        if (not isinstance(c, list) or len(c) != 4 or not all(_real(v, -1e8, 1e8) for v in c)
                or not 0 <= c[2] < atlas.width or not 0 <= c[3] < atlas.height or tuple(c[:2]) in seen):
            raise ValueError("Expected distinct [x,y,map_x,map_y] control points")
        seen.add(tuple(c[:2]))
    # Orientations can differ, including a y-axis flip. Refuse near-collinear
    # registration triangles in either coordinate system.
    a, b, c = controls[:3]
    for i in (0, 2):
        u, v = b[i]-a[i], b[i+1]-a[i+1]
        s, t = c[i]-a[i], c[i+1]-a[i+1]
        if abs(u*t - s*v) < max(1e-8, .01*max(u*u + v*v, s*s + t*t)):
            raise ValueError("Ill-conditioned or collinear affine controls")
    u, v = b[0]-a[0], b[1]-a[1]
    s, t = c[0]-a[0], c[1]-a[1]
    det = u*t - s*v

    def project(x, y):
        q, r = x-a[0], y-a[1]
        first, second = (q*t-s*r)/det, (u*r-v*q)/det
        return tuple(a[i] + first*(b[i]-a[i]) + second*(c[i]-a[i]) for i in (2, 3))

    for x, y, mx, my in controls[3:]:
        if math.dist(project(x, y), (mx, my)) > 2.0:
            raise ValueError("A held-out control misses by more than 2 GMAP pixels")
    return project


def _context(p):
    return (p["layer"], p.get("realm"), p.get("realm_index"))


def _fits(p, atlas):
    return (_real(p.get("x"), 0, atlas.width) and p["x"] < atlas.width
            and _real(p.get("y"), 0, atlas.height) and p["y"] < atlas.height
            and _integer(p.get("layer"), 0, atlas.layers-1))


def _pins(doc, atlas):
    allowed = {"format_version", "map", "map_sha256", "coordinate_system", "controls", "pins", "bvid", "source"}
    if (not isinstance(doc, dict) or set(doc)-allowed or not _integer(doc.get("format_version"), 1, 1)
            or doc.get("map") != atlas.name or doc.get("map_sha256") != atlas.digest):
        raise ValueError("Pin table schema, map name or map SHA-256 mismatch")
    if "bvid" in doc and not (isinstance(doc["bvid"], str) and BV.fullmatch(doc["bvid"])):
        raise ValueError("Invalid pin table bvid")
    if "source" in doc and not (isinstance(doc["source"], str) and len(doc["source"]) <= 512):
        raise ValueError("Invalid pin table source")
    project = _transform(doc, atlas)
    if not isinstance(doc.get("pins"), list) or not 1 <= len(doc["pins"]) <= MAX_PINS:
        raise ValueError(f"Expected 1..{MAX_PINS} pins")
    seen, pins = set(), {}
    required = {"id", "kind", "x", "y", "layer"}
    for row in doc["pins"]:
        if (not isinstance(row, dict) or required-set(row)
                or set(row)-required-{"realm", "realm_index", "part", "t"}):
            raise ValueError("Invalid or missing pin fields")
        p = dict(row)
        if (not isinstance(p["id"], str) or not re.fullmatch(r"[A-Za-z0-9_-]{1,96}", p["id"])
                or p["id"] in pins or not isinstance(p["kind"], str) or p["kind"] not in PIN_KINDS):
            raise ValueError("Invalid/duplicate pin id or kind")
        if not all(_real(p[k], -1e8, 1e8) for k in ("x", "y")):
            raise ValueError("Invalid pin coordinates")
        p["x"], p["y"] = project(p["x"], p["y"])
        if not _fits(p, atlas):
            raise ValueError("Pin is outside the registered map/layer")
        if ("realm" in p and p["realm"] != "shadow_realm") or (
                "realm_index" in p and ("realm" not in p or not _integer(p["realm_index"], 1, 5))):
            raise ValueError("Invalid pin realm")
        if "part" in p and ("bvid" not in doc or not _integer(p["part"], 1, 9999)):
            raise ValueError("Part-scoped pins require a series bvid and part number")
        if "t" in p and (not _real(p["t"], 0, 1e9) or ("bvid" in doc and "part" not in p)):
            raise ValueError("Time-scoped pins in a series need a part and a valid time")
        identity = (_context(p), p["kind"], p["x"], p["y"])
        if identity in seen:
            raise ValueError("Duplicate kind and registered location; reconcile pin aliases first")
        seen.add(identity)
        pins[p["id"]] = p
    return pins


def _assignment(rows, cols, costs, forbidden=None):
    """Exact rectangular minimum-cost assignment with one private rejection column per row.

    Shortest augmenting path Hungarian variant. Ordering is deterministic.
    A second pass forbids each selected edge to detect near-equivalent solutions.
    """
    n, m = len(rows), len(cols) + len(rows)
    u, v, p, prev = [0.]*(n+1), [0.]*(m+1), [0]*(m+1), [0]*(m+1)
    mat = []
    for i, r in enumerate(rows):
        mat.append([INF if (r, c) == forbidden else costs.get((r, c), INF) for c in cols]
                   + [UNMATCHED if i == j else INF for j in range(n)])
    for i in range(1, n+1):
        p[0] = i
        j = 0
        best, used = [INF*2]*(m+1), [False]*(m+1)
        while True:
            used[j] = True
            row = p[j]
            delta, target = INF*2, 0
            for k in range(1, m+1):
                if used[k]:
                    continue
                residual = mat[row-1][k-1] - u[row] - v[k]
                if residual < best[k]:
                    best[k], prev[k] = residual, j
                if best[k] < delta:
                    delta, target = best[k], k
            for k in range(m+1):
                if used[k]:
                    u[p[k]] += delta
                    v[k] -= delta
                else:
                    best[k] -= delta
            j = target
            if p[j] == 0:
                break
        while j:
            prior = prev[j]
            p[j] = p[prior]
            j = prior
    return (-v[0], [(rows[p[j]-1], cols[j-1]) for j in range(1, len(cols)+1) if p[j]])


def solve(costs, margin):
    """Split the sparse graph into components; defer dense or ambiguous cases."""
    left, right = defaultdict(set), defaultdict(set)
    for a, b in costs:
        left[a].add(b)
        right[b].add(a)
    matches, unresolved, unseen = {}, {}, set(left)
    for first in sorted(left):
        if first not in unseen:
            continue
        queue, rows, cols = [first], set(), set()
        while queue:
            a = queue.pop()
            if a not in unseen:
                continue
            unseen.remove(a)
            rows.add(a)
            for b in left[a] - cols:
                cols.add(b)
                queue.extend(right[b] & unseen)
        rows, cols = sorted(rows), sorted(cols)
        if max(len(rows), len(cols)) > MAX_COMPONENT:
            unresolved.update((r, "dense") for r in rows)
            continue
        best, pairs = _assignment(rows, cols, costs)
        unresolved.update((r, "conflict") for r in rows)
        for a, b in pairs:
            alt, _ = _assignment(rows, cols, costs, (a, b))
            if alt - best <= margin + 1e-10:
                unresolved[a] = "ambiguous"
            else:
                matches[a] = b
                del unresolved[a]
    return matches, unresolved


def _kind(point, route):
    kind = point["kind"]
    if kind == "chest" and ("地灵龛" in point["hint"] or route.get("title", "").startswith("地灵龛")):
        return "shrine"
    return kind


def _observed(p):
    e = p.get("evidence")
    return (not p.get("reviewed") and isinstance(e, list) and
            ("counter:+1" in e or ("prompt:gone" in e and "loot:row" in e)))


class Matcher:
    def __init__(self, table, gmap, radius_m=6., window_s=1.5, margin=.025):
        if not (_real(radius_m, .05, 100) and _real(window_s, .01, 30) and _real(margin, 0, .5)):
            raise ValueError("Pin radius 0.05..100 m, window 0.01..30 s, margin 0..0.5")
        self.atlas = Map.read(gmap)
        table = _local(table, ".json")
        if not 0 < table.stat().st_size <= MAX_BYTES:
            raise ValueError("Pin table exceeds 32 MiB or is empty")
        raw = table.read_bytes()
        try:
            doc = json.loads(raw.decode("utf-8-sig"), object_pairs_hook=_unique, parse_constant=_nonfinite)
        except RecursionError as exc:
            raise ValueError("Excessive pin table nesting") from exc
        self.pins = _pins(doc, self.atlas)
        self.bvid = doc.get("bvid")
        self.digest = hashlib.sha256(raw).hexdigest()
        self.radius, self.window, self.margin = radius_m*self.atlas.ppm, window_s, margin
        self.grid = defaultdict(list)
        for pid, p in self.pins.items():
            self.grid[(_context(p), p["kind"], *self.cell(p))].append(pid)
        self.costs, self.support, self.skips = {}, {}, {}
        self.matches = None
        self.seen = set()
        self.visits = 0

    @classmethod
    def from_args(cls, args):
        return cls(args.pins, args.map, args.pin_radius_m, args.pin_window_s, args.pin_margin)

    def cell(self, p):
        return int(p["x"] // self.radius), int(p["y"] // self.radius)

    def _candidate(self, key, point, kind, part, samples):
        x, y = self.cell(point)
        nearby = []
        for a in (x-1, x, x+1):
            for b in (y-1, y, y+1):
                nearby.extend(self.grid.get((_context(point), kind, a, b), ()))
        if len(nearby) > MAX_CELLS or len(samples) > MAX_SUPPORT:
            raise ValueError("Pin or support region too dense; narrow the radius/window")
        self.visits += len(nearby)*max(1, len(samples))
        if self.visits > 8_000_000:
            raise ValueError("Too many local pin checks; split the table or narrow the radius/window")
        for pid in nearby:
            pin = self.pins[pid]
            if pin.get("part", part) != part:
                continue
            delta = abs(pin.get("t", point["t"]) - point["t"]) / self.window
            D = math.hypot(point["x"]-pin["x"], point["y"]-pin["y"]) / self.radius
            if D > 1 or delta > 1:
                continue
            witness = None
            for w in samples:
                dw = math.hypot(w["x"]-pin["x"], w["y"]-pin["y"]) / self.radius
                dt = abs(w["t"]-point["t"]) / self.window
                if dw <= 1 and dt <= 1:
                    s = (dw**2 + dt**2, w["t"])
                    if witness is None or s < witness:
                        witness = s
            if witness is None:
                continue
            score = .60*D**2 + .25*witness[0] + .15*delta**2
            if score >= UNMATCHED:
                continue
            self.costs[(key, pid)] = score
            self.support[(key, pid)] = witness[1]
            if len(self.costs) > 200_000:
                raise ValueError("Too many edges; split the table or narrow the radius/window")

    def observe(self, route):
        if self.matches is not None:
            raise ValueError("Assignment already finalized")
        binding = route.get("series", {})
        part = binding.get("part", 0)
        if self.bvid and binding.get("bvid") != self.bvid:
            raise ValueError("Pin table and route do not share a series binding")
        if (part and not self.bvid and any("t" in p for p in self.pins.values())):
            raise ValueError("Time-scoped pins need bvid + part for multipart routes")
        if part in self.seen or "pin_snap" in route:
            raise ValueError("Duplicate part or already snapped route; start with original observations")
        if route["map"] != self.atlas.name or route.get("map_sha256") != self.atlas.digest:
            raise ValueError("Route and pin table map bindings differ")
        self.seen.add(part)
        samples = defaultdict(list)
        starts = {}
        has_teleport = any(p["kind"] == "teleport" for p in self.pins.values())
        for i, w in enumerate(route["waypoints"]):
            if not _fits(w, self.atlas):
                raise ValueError("Observed waypoint outside map")
            samples[(w["segment"], _context(w))].append(w)
            if has_teleport and w["segment"] not in starts:
                starts[w["segment"]] = i
        times = {}
        for k, seq in samples.items():
            seq.sort(key=lambda w: w["t"])
            times[k] = [w["t"] for w in seq]
        for i, point in enumerate(route["points"]):
            key = (part, "point", i)
            if not _fits(point, self.atlas):
                raise ValueError("Observed point outside map")
            if not _observed(point):
                self.skips[key] = "protected_or_unobserved"
                continue
            k = (point["segment"], _context(point))
            t = times.get(k, [])
            lo, hi = bisect_left(t, point["t"]-self.window), bisect_right(t, point["t"]+self.window)
            self.skips[key] = "no_supported_pin"
            self._candidate(key, point, _kind(point, route), part, samples[k][lo:hi])
        for i in starts.values():
            key = (part, "anchor", i)
            w = route["waypoints"][i]
            self.skips[key] = "no_supported_pin"
            self._candidate(key, w, "teleport", part, [w])
        if len(self.skips) > MAX_EVENTS:
            raise ValueError("Too many events; split the assignment batch")

    def finish(self):
        self.matches, more = solve(self.costs, self.margin)
        self.skips.update(more)
        for key in self.matches:
            del self.skips[key]
        return self.summary()

    def summary(self, part=None):
        if self.matches is None:
            raise ValueError("Assignment not finalized")
        picked = [k for k in self.matches if part is None or k[0] == part]
        missed = Counter(v for k, v in self.skips.items() if k[1] == "point" and (part is None or k[0] == part))
        stats = {"version": 1, "table_sha256": self.digest,
                 "radius_m": self.radius/self.atlas.ppm, "window_s": self.window, "margin": self.margin,
                 "matched_points": sum(k[1] == "point" for k in picked),
                 "segment_anchor_candidates": sum(k[1] == "anchor" for k in picked),
                 "unsnapped_points": dict(sorted(missed.items()))}
        if part is None:
            stats.update(table_pins=len(self.pins), unused_pins=len(self.pins)-len(self.matches))
        return stats

    def apply(self, route):
        part = route.get("series", {}).get("part", 0)
        if self.matches is None or part not in self.seen or "pin_snap" in route:
            raise ValueError("Unknown part, duplicate application or incomplete matching")
        for key, pid in self.matches.items():
            if key[0] != part:
                continue
            pin = self.pins[pid]
            if key[1] == "anchor":
                # A nearby teleport is not proof of a teleport or an unlock.
                # Leave path geometry and the collectible list entirely unchanged.
                route["waypoints"][key[2]]["nearby_anchor"] = {"id": pid, "x": pin["x"], "y": pin["y"]}
                continue
            p = route["points"][key[2]]
            p["pin_match"] = {"id": pid, "kind": pin["kind"], "observed_x": p["x"], "observed_y": p["y"],
                              "support_t": self.support[key, pid], "cost": round(self.costs[key, pid], 8),
                              "distance_m": round(math.dist((p["x"], p["y"]), (pin["x"], pin["y"]))/self.atlas.ppm, 5)}
            p["x"], p["y"] = pin["x"], pin["y"]
        route["pin_snap"] = self.summary(part)
        return route


def attach(route, matcher):
    matcher.observe(route)
    summary = matcher.finish()
    matcher.apply(route)
    return summary


def attach_batch(manifest, folder, output, matcher, *, in_place=False):
    """Two passes cap thumbnail memory at one route. In-place only for newly learned outputs."""
    sources = []
    for row in manifest["parts"]:
        if not row["route"]:
            continue
        src = _local(folder/row["route"], ".groute")
        route, images = read_archive(src)
        del images
        if route.get("series") != {"bvid": manifest["bvid"], "part": row["part"]}:
            raise ValueError("Wrong series binding")
        matcher.observe(route)
        sources.append((src, sha256(src)))
    if not sources:
        raise ValueError("No observed routes to snap")
    summary = matcher.finish()
    for src, digest in sources:
        route, images = read_archive(src)
        if sha256(src) != digest:
            raise ValueError("Route changed during matching")
        matcher.apply(route)
        write_archive(output/src.name, route, images, replace=in_place)
        del images
    manifest["pin_snap"] = summary
    return summary


def snap_existing(args):
    """New files only. Never alter original archives or the user's map."""
    src = _local(args.route, args.route.suffix.lower())
    dest = args.output
    if dest.exists() or dest.is_symlink() or str(dest).startswith(("//", "\\\\")):
        raise ValueError("Choose a new local output path (no overwrite)")
    matcher = Matcher.from_args(args)
    if src.suffix.lower() == ".groute":
        if dest.suffix.lower() != ".groute":
            raise ValueError("Expected a new .groute destination")
        route, images = read_archive(src)
        summary = attach(route, matcher)
        write_archive(dest, route, images)
    elif src.suffix.lower() == ".json":
        doc = validate_manifest(read_doc(src))
        if doc.get("map") != matcher.atlas.name or doc.get("map_sha256") != matcher.atlas.digest:
            raise ValueError("Series map mismatch")
        dest.parent.mkdir(parents=True, exist_ok=True)
        # Publish only after the full set of archives has passed validation.
        with tempfile.TemporaryDirectory(dir=dest.parent, prefix=".pin-snap-") as temp:
            staging = Path(temp)/"series"
            summary = attach_batch(doc, src.parent, staging, matcher)
            write_doc(validate_manifest(doc), staging/"series.json")
            staging.rename(dest)
        dest = dest/"series.json"
    else:
        raise ValueError("Choose a local .groute or series.json")
    return {"output": str(dest), "pin_snap": summary}

