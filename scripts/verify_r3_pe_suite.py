#!/usr/bin/env python3
"""Inspect the five native cross-built PE artifacts independently of Python/Tk."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess

OBJECTS={
  "TeyvatGuide.exe": ("GUI",("TeyvatGuide.exe",)),
  "gtrack_core.dll": ("DLL",("gtrack_core.dll",)),
  "gmap_build.exe": ("CUI",("gmap_build.exe","gmap-build.exe")),
  "groute_check.exe": ("CUI",("groute_check.exe","groute-check.exe")),
  "series_check.exe": ("CUI",("series_check.exe","tg-series-check.exe","series-check.exe")),
}
OS_DLLS=set("""
advapi32.dll bcrypt.dll comctl32.dll combase.dll comdlg32.dll crypt32.dll
d2d1.dll d3d11.dll dcomp.dll dwmapi.dll dwrite.dll dxgi.dll
gdi32.dll kernel32.dll msvcrt.dll ntdll.dll ole32.dll oleaut32.dll
psapi.dll runtimeobject.dll shell32.dll shlwapi.dll ucrtbase.dll user32.dll
version.dll windowscodecs.dll winmm.dll winspool.drv winsqlite3.dll ws2_32.dll
""".split())


def platform_dll(name):
    n=name.casefold()
    return n in OS_DLLS or bool(re.fullmatch(r"(?:api|ext)-ms-win-[a-z0-9-]+\.dll",n))


def verify_one(name,subsystem,path,objdump):
    txt=subprocess.run([objdump,"-f","-p",str(path)],capture_output=True,
                       text=True,check=True,timeout=30).stdout
    imports=sorted(set(re.findall(r"DLL Name:\s+(\S+)",txt)),key=str.casefold)
    actual_kind=("DLL" if re.search(r"^\s*DLL\s*$",txt,re.M) else
                 "GUI" if re.search(r"^Subsystem\s+0*2\s+\(Windows GUI\)",txt,re.M) else
                 "CUI" if re.search(r"^Subsystem\s+0*3\s+\(Windows CUI\)",txt,re.M) else "Unknown")
    x64="file format pei-x86-64" in txt and "PE32+" in txt
    bad=[n for n in imports if not platform_dll(n)]
    public=all(re.search(r"\b"+sym+r"\b",txt) for sym in
               ("gt_abi_version","gt_open","gt_track","gt_view_yaw")) if name=="gtrack_core.dll" else None
    return {"name":name,"compiled_as":path.name,"kind":actual_kind,"expected_kind":subsystem,
            "x64_pe32_plus":x64,"direct_imports":imports,"unexpected_imports":bad,
            "abi_exports":public,"size_bytes":path.stat().st_size,
            "sha256":hashlib.sha256(path.read_bytes()).hexdigest(),
            "passed":bool(x64 and imports and not bad and actual_kind==subsystem and public is not False)}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin",type=Path,required=True)
    parser.add_argument("--objdump",default="x86_64-w64-mingw32-objdump")
    parser.add_argument("--json",type=Path)
    args=parser.parse_args()
    rows=[]
    for name,(kind,aliases) in OBJECTS.items():
        path=next((args.bin/n for n in aliases if (args.bin/n).is_file()),None)
        if path is None:
            raise FileNotFoundError(name)
        rows.append(verify_one(name,kind,path,args.objdump))
    content=json.dumps({"native_suite":rows,"passed":all(r["passed"] for r in rows)},indent=2)+"\n"
    if args.json: args.json.write_text(content,encoding="utf-8")
    print(content,end="")
    return int(not all(r["passed"] for r in rows))


if __name__=="__main__":
    raise SystemExit(main())
