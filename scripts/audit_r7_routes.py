#!/usr/bin/env python3
"""Audit the actual supplied R7 P02 route plus unchanged V3 remainder."""
import argparse
from collections import Counter
import hashlib
import io
import json
from pathlib import Path
from subprocess import run
import sys

from PIL import Image
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from learner.groute_learner.groute_io import read_archive
from learner.groute_learner.series import validate_series

ATLAS_SHA = "98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db"


def digest(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for opt in ("mixed","v3","sample","bin","out"):
        p.add_argument("--"+opt,type=Path,required=True)
    a=p.parse_args()
    atlas=a.mixed/"snezhnaya_7_0.gmap"
    if digest(atlas)!=ATLAS_SHA:
        raise ValueError("Wrong underlying atlas")
    verified=validate_series(a.mixed/"series.json",atlas)
    if verified["verified_routes"]!=list(range(2,30)):
        raise ValueError("Did not verify exactly the 28 main parts")
    same=[]
    for n in range(3,30):
        name=f"P{n:02}.groute"
        if digest(a.mixed/name)!=digest(a.v3/name):
            raise ValueError("Expected untouched V3 "+name)
        same.append(n)
    if digest(a.sample)!=digest(a.mixed/"P02.groute"):
        raise ValueError("P02 is not the supplied original V4")
    route, thumbs=read_archive(a.sample)
    old, _=read_archive(a.v3/"P02.groute")
    tp=route["teleports"]
    if len(tp)!=6 or len(route["points"])!=27 or len(thumbs)!=33:
        raise ValueError("Unexpected P02 V4 counts")
    rows=[];pc=Counter(p["segment"] for p in route["points"]);wc=Counter(w["segment"] for w in route["waypoints"])
    for row in tp:
        with Image.open(io.BytesIO(thumbs[row["thumbnail"]])) as img:
            img.load()
            if img.format!="WEBP" or img.size!=(480,270):
                raise ValueError("Bad teleport image")
        rows.append({"segment":row["segment"],"kind":row["kind"],
            "points":pc[row["segment"]],"waypoints":wc[row["segment"]],"dimensions":[480,270]})
    cpp=run([str(a.bin/"groute-check"),str(a.sample),str(atlas)],capture_output=True,text=True,check=True,timeout=40)
    if "teleports=6" not in cpp.stdout or "map_validated=yes" not in cpp.stdout:
        raise ValueError("Native P02 checks failed")
    full=run([str(a.bin/"tg-series-check"),str(a.mixed/"series.json"),str(atlas)],capture_output=True,text=True,check=True,timeout=90)
    if "compiled=28" not in full.stdout or "points=436" not in full.stdout or "map_validated=yes" not in full.stdout:
        raise ValueError("Native mixed series failed")
    result={"atlas_sha256":ATLAS_SHA,"sample_sha256":digest(a.sample),"verified_p02_v4_teleports":rows,
      "unchanged_v3_parts":same,"changed_fields":{k:dict(Counter(field for x,y in zip(old[k],route[k],strict=True)
        for field in set(x)|set(y) if x.get(field)!=y.get(field))) for k in ("waypoints","points")},
      "launcher_expected_banners":sum(bool(x["points"]) for x in rows),"python":verified,
      "native_p02":cpp.stdout.strip(),"native_mixed":full.stdout.strip().splitlines()[-1]}
    a.out.write_text(json.dumps(result,ensure_ascii=False,indent=2)+"\n",encoding="utf-8")
    print(result["native_p02"]); print(result["native_mixed"])

if __name__=="__main__": main()
