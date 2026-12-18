"""Title accounting for multipart walk-throughs. No media access or coordinate generation.

A title's inclusive number range, its cumulative achievement counter and an
observed HUD label are three different things. Keep all three, including gaps.
"""
from __future__ import annotations

from collections import Counter
import hashlib
import json
from pathlib import Path
import re

from .groute_io import KINDS, _nonfinite, _unique, atomic_output

BVID = "BV1BMgj6MEz4"
BUNDLED = Path(__file__).with_name("catalog") / (BVID + ".json")
BV = re.compile(r"BV[A-Za-z0-9]{10}")
BASENAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,95}\.groute")
RESERVED = re.compile(r"(?i)(?:con|prn|aux|nul|com[1-9]|lpt[1-9])\.groute")
ROLES = ("main", "summary", "correction")
STATUS = ("metadata_only", "not_selected", "missing", "ambiguous", "failed", "learned")
MAX_PARTS = 256
MAX_SERIES = 2 << 20
# These are the *author's title conventions*, not assertions about game assets.
NAMES = {"oculus": r"(?:冰)?神瞳", "wingdrop": "影生翼滴", "button": "(?:纹路精巧的)?纽扣",
         "blueprint": "(?:枪械)?蓝图", "mora": "摩拉(?:堆)?", "spincrystal": "(?:旋曜)?玉帛"}
NUMBER = r"([1-9][0-9]{0,4})(?![0-9])"
RANGE = NUMBER + r"(?:\s*[-–—~～至]\s*" + NUMBER + r")?"
CHESTS = re.compile(r"共\s*" + NUMBER + r"\s*个\s*[(（]\s*" + RANGE + r"\s*[)）]")


def read_doc(path: Path) -> dict:
    if not path.is_file() or not 0 < path.stat().st_size <= MAX_SERIES:
        raise ValueError("Expected a nonempty local JSON file of at most 2 MiB")
    doc = json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=_unique,
                     parse_constant=_nonfinite)
    if not isinstance(doc, dict):
        raise ValueError("Expected a JSON object")
    return doc


def write_doc(doc, path: Path, replace=False):
    if path.suffix.lower() != ".json":
        raise ValueError("Use a .json output")
    payload = (json.dumps(doc, allow_nan=False, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    if len(payload) > MAX_SERIES:
        raise ValueError("Series JSON exceeds 2 MiB")
    with atomic_output(path, replace=replace) as temporary:
        temporary.write_bytes(payload)


def integer(v, lower=1, upper=99999):
    return type(v) is int and lower <= v <= upper


def _text(v, field):
    if not (isinstance(v, str) and v.strip() and len(v) <= 2048 and "\x00" not in v):
        raise ValueError(f"Missing or invalid {field}")
    return v


def parse_title(title: str, role="main") -> dict:
    _text(title, "part title")
    if role not in ROLES:
        raise ValueError("Invalid part role")
    ids, ranges, counts = {}, {}, {}
    out = {"ranges": ranges, "counts": counts, "ids": ids,
           "quests": re.findall(r"【([^】]+)】", title), "realms": []}
    plain = re.sub(r"【[^】]*】", "", title)
    region = re.split(r"\s*(?:共\s*\d+\s*个|成就数|(?:冰)?神瞳\s*\d|影生翼滴\s*\d|摩拉\s*\d)", plain, 1)[0]
    if region.strip():
        out["label"] = region.strip()

    def record(kind, a, b, declared=None):
        lo, hi = int(a), int(b or a)
        if kind in ids or hi < lo or hi - lo >= 4096 or (declared and hi - lo + 1 != int(declared)):
            raise ValueError(f"Inconsistent {kind} range in {title!r}")
        ranges[kind] = [lo, hi]
        ids[kind] = list(range(lo, hi + 1))
        counts[kind] = hi - lo + 1

    if role == "correction":
        # An unnumbered repeat list cannot identify which earlier boxes appear.
        repeated = re.search(r"宝箱\s*共\s*" + NUMBER + "个", plain)
        if repeated and "前面都" in plain:
            out["duplicate_counts"] = {"chest": int(repeated[1])}
        return out
    for m in CHESTS.finditer(plain):
        record("chest", m[2], m[3], m[1])
    if not counts.get("chest") and re.search(r"共\s*\d+\s*个\s*[(（]\s*\d", plain):
        raise ValueError(f"Malformed chest range: {title}")
    if m := re.search(r"成就数\s*" + NUMBER, plain):
        out["achievement_count"] = int(m[1])  # cumulative, NOT a collectible range
    for kind, label in NAMES.items():
        if m := re.search(label + r"\s*" + NUMBER + r"\s*级多\s*" + NUMBER + r"\s*个", plain):
            out.setdefault("level_summary", {})[kind] = {"level": int(m[1]), "surplus": int(m[2])}
            continue
        for m in re.finditer(label + r"\s*" + RANGE + r"(?!\s*(?:级|个|[-–—~～至]))", plain):
            record(kind, m[1], m[2])
    for m in re.finditer(r"影域\s*([1-5])(?![0-9])", plain):
        out["realms"].append(int(m[1]))
    if m := re.search(NUMBER + r"\s*个启圣之尘", plain):
        out["extra_counts"] = {"启圣之尘": int(m[1])}
    if "残香之引后续" in plain:
        out["label"] = "残香之引后续"
        out["quests"].append("残香之引后续")
        out["counts_toward_exploration"] = "算探索度" in plain
    return out


def title_totals(title, parts):
    """Distinct, explicit IDs only. A headline count does not fill missing IDs."""
    advertised, mentioned = {}, []
    for kind, token in {**NAMES, "achievement": "成就数"}.items():
        if m := re.search(token + r"\s*" + NUMBER, title):
            advertised[kind] = int(m[1])
        elif re.search(token, title):
            mentioned.append(kind)
    seen, repeats = {}, Counter()
    for p in parts:
        for kind, values in p["expected"]["ids"].items():
            seen.setdefault(kind, Counter()).update(values)
        repeats.update(p["expected"].get("duplicate_counts", {}))
    return {
        "headline_counts": advertised, "mentioned_without_count": mentioned,
        "numbered_counts": {k: len(v) for k, v in seen.items()},
        "numbered_bounds": {k: [min(v), max(v)] for k, v in seen.items()},
        "numbered_overlaps": {k: sorted(i for i, n in v.items() if n > 1)
                              for k, v in seen.items() if max(v.values()) > 1},
        "unassigned_counts": {k: n - len(seen.get(k, {})) for k, n in advertised.items()
                              if k != "achievement" and n > len(seen.get(k, {}))},
        "correction_repeats": dict(repeats),
        "realms": [i for p in parts for i in p["expected"]["realms"]],
        "achievement_count": next((p["expected"]["achievement_count"] for p in reversed(parts)
                                  if "achievement_count" in p["expected"]), None),
    }


def build_catalog(raw: dict, *, source_sha256=None) -> dict:
    if isinstance(raw.get("data"), dict):
        if raw.get("code", 0) != 0:
            raise ValueError("Public page metadata unavailable")
        raw = raw["data"]
    pages, bvid = raw.get("pages"), raw.get("bvid")
    if not isinstance(bvid, str) or not BV.fullmatch(bvid):
        raise ValueError("Invalid bvid")
    title = _text(raw.get("title"), "series title")
    if not isinstance(pages, list) or not 1 <= len(pages) <= MAX_PARTS:
        raise ValueError("Expected a 1..256 page list")
    if raw.get("videos", len(pages)) != len(pages):
        raise ValueError("Declared video count differs from pagelist")
    if bvid == BVID and len(pages) != 31:
        raise ValueError(f"{BVID} needs its complete 31-part catalog, not a subset")
    parts, cids = [], set()
    for i, pg in enumerate(pages, 1):
        if not isinstance(pg, dict) or not integer(pg.get("page")) or pg["page"] != i:
            raise ValueError("Pages must be unique, in increasing order, starting at 1")
        name = _text(pg.get("part"), f"P{i} title")
        role = pg.get("role", "main")
        if bvid == BVID:
            role = "summary" if i in (1, 30) else "correction" if i == 31 else "main"
        row = {"part": i, "title": name, "role": role, "route": None,
               "status": "metadata_only", "expected": parse_title(name, role)}
        if "cid" in pg:
            cid = pg["cid"]
            if (isinstance(cid, bool) or not isinstance(cid, (int, str))
                    or not re.fullmatch("[1-9][0-9]{0,18}", str(cid)) or str(cid) in cids):
                raise ValueError(f"P{i}: invalid or duplicate cid")
            cids.add(str(cid))
            row["cid"] = str(cid) if int(cid) >= 2**53 else cid
        if "duration" in pg:
            if not integer(pg["duration"], 0, 2**31 - 1):
                raise ValueError(f"P{i}: invalid duration")
            row["duration"] = pg["duration"]
        parts.append(row)
    out = {"format_version": 1, "bvid": bvid, "title": title, "parts": parts,
           "expected": title_totals(title, parts), "evidence": "pagelist_titles_only"}
    for key in ("author", "mid", "aid"):
        if key in raw and type(raw[key]) in (str, int):
            out[key] = raw[key]
    if source_sha256:
        out["pagelist_sha256"] = source_sha256
    if all("duration" in p for p in parts):
        out["duration"] = sum(r["duration"] for r in parts)
        if "duration" in raw and raw["duration"] != out["duration"]:
            out["declared_duration"] = raw["duration"]
    return out


def load_catalog(path: Path = BUNDLED) -> dict:
    raw = read_doc(path)
    if "parts" in raw:
        # Rebuild from titles. Never carry stale routes or counts into a new run.
        validate_manifest(raw)
        raw = {**raw, "pages": [
            {**{k: p[k] for k in ("role", "cid", "duration") if k in p},
             "page": p["part"], "part": p["title"]} for p in raw["parts"]]}
        return build_catalog(raw, source_sha256=raw.get("pagelist_sha256"))
    return build_catalog(raw, source_sha256=hashlib.sha256(path.read_bytes()).hexdigest())


def validate_manifest(doc):
    if not (isinstance(doc, dict) and integer(doc.get("format_version"), 1, 1)
            and isinstance(doc.get("bvid"), str) and BV.fullmatch(doc["bvid"])
            and isinstance(doc.get("parts"), list) and 1 <= len(doc["parts"]) <= MAX_PARTS):
        raise ValueError("Malformed format_version 1 series")
    _text(doc.get("title"), "series title")
    if "default_scale" in doc and not (type(doc["default_scale"]) in (int, float)
                                       and .125 <= doc["default_scale"] <= 4.63):
        raise ValueError("Invalid series default_scale")
    for flag in ("auto_mark_allowed", "auto_mark_requires_opt_in"):
        if flag in doc and type(doc[flag]) is not bool:
            raise ValueError(f"Invalid series {flag}")
    if "map_sha256" in doc and not (isinstance(doc["map_sha256"], str)
                                    and re.fullmatch(r"[a-f0-9]{64}", doc["map_sha256"])):
        raise ValueError("Invalid series map digest")
    if "map" in doc and not (isinstance(doc["map"], str) and len(doc["map"]) <= 255
                             and re.fullmatch(r"[^/\\:\x00-\x1f]+\.gmap", doc["map"])):
        raise ValueError("Invalid series map basename")
    if doc["bvid"] == BVID and len(doc["parts"]) != 31:
        raise ValueError("Incomplete 31-part catalog")
    seen, routes, cids = set(), set(), set()
    for p in doc["parts"]:
        if not (isinstance(p, dict) and integer(p.get("part"), 1, 9999)
                and p.get("role") in ROLES and "route" in p
                and p.get("status", "metadata_only") in STATUS):
            raise ValueError("Invalid part fields")
        if p["part"] in seen:
            raise ValueError("Duplicate part")
        seen.add(p["part"])
        n = p["part"]
        if doc["bvid"] == BVID:
            role = "summary" if n in (1, 30) else "correction" if n == 31 else "main"
            if n > 31 or p["role"] != role:
                raise ValueError("Invalid official part role or number")
        if "cid" in p:
            cid = str(p["cid"])
            if not re.fullmatch(r"[1-9][0-9]{0,18}", cid) or cid in cids:
                raise ValueError("Invalid or duplicate cid")
            cids.add(cid)
        if "duration" in p and not integer(p["duration"], 0, 2**31-1):
            raise ValueError("Invalid part duration")
        _text(p.get("title"), "part title")
        route = p["route"]
        if route is not None:
            if (not isinstance(route, str) or not BASENAME.fullmatch(route)
                    or RESERVED.fullmatch(route) or route.lower() in routes):
                raise ValueError("Unsafe or duplicate route basename")
            routes.add(route.lower())
        elif "actual" in p or "reconciliation" in p:
            raise ValueError("Missing routes cannot claim observed points")
        if "status" in p and ((p["status"] == "learned") != (route is not None)):
            raise ValueError("Part status and route disagree")
        if "expected" in p and p["expected"] != parse_title(p["title"], p["role"]):
            raise ValueError(f"P{p['part']}: title and expected values disagree")
    return doc


def reconcile(points: list, expected: dict) -> tuple[dict, dict]:
    """Compare candidate HUD labels within kind, never by chronological index.

    IDs in confirmed_ids require explicit human linking (collection_id) AND
    reviewed=true. A matching OCR number remains a provisional candidate.
    """
    counts, observed, confirmed, unresolved = Counter(), {}, {}, []
    # A duplicate number cannot be verified until *all* conflicts are resolved.
    for p in points:
        label = p.get("collection_id", p.get("label"))
        if integer(label):
            observed.setdefault(p["kind"], Counter())[label] += 1
    for p in points:
        kind, pid = p["kind"], p["id"]
        if kind not in KINDS:
            raise ValueError("Unknown collector kind")
        counts[kind] += 1
        label = p.get("collection_id", p.get("label"))
        reason = None
        if not integer(label):
            reason = "no_number"
        else:
            counter = observed[kind]
            if label not in expected["ids"].get(kind, []):
                reason = "outside_title" if kind in expected["ids"] else "not_numbered_in_title"
            elif counter[label] > 1:
                reason = "duplicate"
            elif p.get("reviewed") is True and "collection_id" in p:
                confirmed.setdefault(kind, []).append(label)
            else:
                reason = "candidate_only"
        if reason:
            unresolved.append({"id": pid, "kind": kind, "reason": reason})
    actual = {"counts": dict(counts), "ids": {k: sorted(v) for k, v in observed.items()},
              "confirmed_ids": {k: sorted(v) for k, v in confirmed.items()},
              "reviewed_points": sum(p.get("reviewed") is True for p in points)}
    def diff(a, b):
        return {k: sorted(set(xs) - set(b.get(k, []))) for k, xs in a.items()
                if set(xs) - set(b.get(k, []))}
    wanted = expected["ids"]
    diff_report = {
        "missing": diff(wanted, observed),
        "unexpected": diff({k: v for k, v in observed.items() if k in wanted}, wanted),
        "duplicates": {k: sorted(i for i, n in v.items() if n > 1)
                       for k, v in observed.items() if max(v.values()) > 1},
        "unverified": diff(wanted, confirmed), "unresolved": unresolved,
        "count_delta": {k: counts[k] - expected["counts"][k] for k in wanted},
        "unscoped_counts": {k: n for k, n in counts.items() if k not in wanted},
    }
    return actual, diff_report
