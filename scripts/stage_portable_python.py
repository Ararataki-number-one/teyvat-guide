#!/usr/bin/env python3
"""Stage a verified, relocatable Win64 CPython + optional offline learner wheels.

This script never downloads. Use the pinned upstream release and SHA-256
metadata in the release notices. It preserves licenses and Tk runtime files.
"""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import stat
import tarfile
import tempfile
import zipfile

PY_ASSET="cpython-3.11.18+20261215-x86_64-pc-windows-msvc-install_only_stripped.tar.gz"
PY_SHA="6d08094757f2f7a0dc7bd6f64bdbd4cab2210c4ba203344cd496b1d506c0379e"
BASE="https://github.com/astral-sh/python-build-standalone/releases/tag/20261215"
WHEELS={"numpy-2.2.6-cp311-cp311-win_amd64.whl","pillow-11.3.0-cp311-cp311-win_amd64.whl"}


def digest(p):
    h=hashlib.sha256()
    with p.open("rb") as f:
        while data:=f.read(1024*1024):
            h.update(data)
    return h.hexdigest()


def valid_name(value):
    p=PurePosixPath(value)
    if not p.parts or p.is_absolute() or ".." in p.parts or any("\\" in k or ":" in k for k in p.parts):
        raise ValueError("Archive member is not a safe relative path")
    return p


def copywheel(source, root):
    site=root/"Lib"/"site-packages"
    with zipfile.ZipFile(source) as arc:
        if arc.testzip() is not None:
            raise ValueError(f"Wrong wheel CRC: {source.name}")
        for item in arc.infolist():
            path=valid_name(item.filename)
            mode=(item.external_attr>>16)&0o170000
            if mode==stat.S_IFLNK:
                raise ValueError("Symlinks are not accepted in wheels")
            if item.is_dir():
                continue
            parts=path.parts
            dest=site
            if parts[0].endswith(".data"):
                if len(parts)<3:
                    raise ValueError("Invalid wheel metadata layout")
                dest={"purelib":site,"platlib":site,"scripts":root/"Scripts",
                      "headers":root/"include","data":root}.get(parts[1])
                if dest is None:
                    raise ValueError("Unrecognized wheel .data scheme")
                parts=parts[2:]
            output=dest.joinpath(*parts)
            output.parent.mkdir(parents=True,exist_ok=True)
            with arc.open(item) as a, output.open("xb") as b:
                shutil.copyfileobj(a,b)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--python-tar",required=True,type=Path)
    p.add_argument("--wheels",required=True,type=Path)
    p.add_argument("--verified-wheel-index",required=True,type=Path)
    p.add_argument("--output",required=True,type=Path)
    a=p.parse_args()
    if a.output.exists():
        p.error("output directory already exists")
    if digest(a.python_tar)!=PY_SHA:
        p.error("CPython runtime does not match pinned upstream asset")
    rows=json.loads(a.verified_wheel_index.read_text(encoding="utf-8"))
    if set(rows)!=WHEELS:
        p.error("both pinned Windows cp311 wheels required")
    a.output.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=a.output.parent) as t:
        scratch=Path(t)
        files=set()
        with tarfile.open(a.python_tar) as arc:
            for item in arc:
                if not (item.isfile() or item.isdir()):
                    raise ValueError("Unexpected archive type")
                path=valid_name(item.name)
                if path.parts[0]!="python":
                    raise ValueError("Unexpected Python archive top-level directory")
                key=str(path).casefold()
                if item.isfile() and key in files:
                    raise ValueError("Windows path collision in runtime asset")
                if item.isfile():
                    files.add(key)
                arc.extract(item,scratch,filter="data")
        root=scratch/"python"
        for key in ("include","libs","Lib/test","Lib/idlelib/idle_test","Lib/tkinter/test","Lib/turtledemo"):
            target=root/key
            if target.is_dir():
                shutil.rmtree(target)
        for pth in root.rglob("*.lib"):
            pth.unlink()
        for name in sorted(rows):
            f=a.wheels/name
            if digest(f)!=rows[name]["sha256"]:
                raise ValueError(f"Wheel differs from published hash: {name}")
            copywheel(f,root)
        needed=("python.exe","pythonw.exe","python311.dll","DLLs/_tkinter.pyd",
                "DLLs/tk86t.dll","DLLs/tcl86t.dll","tcl/tcl8.6/init.tcl","tcl/tk8.6/tk.tcl",
                "LICENSE.txt","Lib/tkinter/__init__.py",
                "Lib/site-packages/numpy/__init__.py","Lib/site-packages/PIL/__init__.py")
        if not all((root/x).is_file() for x in needed):
            raise RuntimeError("Portable runtime, Tcl/Tk or learner dependencies incomplete")
        (root/"RUNTIME_PROVENANCE.json").write_text(json.dumps(
            {"runtime":{"filename":PY_ASSET,"sha256":PY_SHA,"release":BASE},"wheels":rows,
             "note":"Only developer headers/import libs and standard-library test/demo directories pruned."},
            indent=2)+"\n",encoding="utf-8")
        # Same filesystem.
        root.rename(a.output)


if __name__=="__main__":
    main()
