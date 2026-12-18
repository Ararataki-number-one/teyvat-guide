#!/usr/bin/env python3
"""Audit R5 full portable ZIP and stream its checksums without starting software."""
import argparse
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile
from package_r5 import PREFIX,START,expected_data_sha
from package_r4 import DATA_DIR
from package_r3 import NATIVE

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive",type=Path)
    a=p.parse_args()
    b=PREFIX+"/"
    with ZipFile(a.archive) as z:
        names=z.namelist()
        if len(names)!=len(set(n.casefold() for n in names)) or not all(
                n.startswith(b) and ".." not in Path(n).parts and "\\" not in n for n in names):
            raise ValueError("Unsafe path or duplicate Windows member")
        manifest=dict(line.split("  ",1)[::-1] for line in z.read(b+"SHA256SUMS.txt").decode().splitlines())
        if {b+n for n in manifest}!={n for n in names if n!=b+"SHA256SUMS.txt"}:
            raise ValueError("Checksum manifest mismatch")
        for n,expected in manifest.items():
            with z.open(b+n) as stream:
                if hashlib.file_digest(stream,"sha256").hexdigest()!=expected:
                    raise ValueError("Checksum mismatch: "+n)
        m=json.loads(z.read(b+DATA_DIR+"/series.json"))
        report=json.loads(z.read(b+"R5_CONTENTS.json"))
        if {x["part"] for x in m["parts"] if x["route"] and x["role"]=="main"}!=set(range(2,30)):
            raise ValueError("Missing one or more of P02–P29")
        want={DATA_DIR+"/"+x["route"] for x in m["parts"] if x["route"]}
        if not want<=manifest.keys():
            raise ValueError("Route archive missing")
        if (manifest.get(DATA_DIR+"/"+m["map"])!=m["map_sha256"]
                or report["map_sha256"]!=m["map_sha256"] or m["default_scale"]!=1.43):
            raise ValueError("Full atlas digest/default scale mismatch")
        if not (set(NATIVE)|{START,"learner/player_ui/index.html",
                "runtime-python/pythonw.exe","DELIVERY_REPORT_R5.md"})<=manifest.keys():
            raise ValueError("Incomplete application or runtimes")
    print(json.dumps({"passed":True,"members":len(names),"main_routes":28,
                      "collection_points":report["collection_points"],"map_sha256":m["map_sha256"],
                      "matches_supplied_hash":m["map_sha256"]==expected_data_sha},indent=2))

if __name__=="__main__":
    main()
