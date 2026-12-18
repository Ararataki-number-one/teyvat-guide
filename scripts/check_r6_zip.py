#!/usr/bin/env python3
"""Stream every R6 ZIP member digest and verify the full or mapless package."""
from __future__ import annotations

import argparse
import hashlib
from io import BytesIO
import json
from pathlib import Path, PurePosixPath
import re
import stat
from zipfile import ZipFile
from package_r3 import BAT, DEMO, NATIVE
from package_r4 import DATA_DIR
from package_r5 import START, expected_data_sha

PREFIX = "TeyvatGuide_R6_Win64"
ATLAS = DATA_DIR + "/snezhnaya_7_0.gmap"
CHECKSUMS = "SHA256SUMS.txt"
SIX = {*NATIVE, START}
V3_ROUTE_SET_SHA = "a092fca18784f7b5e9a00c3563baf2626995063c5fa93574234d4aba366b169c"


def manifest_path(name: str) -> str:
    return PREFIX + "/" + name


def audit_archive(path: Path, *, full: bool) -> dict:
    with ZipFile(path) as z:
        checksums = {}
        names = set()
        for info in z.infolist():
            name = info.filename
            rel = PurePosixPath(name)
            if (name.casefold() in names or name != str(rel) or "\\" in name or ":" in name
                or not name.startswith(PREFIX+"/") or ".." in rel.parts or info.is_dir()
                or stat.S_ISLNK(info.external_attr >> 16)):
                raise ValueError("Unsafe or duplicate Windows member: "+name)
            names.add(name.casefold())
        for line in z.read(manifest_path(CHECKSUMS)).decode().splitlines():
            digest,key = line.split("  ",1)
            if key in checksums or not re.fullmatch("[0-9a-f]{64}",digest):
                raise ValueError("Invalid digest list")
            checksums[key] = digest
        if {manifest_path(x) for x in checksums}|{manifest_path(CHECKSUMS)} != set(z.namelist()):
            raise ValueError("Checksum manifest differs from ZIP")
        for name,digest in checksums.items():
            with z.open(manifest_path(name)) as stream:
                if hashlib.file_digest(stream,"sha256").hexdigest() != digest:
                    raise ValueError("CRC/digest mismatch: "+name)
        doc = json.loads(z.read(manifest_path(DATA_DIR+"/series.json")))
        proof = json.loads(z.read(manifest_path("R6_CONTENTS.json")))
        if (doc.get("bvid") != "BV1BMgj6MEz4" or doc.get("map") != Path(ATLAS).name
            or doc.get("map_sha256") != expected_data_sha or proof.get("map_sha256") != expected_data_sha
            or proof.get("route_release") != "V3" or proof.get("atlas_for_mapless_release") != ATLAS
            or doc.get("default_scale") != 1.43 or doc.get("review_status") != "anchor_verified_v3"
            or doc.get("evidence") != "v3_supplied_video_routes_anchor_checked"
            or doc.get("auto_mark_allowed") is not True or doc.get("auto_mark_requires_opt_in") is not True):
            raise ValueError("Wrong V3 metadata")
        rows = {x["part"]:x for x in doc["parts"]}
        want = set(range(2,30))
        if set(rows)!=set(range(1,32)) or len(doc["parts"])!=31 or {
            n for n,x in rows.items() if x.get("route") and x.get("role")=="main"}!=want:
            raise ValueError("Incomplete V3 manifest")
        routes = {DATA_DIR+f"/P{n:02}.groute" for n in want}
        for n in want:
            if rows[n]["route"] != f"P{n:02}.groute":
                raise ValueError("Noncanonical V3 path")
        # Match the native guide's ordered manifest identity; the archive digests
        # above independently cover the image payload in each route as well.
        keys = hashlib.sha256()
        for name in sorted(routes):
            with ZipFile(BytesIO(z.read(manifest_path(name)))) as route:
                keys.update(hashlib.sha256(route.read("route.json")).hexdigest().encode("ascii"))
        if keys.hexdigest() != V3_ROUTE_SET_SHA:
            raise ValueError("Unexpected V3 route identity")
        should_be_data = routes | {DATA_DIR+"/series.json"} | ({ATLAS} if full else set())
        if {n for n in checksums if n.startswith(DATA_DIR+"/")} != should_be_data:
            raise ValueError("Real V3 payload roster is incorrect")
        if full and checksums[ATLAS] != expected_data_sha:
            raise ValueError("Atlas SHA-256 mismatch")
        required = SIX | set(BAT) | {"launcher.py","launcher_tk.py","快速上手指南.md","DELIVERY_REPORT_R6.md",
            "learner/player.py","learner/player_ui/index.html","learner/groute_learner/reviewer.html",
            "runtime-python/python.exe","runtime-python/pythonw.exe","runtime-python/python311.dll",
            "runtime-python/DLLs/_tkinter.pyd","runtime-python/tcl/tcl8.6/init.tcl",
            "runtime-python/tcl/tk8.6/tk.tcl","runtime-python/Lib/site-packages/numpy/__init__.py",
            "runtime-python/Lib/site-packages/PIL/__init__.py","runtime-python/RUNTIME_PROVENANCE.json"}
        required |= {"demo/"+x for x in DEMO}
        if not required <= checksums.keys():
            raise ValueError("Missing portable members: "+str(sorted(required-checksums.keys())))
        for name in SIX:
            with z.open(manifest_path(name)) as stream:
                if stream.read(2)!=b"MZ":
                    raise ValueError("Not a Windows PE: "+name)
        return {"passed":True,"file":path.name,"members":len(names),"main_routes":len(want),
            "collection_points":proof["collection_points"],"map_included":full,
            "map_sha256":expected_data_sha,"checksums":checksums}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive",type=Path)
    group=p.add_mutually_exclusive_group(required=True)
    group.add_argument("--full",action="store_true")
    group.add_argument("--mapless",action="store_true")
    p.add_argument("--compare-full",type=Path)
    a=p.parse_args()
    if a.compare_full and not a.mapless:
        p.error("--compare-full is meaningful only with --mapless")
    result = audit_archive(a.archive,full=a.full)
    checksums = result.pop("checksums")
    if a.compare_full:
        base = audit_archive(a.compare_full,full=True)["checksums"]
        only = set(base) - set(checksums)
        if only != {ATLAS} or {k:v for k,v in base.items() if k!=ATLAS}!=checksums:
            raise ValueError("Mapless ZIP differs by more than removing the known atlas")
        result["only_removed_payload_member"] = ATLAS
    print(json.dumps(result,ensure_ascii=False,indent=2))


if __name__=="__main__":
    main()
