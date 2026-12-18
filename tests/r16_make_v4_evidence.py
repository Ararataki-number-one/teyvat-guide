#!/usr/bin/env python3
"""Recreate a disposable V4 identity test pack from exact attached metadata.

The optional old archives supply already-present matched filenames, not their
route.json. Missing teleport WebPs become plainly synthetic placeholders.
Never install this pack; it authenticates policy, not screenshot provenance.
"""
from pathlib import Path, PurePosixPath
import argparse
from collections import Counter
import hashlib
from io import BytesIO
import json
import os
from zipfile import ZipFile, ZIP_STORED

ATLAS="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db"
V4="7f43b12b7163f5ac5411827543eb1c5235adc8626a62ec37845f206cc2a1b66e"

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("meta","archives","atlas","output"):
        p.add_argument("--"+name,required=True,type=Path)
    a=p.parse_args()
    assert hashlib.file_digest(a.atlas.open("rb"),"sha256").hexdigest()==ATLAS
    manifest=(a.meta/"series.json").read_bytes()
    data=json.loads(manifest)
    assert data["bvid"]=="BV1BMgj6MEz4" and data["map"]=="snezhnaya_7_0.gmap" and data["map_sha256"]==ATLAS
    assert [p["part"] for p in data["parts"]]==list(range(1,32))
    raw={n:(a.meta/"routes"/f"p{n:02d}_route.json").read_bytes() for n in range(2,30)}
    digest=hashlib.sha256("".join(hashlib.sha256(r).hexdigest() for r in raw.values()).encode()).hexdigest()
    assert digest==V4,digest
    from PIL import Image, ImageDraw
    im=Image.new("RGB",(480,270),(39,55,75))
    ImageDraw.Draw(im).text((30,120),"TEST FIXTURE - NOT A TELEPORT IMAGE",fill=(240,235,218))
    buf=BytesIO()
    im.save(buf,"WEBP",quality=70)
    placeholder=buf.getvalue()
    a.output.mkdir()
    os.link(a.atlas,a.output/data["map"])
    (a.output/"series.json").write_bytes(manifest)
    for name in ("official_collectibles.json","official_teleports.json"):
        (a.output/name).write_bytes((a.meta/name).read_bytes())
    seen=Counter()
    for n,r in raw.items():
        row=data["parts"][n-1]
        name=f"P{n:02d}.groute"
        assert row["route"]==name
        doc=json.loads(r)
        refs={p["thumbnail"] for p in doc["points"]+doc.get("teleports",[]) if p.get("thumbnail")}
        with ZipFile(a.archives/name) as existing, ZipFile(a.output/name,"x",compression=ZIP_STORED) as rebuilt:
            rebuilt.writestr("route.json",r)
            files=set(existing.namelist())
            for path in sorted(refs):
                member=PurePosixPath(path)
                assert len(member.parts)==2 and member.parts[0]=="thumbs" and member.suffix==".webp"
                if path in files:
                    payload=existing.read(path);seen["matching_name_existing"]+=1
                else:
                    assert member.name.startswith("tp_seg_")
                    payload=placeholder;seen["test_only_teleport_placeholders"]+=1
                rebuilt.writestr(path,payload)
    print(json.dumps({"route_digest":digest,"atlas_sha":ATLAS,"exact_route_jsons":len(raw),**seen},indent=2))

if __name__=="__main__":
    main()
