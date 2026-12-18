#!/usr/bin/env python3
"""R5 source, six-file Windows update, or a verified full portable test build."""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZipFile,ZipInfo,ZIP_DEFLATED
import package_r3 as r3
import package_r4 as r4

ROOT=Path(__file__).resolve().parents[1]
PREFIX="TeyvatGuide_R5_Win64"
START="打开荒泷派宝箱助手.exe"
expected_data_sha="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db"


def windows_files(binaries, starter):
    files={}
    if not binaries or not starter:
        raise ValueError("--bin and --player-start are required")
    for name,aliases in {**r3.NATIVE,START:()}.items():
        src = starter if not aliases else next((binaries/n for n in aliases
                                                 if r3.regular(binaries,binaries/n)),None)
        if src is None or not src.is_file() or src.is_symlink():
            raise ValueError("Missing Windows executable: "+name)
        with src.open('rb') as inp:
            if inp.read(2)!=b"MZ":
                raise ValueError("Not a Windows PE: "+name)
        files[name]=src
    return files


def bin_zip(out, files):
    # Exactly six files, with no launcher support files or route data in this update.
    out.parent.mkdir(parents=True,exist_ok=True)
    if out.exists():
        raise FileExistsError(out)
    with tempfile.TemporaryDirectory(dir=out.parent,prefix=".r5-bin-") as td:
        tmp=Path(td)/out.name
        with ZipFile(tmp,"x",compression=ZIP_DEFLATED,compresslevel=9) as z:
            for name,path in sorted(files.items()):
                info=ZipInfo(name,date_time=r3.STAMP)
                info.external_attr=0o100755<<16
                z.writestr(info,path.read_bytes(),compress_type=ZIP_DEFLATED,compresslevel=9)
        with ZipFile(tmp) as z:
            if set(z.namelist())!=set(files) or z.testzip():
                raise ValueError("Incorrect binary zip roster or CRC")
            for name in files:
                if r3.sum256(z.read(name))!=r3.sum256(files[name]):
                    raise ValueError("Binary content mismatch: "+name)
        tmp.rename(out)
    print(json.dumps({"file":out.name,"members":len(files),"bytes":out.stat().st_size,
                      "sha256":r3.sum256(out)},ensure_ascii=False))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("kind",choices=("source","bin","portable"))
    p.add_argument("destination",type=Path)
    for n in ("bin","demo","runtime-python","real-data","series-check","player-start"):
        p.add_argument("--"+n,type=Path)
    a=p.parse_args()
    r3.SUFFIX.update({".svg",".png"})
    r3.ROOT_FILES.update({"launcher_tk.py","DELIVERY_REPORT_R4.md","DELIVERY_REPORT_R5.md"})
    r3.STARTER += ("launcher_tk.py","DELIVERY_REPORT_R5.md")
    if a.kind=="source":
        if a.real_data:
            p.error("Source archive intentionally excludes route, atlas and calibration data")
        source=r3.source_files(ROOT)
        if any(Path(x).suffix==".gmap" and not x.startswith("examples/synthetic_three_p/") for x in source):
            raise ValueError("Unexpected non-demo map in source")
        r4.write(a.destination,"teyvat-guide",source)
        return
    bins=windows_files(a.bin,a.player_start)
    if a.kind=="bin":
        if a.real_data:
            p.error("The lightweight binary update contains no routes")
        bin_zip(a.destination,bins)
        return
    if not a.real_data or not a.series_check:
        p.error("R5 portable validation requires --real-data and --series-check")
    real,report=r4.validation_paths(a.real_data,a.series_check)
    if report["map_sha256"] != expected_data_sha:
        raise ValueError("R5 full atlas differed from the supplied reference digest")
    if report["main_routes"]!=28 or report["compiled_routes"]<28:
        raise ValueError("All 28 supplied main routes must be verified")
    manifest=json.loads(real[r4.DATA_DIR+"/series.json"].read_text(encoding="utf-8-sig"))
    if manifest.get("default_scale")!=1.43:
        raise ValueError("R5 real atlas manifest missing default_scale 1.43")
    values=r3.portable_files(ROOT,a.bin,a.demo,a.runtime_python,ROOT/"运行库与许可.md")
    values.update(bins)
    values.update(real)
    values["R5_CONTENTS.json"]=(json.dumps({**report,"real_data_included":True,
                      "default_scale":manifest["default_scale"]},indent=2,ensure_ascii=False)+"\n").encode()
    r4.write(a.destination,PREFIX,values)


if __name__=="__main__":
    main()
