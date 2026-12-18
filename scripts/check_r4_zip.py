#!/usr/bin/env python3
"""Audit delivered archive layout, hashes, and honest route availability."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
from zipfile import ZipFile

import check_portable_zip as r3
from package_r4 import BASE, DATA_DIR, MAINS, OFFICIAL_BV


def verify(path: Path) -> dict:
    root = BASE+"/"
    with ZipFile(path) as z:
        names = z.namelist()
        folded = {n.casefold() for n in names}
        if len(folded)!=len(names):
            raise ValueError("Windows path alias in bundle")
        for n in names:
            if not n.startswith(root) or ".." in PurePosixPath(n).parts or "\\" in n:
                raise ValueError("Unsafe archive path")
        members={n[len(root):] for n in names}
        required=(set(r3.REQUIRED)-{"DELIVERY_REPORT_R3.md"}) | {
            "打开荒泷派宝箱助手.exe","launcher_tk.py","DELIVERY_REPORT_R4.md","R4_CONTENTS.json","learner/player.py"}
        if not required<=members or not any(n.startswith("learner/player_ui/") for n in members):
            raise ValueError("Incomplete package: "+", ".join(sorted(required-members)))
        for title in ("启动荒泷派宝箱助手.bat","一键体验演示模式.bat"):
            s=z.read(root+title).decode("utf-8-sig")
            if re.search(r"\b(curl|winget|netsh|schtasks|Invoke-WebRequest)\b",s,re.I):
                raise ValueError("The portable starter attempts an install or configuration change")
        manifest={}
        for line in z.read(root+"SHA256SUMS.txt").decode().splitlines():
            digest,name=line.split("  ",1)
            if not re.fullmatch("[a-f0-9]{64}",digest) or name in manifest:
                raise ValueError("Bad package checksum manifest")
            manifest[name]=digest
        if set(manifest)!=members-{"SHA256SUMS.txt"}:
            raise ValueError("Checksum coverage mismatch")
        for name,digest in manifest.items():
            with z.open(root+name) as file:
                if hashlib.file_digest(file,"sha256").hexdigest()!=digest:
                    raise ValueError("Checksum mismatch: "+name)
        official=json.loads(z.read(root+"docs/catalog/BV1BMgj6MEz4.series.json"))
        demo=json.loads(z.read(root+"demo/series.json"))
        if (official["bvid"]!=OFFICIAL_BV or len(official["parts"])!=31
                or any(p["route"] for p in official["parts"])
                or demo["bvid"]==OFFICIAL_BV or sum(bool(p["route"]) for p in demo["parts"])!=3):
            raise ValueError("Metadata/demo identity or count error")
        claims=json.loads(z.read(root+"R4_CONTENTS.json"))
        present={n for n in members if n.startswith(DATA_DIR+"/")}
        if present:
            bundled=json.loads(z.read(root+DATA_DIR+"/series.json"))
            if bundled["bvid"]!=OFFICIAL_BV or not MAINS.issubset({p["part"] for p in bundled["parts"] if p["route"]}):
                raise ValueError("Incomplete live route manifest")
            expected={DATA_DIR+"/"+n for n in [bundled.get("map","snezhnaya_7_0.gmap"),"series.json"]
                      +[p["route"] for p in bundled["parts"] if p["route"]]}
            if present!=expected or not claims.get("real_data_included") or claims["main_routes"]!=28:
                raise ValueError("Live archive and claims disagree")
        elif claims.get("real_data_included") or claims["main_routes"]!=0:
            raise ValueError("Metadata-only package advertises live routes")
    return {"archive":path.name,"members":len(names),"digests_verified":len(manifest),"win_gui_launcher":True,
            "archive_bytes":path.stat().st_size,"real_catalog":31,"demo_routes":3,
            "bundled_real_main_routes":claims["main_routes"]}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive",type=Path)
    a=parser.parse_args()
    print(json.dumps(verify(a.archive),indent=2))

if __name__=="__main__":
    main()
