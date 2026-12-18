#!/usr/bin/env python3
"""Build reproducible R3 source / Win64 portable ZIPs from verified inputs."""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import stat
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

ROOT=Path(__file__).resolve().parents[1]
STAMP=(2026,12,17,0,0,0)
DEMO={"series.json","P01.groute","P02.groute","P03.groute","series-demo.gmap",
      "world.bmp","world-1.bmp","review.html"}
BAT=("启动荒泷派宝箱助手.bat","一键体验演示模式.bat")
STARTER=("launcher.py",*BAT,"快速上手指南.md","README.md","DELIVERY_REPORT_R3.md")
ROOT_FILES={".gitignore","CMakeLists.txt","README.md","DELIVERY_REPORT_R0.md",
            "DELIVERY_REPORT_R1.md","DELIVERY_REPORT_R2.md","DELIVERY_REPORT_R3.md",
            "快速上手指南.md","运行库与许可.md","launcher.py",*BAT}
DIRS={"core","runtime","learner","tests","scripts","docs","third_party","examples"}
SUFFIX={".c",".cpp",".cxx",".h",".hpp",".cmake",".in",".rc",".manifest",".ico",".py",
        ".md",".txt",".toml",".ps1",".sh",".json",".js",".mjs",".html",".css",".yml",
        ".yaml",".tgint8",".csv",".bat"}
SKIP={"__pycache__",".git",".pytest_cache",".venv","node_modules","dist","out","build"}
NATIVE={"TeyvatGuide.exe":("TeyvatGuide.exe",),
        "gtrack_core.dll":("gtrack_core.dll",),
        "gmap_build.exe":("gmap-build.exe","gmap_build.exe"),
        "groute_check.exe":("groute-check.exe","groute_check.exe"),
        "series_check.exe":("tg-series-check.exe","series-check.exe","series_check.exe")}


def sum256(p):
    if isinstance(p,bytes):
        return hashlib.sha256(p).hexdigest()
    h=hashlib.sha256()
    with p.open('rb') as f:
        while content:=f.read(1024*1024):
            h.update(content)
    return h.hexdigest()


def regular(base, p):
    return (p.is_file() and not p.is_symlink() and p.resolve().is_relative_to(base.resolve()))


def candidates(base):
    for p in sorted(base.rglob("*")):
        rel=p.relative_to(base)
        if any(x in SKIP or x.startswith("build-") or x.endswith(".egg-info") for x in rel.parts):
            continue
        if p.is_symlink():
            raise ValueError(f"Unexpected symbolic link in {base.name}: {rel}")
        if p.is_file():
            yield rel.as_posix(),p


def source_files(root):
    out={}
    for key,p in candidates(root):
        rel=PurePosixPath(key)
        if len(rel.parts)==1:
            if rel.name in ROOT_FILES: out[key]=p
        elif rel.parts[0] in DIRS:
            if (rel.suffix.lower() in SUFFIX or rel.name.startswith("LICENSE")
                or rel.name in ("COPYING","CMakeLists.txt")
                or (str(rel.parent)=="examples/synthetic_three_p"
                    and rel.name in DEMO-{"world.bmp","world-1.bmp"})):
                if p.stat().st_size>6*1024*1024:
                    raise ValueError(f"Unexpected oversized source fixture: {key}")
                out[key]=p
    if not set(STARTER).issubset(out):
        raise ValueError("Missing one or more required launcher/guide/report source files")
    return out


def portable_files(root,build,demo,cpython,notice):
    if not all(x is not None for x in (build,demo,cpython,notice)):
        raise ValueError("Portable packaging needs --bin, --demo, --runtime-python, --notice")
    out={}
    for dest,variants in NATIVE.items():
        source=next((build/name for name in variants if regular(build,build/name)),None)
        if source is None:
            raise ValueError(f"Missing compiled PE: {dest}")
        if source.open("rb").read(2)!=b"MZ":
            raise ValueError(f"Not a PE: {dest}")
        out[dest]=source
    for k in STARTER:
        p=root/k
        if not regular(root,p):
            raise ValueError(f"Missing package member: {k}")
        out[k]=p
    for k in DEMO:
        p=demo/k
        if not regular(demo,p): raise ValueError(f"Missing demo member: {k}")
        out["demo/"+k]=p
    for k in ("docs/catalog/BV1BMgj6MEz4.series.json","learner/groute_learner/reviewer.html"):
        p=root/k
        if not regular(root,p): raise ValueError(f"Missing metadata or viewer: {k}")
        out[k]=p
    out["reviewer.html"]=root/"learner/groute_learner/reviewer.html"
    for k,p in candidates(root/"learner"):
        if k.startswith("tests/"):
            continue
        if PurePosixPath(k).suffix.lower() in SUFFIX:
            out["learner/"+k]=p
    for k,p in candidates(cpython):
        if PurePosixPath(k).suffix.lower() in (".pdb",".lib",".obj",".o",".pyc"):
            continue
        out["runtime-python/"+k]=p
    if not {"runtime-python/python.exe","runtime-python/pythonw.exe",
            "runtime-python/DLLs/_tkinter.pyd","runtime-python/tcl/tcl8.6/init.tcl",
            "runtime-python/tcl/tk8.6/tk.tcl","runtime-python/RUNTIME_PROVENANCE.json"}.issubset(out):
        raise ValueError("Missing portable Python/Tk files")
    out["运行库与许可.md"]=notice
    return out


def write(out,prefix,entries):
    if out.exists():
        raise FileExistsError(out)
    out.parent.mkdir(parents=True,exist_ok=True)
    manifest=[]
    folded=set()
    for k,p in sorted(entries.items()):
        path=PurePosixPath(k)
        if path.is_absolute() or ".." in path.parts or len(k)>218 or k.casefold() in folded:
            raise ValueError(f"Portable path conflict: {k}")
        folded.add(k.casefold())
        manifest.append(f"{sum256(p)}  {k}")
    entries={**entries,"SHA256SUMS.txt":("\n".join(manifest)+"\n").encode("utf-8")}
    with ZipFile(out,"x",compression=ZIP_DEFLATED,compresslevel=9) as z:
        for k,p in sorted(entries.items()):
            name=prefix+"/"+k
            info=ZipInfo(name,date_time=STAMP)
            exe=not isinstance(p,bytes) and bool(p.stat().st_mode & stat.S_IXUSR)
            info.create_system=3
            info.external_attr=(0o100000 | (0o755 if exe else 0o644))<<16
            data=p if isinstance(p,bytes) else p.read_bytes()
            z.writestr(info,data,compress_type=ZIP_DEFLATED,compresslevel=9)
    with ZipFile(out) as z:
        if len(z.infolist())!=len(entries) or z.testzip():
            raise RuntimeError("Invalid ZIP")
        for k,p in entries.items():
            if sum256(z.read(prefix+"/"+k))!=sum256(p):
                raise RuntimeError(f"Archive content mismatch: {k}")
    print(f"{out.name} files={len(entries)} bytes={out.stat().st_size} sha256={sum256(out)}")


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("kind",choices=("source","portable"))
    p.add_argument("destination",type=Path)
    p.add_argument("--repo",type=Path,default=ROOT)
    p.add_argument("--bin",type=Path)
    p.add_argument("--demo",type=Path)
    p.add_argument("--runtime-python",type=Path)
    p.add_argument("--notice",type=Path)
    a=p.parse_args()
    if a.kind=="source":
        write(a.destination,"teyvat-guide",source_files(a.repo))
    else:
        write(a.destination,"TeyvatGuide_R3_Win64",portable_files(a.repo,a.bin,a.demo,a.runtime_python,a.notice))


if __name__=="__main__":
    main()
