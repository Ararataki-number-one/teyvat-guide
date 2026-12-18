#!/usr/bin/env python3
"""Inspect a cross-compiled PE without running it. Not a driver/OS smoke test."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess

# System libraries linked by the Windows target. Concretely verify this
# reviewed import set, rather than assuming -static was sufficient.
PLATFORM = {"advapi32.dll", "bcrypt.dll", "combase.dll", "comdlg32.dll",
            "d2d1.dll", "d3d11.dll", "dcomp.dll", "dwmapi.dll", "dwrite.dll",
            "dxgi.dll", "gdi32.dll", "kernel32.dll", "msvcrt.dll", "ole32.dll",
            "oleaut32.dll", "shell32.dll", "shlwapi.dll", "user32.dll",
            "windowscodecs.dll", "runtimeobject.dll", "ucrtbase.dll",
            "api-ms-win-core-winrt-l1-1-0.dll", "api-ms-win-core-winrt-string-l1-1-0.dll"}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("exe", type=Path)
    p.add_argument("--objdump", default="x86_64-w64-mingw32-objdump")
    p.add_argument("--json", type=Path)
    a = p.parse_args()
    txt = subprocess.run([a.objdump, "-f", "-p", str(a.exe)], check=True,
                         text=True, stdout=subprocess.PIPE).stdout
    names = sorted(set(re.findall(r"DLL Name:\s+(\S+)", txt)), key=str.casefold)
    unknown = sorted(set(n.lower() for n in names) - PLATFORM)
    x64 = "file format pei-x86-64" in txt and "PE32+" in txt
    gui = bool(re.search(r"^Subsystem\s+0*2\s+\(Windows GUI\)", txt, re.M))
    data = {"x64": x64, "gui": gui, "size_bytes": a.exe.stat().st_size,
            "imports": names, "unreviewed_imports": unknown,
            "sha256": hashlib.sha256(a.exe.read_bytes()).hexdigest()}
    as_json = json.dumps(data,indent=2) + "\n"
    if a.json: a.json.write_text(as_json,encoding="utf-8")
    print(as_json,end="")
    return 0 if x64 and gui and names and not unknown else 1


if __name__ == "__main__":
    raise SystemExit(main())
