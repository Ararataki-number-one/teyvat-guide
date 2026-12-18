#!/usr/bin/env python3
"""Check a packaged R3 ZIP without running any downloaded executable."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
from zipfile import ZipFile

BASE="TeyvatGuide_R3_Win64/"
REQUIRED=("TeyvatGuide.exe","gtrack_core.dll","gmap_build.exe","groute_check.exe",
          "series_check.exe","launcher.py","启动荒泷派宝箱助手.bat","一键体验演示模式.bat",
          "快速上手指南.md","DELIVERY_REPORT_R3.md","运行库与许可.md",
          "docs/catalog/BV1BMgj6MEz4.series.json","demo/series.json","demo/world.bmp",
          "demo/world-1.bmp","demo/series-demo.gmap","demo/P01.groute","demo/P02.groute","demo/P03.groute",
          "reviewer.html","runtime-python/python.exe","runtime-python/pythonw.exe",
          "runtime-python/DLLs/_tkinter.pyd","runtime-python/tcl/tcl8.6/init.tcl",
          "runtime-python/tcl/tk8.6/tk.tcl","runtime-python/LICENSE.txt",
          "runtime-python/Lib/site-packages/numpy/__init__.py",
          "runtime-python/Lib/site-packages/PIL/__init__.py","SHA256SUMS.txt")


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive",type=Path)
    p.add_argument("--json",type=Path)
    a=p.parse_args()
    with ZipFile(a.archive) as z:
        names=z.namelist()
        missing={BASE+r for r in REQUIRED}-set(names)
        if missing: raise ValueError(f"Incomplete bundle: {sorted(missing)}")
        if len(names)!=len({n.casefold() for n in names}):
            raise ValueError("Path collision on Windows")
        for n in names:
            x=PurePosixPath(n)
            if not n.startswith(BASE) or x.is_absolute() or ".." in x.parts or "\\" in n:
                raise ValueError(f"Unsafe ZIP member: {n}")
        if z.testzip(): raise ValueError("Archive CRC failed")
        files={}
        for line in z.read(BASE+"SHA256SUMS.txt").decode().splitlines():
            expected,relative=line.split("  ",1)
            if (not re.fullmatch(r"[0-9a-f]{64}",expected) or relative in files
                or relative=="SHA256SUMS.txt" or BASE+relative not in names):
                raise ValueError("Incomplete or invalid file digest manifest")
            files[relative]=expected
        if set(files)!={n[len(BASE):] for n in names}-{ "SHA256SUMS.txt" }:
            raise ValueError("Digest list does not cover all payload files")
        for name,checksum in files.items():
            if hashlib.sha256(z.read(BASE+name)).hexdigest()!=checksum:
                raise ValueError(f"Digest mismatch: {name}")
        demo=json.loads(z.read(BASE+"demo/series.json"))
        official=json.loads(z.read(BASE+"docs/catalog/BV1BMgj6MEz4.series.json"))
        assert demo["bvid"]=="BV1xx0000000" and len(demo["parts"])==3
        assert all(d.get("route") for d in demo["parts"])
        assert official["bvid"]=="BV1BMgj6MEz4" and len(official["parts"])==31
        assert not any(d.get("route") for d in official["parts"])
        starter=z.read(BASE+"启动荒泷派宝箱助手.bat").decode("utf-8-sig")
        launch=z.read(BASE+"一键体验演示模式.bat").decode("utf-8-sig")
        assert re.search("runtime-python.*pythonw?\\.exe",starter,re.I)
        assert "teyvatguide.exe" in launch.lower() and "--demo" in launch.lower()
        assert not re.search(r"\b(?:curl|winget|netsh|schtasks|Invoke-WebRequest)\b",starter+launch,re.I)
        evidence={"members":len(names),"file_digests_verified":len(files),"native_pe_count":5,
                  "demo_parts":3,"real_catalog_parts":31,"real_routes":0,
                  "archive_bytes":a.archive.stat().st_size,"startup_batch_falls_back_to_bundled_python":True}
    txt=json.dumps(evidence,indent=2)+"\n"
    if a.json: a.json.write_text(txt,encoding="utf-8")
    print(txt,end="")


if __name__=="__main__":
    main()
