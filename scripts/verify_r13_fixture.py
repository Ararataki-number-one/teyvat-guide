#!/usr/bin/env python3
"""Independent geometry/inventory audit of the exact R13 JSON attachment; no network."""
from argparse import ArgumentParser
from collections import Counter, defaultdict
from hashlib import sha256
from itertools import pairwise
import json
from math import hypot
from pathlib import Path

def audit(root):
    meta = json.loads((root/"series.json").read_text(encoding="utf-8"))
    atlas = meta["map_sha256"]
    assert len(atlas) == 64
    footprint = []
    counts = Counter()
    raw_m = kept_m = 0.0
    ignored = []
    def scope(p):
        return (p["layer"], p.get("realm","normal"), p.get("realm_index",0))
    def dist(p,q):
        return hypot(p["x"]-q["x"],p["y"]-q["y"])/2.0
    digests = {}
    for part in range(2,30):
        src = root/"routes"/f"p{part:02}_route.json"
        b = src.read_bytes()
        digests[src.name] = sha256(b).hexdigest()
        r = json.loads(b)
        assert r["map_sha256"] == atlas and r["pixels_per_meter"] == 2.0
        assert r["series"] == {"bvid": "BV1BMgj6MEz4", "part": part}
        for f in ("waypoints","teleports","points"):
            counts[f] += len(r.get(f, []))
            assert all(0 <= z["x"] < 7936 and 0 <= z["y"] < 4864 for z in r.get(f, []))
        wp = r["waypoints"]
        for a,b in pairwise(wp):
            if (a["segment"],scope(a)) != (b["segment"],scope(b)):
                continue
            mm = dist(a,b)
            raw_m += mm
            if mm > 80:
                ignored.append({"part":part,"segment":a["segment"],"meters":mm})
                continue
            kept_m += mm
            counts["eligible_forward"] += 1
        for a in r.get("teleports",[]):
            if any(a["segment"]==p["segment"] and scope(a)==scope(p) and dist(a,p)<=60 for p in wp):
                counts["eligible_anchor_proximity"] += 1
        footprint.extend((part,p) for p in wp)
    bins = defaultdict(list)
    for part,p in footprint:
        x,y=int(p["x"]//36),int(p["y"]//36)
        for dy in range(-1,2):
            for dx in range(-1,2):
                for oth,q in bins[(scope(p),x+dx,y+dy)]:
                    if (part,p["segment"])!=(oth,q["segment"]) and dist(p,q)<=18:
                        counts["cross_part_pairs" if part!=oth else "cross_segment_same_part_pairs"] += 1
                        if dist(p,q)==0:
                            counts["coincident_pairs"] += 1
        bins[(scope(p),x,y)].append((part,p))
    anchors = json.loads((root/"official_teleports.json").read_text(encoding="utf-8"))
    pins = json.loads((root/"official_collectibles.json").read_text(encoding="utf-8"))
    assert atlas == anchors["map_sha256"] == pins["map_sha256"]
    return {
        "atlas_sha256": atlas, "real_parts": len(digests),
        **counts, "raw_contiguous_m": raw_m, "kept_contiguous_m": kept_m,
        "excluded_long_recorded_pairs": ignored,
        "official_pins": len(pins["pins"]), "official_anchors": len(anchors["teleports"]),
        "scope": "Nearby junction counts are proximity candidates, not traversal evidence.",
        "metadata_sha256_by_part": digests,
    }

if __name__ == "__main__":
    ap=ArgumentParser(description=__doc__)
    ap.add_argument("root",type=Path)
    ap.add_argument("--out",type=Path)
    args=ap.parse_args()
    results=audit(args.root)
    output=json.dumps(results,ensure_ascii=False,indent=2)+"\n"
    if args.out: args.out.write_text(output,encoding="utf-8")
    print(output,end="")
