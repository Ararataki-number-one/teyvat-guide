#!/usr/bin/env python3
"""Create the tested V3 release data folder from already extracted inputs."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import sys
import tempfile
from zipfile import ZipFile

from check_r6_zip import ATLAS, V3_ROUTE_SET_SHA
from package_r5 import expected_data_sha

ROOT=Path(__file__).resolve().parents[1]


def strict_file(path: Path) -> Path:
    if path.is_symlink() or not path.is_file():
        raise ValueError("Expected a regular input file: "+path.name)
    return path


def stage(routes: Path, atlas: Path, target: Path) -> float:
    if target.exists() or target.is_symlink():
        raise FileExistsError(target)
    sys.path.insert(0,str(ROOT))
    from learner.groute_learner.series_catalog import validate_manifest
    sha=hashlib.sha256()
    manifest=validate_manifest(json.loads(strict_file(routes/"series.json").read_text(encoding="utf-8-sig")))
    if (manifest["bvid"]!="BV1BMgj6MEz4" or manifest.get("map")!=Path(ATLAS).name or
        manifest.get("map_sha256")!=expected_data_sha or manifest.get("default_scale")!=1.43):
        raise ValueError("Not the V3 map and catalog for BV1BMgj6MEz4")
    with strict_file(atlas).open("rb") as f:
        if hashlib.file_digest(f,"sha256").hexdigest()!=expected_data_sha:
            raise ValueError("Unexpected atlas SHA-256")
    parts={x["part"]:x for x in manifest["parts"] if x["role"]=="main"}
    if set(parts)!=set(range(2,30)):
        raise ValueError("Exactly P02–P29 are required")
    anchor=None
    files=[]
    for n,x in sorted(parts.items()):
        name=f"P{n:02}.groute"
        if x.get("route")!=name:
            raise ValueError("Not the supplied V3 route naming: "+name)
        path=strict_file(routes/name)
        with ZipFile(path) as z:
            raw=z.read("route.json")
            sha.update(hashlib.sha256(raw).hexdigest().encode("ascii"))
            if n==2:
                r=json.loads(raw)
                w=r["waypoints"]
                a=max((p for p in w if p["t"]<=75),key=lambda p:p["t"])
                b=min((p for p in w if p["t"]>=75),key=lambda p:p["t"])
                if not (a["layer"]==b["layer"] and a["segment"]==b["segment"]):
                    raise ValueError("P02 anchor crosses segment or map layer")
                u=0 if b["t"]==a["t"] else (75-a["t"])/(b["t"]-a["t"])
                anchor=math.dist(tuple(a[k]+u*(b[k]-a[k]) for k in ("x","y")),(503,4466))
                if anchor>=5 or any(p.get("thumbnail") and p["t"]<=32 for p in r["points"]):
                    raise ValueError("P02 anchor or early-thumbnail regression")
        files.append(path)
    if anchor is None or sha.hexdigest()!=V3_ROUTE_SET_SHA:
        raise ValueError("Ordered route manifest identity differs from released V3")
    manifest.update(evidence="v3_supplied_video_routes_anchor_checked",
                    review_status="anchor_verified_v3",auto_mark_allowed=True,
                    auto_mark_requires_opt_in=True)
    target.parent.mkdir(parents=True,exist_ok=True)
    # Final same-directory rename exposes only a full set. Caller controls data rights.
    with tempfile.TemporaryDirectory(prefix=".r6-data-",dir=target.parent) as root:
        work=Path(root)/"payload"
        work.mkdir()
        shutil.copyfile(atlas, work/Path(ATLAS).name)
        for file in files:
            shutil.copyfile(file,work/file.name)
        (work/"series.json").write_text(json.dumps(manifest,ensure_ascii=False,indent=2)+"\n",encoding="utf-8")
        work.rename(target)
    return anchor


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for key in ("routes","atlas","out"):
        p.add_argument("--"+key,type=Path,required=True)
    a=p.parse_args()
    e=stage(a.routes,a.atlas,a.out)
    print(f"V3 release staged: 28 parts; P02 @75s same-segment interpolation error={e:.6f}px")


if __name__=="__main__":
    main()
