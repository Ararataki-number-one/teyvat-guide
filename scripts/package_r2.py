#!/usr/bin/env python3
"""Deterministically archive source, a small labels-only catalog and approved synthetic route fixtures."""
from pathlib import Path
import argparse
import hashlib
import os
import sys
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

ROOT_FILES = {".gitignore", "CMakeLists.txt", "README.md", "DELIVERY_REPORT_R0.md", "DELIVERY_REPORT_R1.md", "DELIVERY_REPORT_R2.md"}
DIRS = {"core","runtime","learner","tests","scripts","docs","third_party","examples"}
EXT = {".c",".cpp",".cxx",".h",".hpp",".in",".cmake",".rc",".manifest",".ico",
       ".py",".toml",".txt",".md",".ps1",".sh",".json",".js",".mjs",".html",".css",".yml",".yaml",".tgint8",".csv"}
EXCLUDE = {"__pycache__",".git",".pytest_cache",".ruff_cache",".venv","build","out","dist","node_modules"}
FIXED = (2026,12,17,0,0,0)


def selected(path):
    if len(path.parts)==1:
        return path.name in ROOT_FILES
    if tuple(path.parts[:-1]) == ("examples", "synthetic_three_p") and path.name in {
        "series-demo.gmap", "P01.groute", "P02.groute", "P03.groute"
    }:
        return True
    if path.parts[0] not in DIRS:
        return False
    if any(x in EXCLUDE or x.endswith(".egg-info") for x in path.parts):
        return False
    return path.suffix.lower() in EXT or path.name in ("CMakeLists.txt","LICENSE","LICENSE.MIT","COPYING")


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("destination", type=Path)
    args=p.parse_args()
    src=Path(__file__).resolve().parents[1]
    dest=args.destination.resolve()
    if dest.exists():
        p.error("destination must not already exist")
    members=[]
    for f in sorted(src.rglob("*")):
        rel=f.relative_to(src)
        if not selected(rel): continue
        if f.is_symlink() or not f.is_file():
            raise SystemExit(f"not a regular source file: {rel}")
        members.append((f,rel))
    with ZipFile(dest,"x",compression=ZIP_DEFLATED,compresslevel=9) as out:
        for f,rel in members:
            entry=ZipInfo("teyvat-guide/"+rel.as_posix(),date_time=FIXED)
            entry.create_system=3
            entry.external_attr=(0o100000 | (0o755 if f.stat().st_mode & 0o111 else 0o644))<<16
            data=f.read_bytes()
            if len(data)>3*1024*1024:
                raise RuntimeError(f"unexpected source size: {rel}")
            out.writestr(entry,data,compress_type=ZIP_DEFLATED,compresslevel=9)
    with ZipFile(dest) as archived:
        bad=archived.testzip()
        if bad or len(archived.infolist())!=len(members):
            raise SystemExit(f"archive CRC or manifest error: {bad}")
        for f,p in members:
            if f.read_bytes()!=archived.read("teyvat-guide/"+p.as_posix()):
                raise SystemExit(f"source changed during archive: {p}")
    print(f"{dest.name} files={len(members)} bytes={dest.stat().st_size} sha256={hashlib.sha256(dest.read_bytes()).hexdigest()}")


if __name__=="__main__":
    main()
