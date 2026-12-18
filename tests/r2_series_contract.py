#!/usr/bin/env python3
"""Cross-language manifest tamper/missing-data checks. No active capture or user data."""
import argparse
import copy
import json
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("checker",type=Path);p.add_argument("series",type=Path);p.add_argument("map",type=Path)
    p.add_argument("--metadata-only",type=Path)
    a=p.parse_args()
    with tempfile.TemporaryDirectory(prefix="tgr2-contract-") as d:
        folder=Path(d); work=folder/"series.json"
        original=json.loads(a.series.read_text(encoding="utf-8"))
        for row in original["parts"]:
            src=a.series.parent/row["route"]
            shutil.copyfile(src,folder/row["route"])
        def call(doc,want,label):
            work.write_text(json.dumps(doc,ensure_ascii=False),encoding="utf-8")
            result=subprocess.run([str(a.checker.resolve()),str(work),str(a.map.resolve())],
                                  capture_output=True,text=True,timeout=15)
            if (result.returncode==0)!=want:
                raise AssertionError(f"{label} wrong acceptance:\n{result.stdout}\n{result.stderr}")
        call(original,True,"good baseline")
        altered=copy.deepcopy(original);altered["parts"][1]["part"]=altered["parts"][0]["part"]
        call(altered,False,"duplicate P")
        altered=copy.deepcopy(original);altered["parts"][1]["route"]=altered["parts"][0]["route"]
        call(altered,False,"duplicate path / wrong embedded part")
        altered=copy.deepcopy(original);altered["parts"][0]["route"]="../P01.groute"
        call(altered,False,"path traversal")
        altered=copy.deepcopy(original);altered["bvid"]="BV2xx0000000"
        call(altered,False,"wrong embedded BV")
        altered=copy.deepcopy(original);altered["parts"][0]["route"]="Missing.groute"
        call(altered,False,"named archive absent")
        altered=copy.deepcopy(original);altered["parts"][0]["route"]=None
        call(altered,True,"explicitly metadata-only first part")
        if a.metadata_only is not None:
            result=subprocess.run([str(a.checker.resolve()),str(a.metadata_only.resolve())],
                                  capture_output=True,text=True,timeout=15,check=True)
            if "compiled=0" not in result.stdout:
                raise AssertionError("catalog-only mislabeled as built")
        print("series contract: validated reference data, 5 invalid-manifest rejections, null metadata accepted")


if __name__=="__main__":
    main()
