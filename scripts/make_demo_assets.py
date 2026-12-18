#!/usr/bin/env python3
"""Rebuild the original synthetic demo textures and verify the map identity."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests/e2e"))
from fixture import atlas  # noqa: E402


def digest(f):
    return hashlib.sha256(f.read_bytes()).hexdigest()


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gmap-build",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    args=parser.parse_args()
    out=args.output.resolve()
    if out.exists() and any(out.iterdir()):
        parser.error("demo destination must be empty")
    out.mkdir(parents=True,exist_ok=True)
    source=ROOT/"examples/synthetic_three_p"
    original=source/"series-demo.gmap"
    with tempfile.TemporaryDirectory(prefix="teyvat-original-map-") as d:
        tmp=Path(d)
        surface,lower=atlas(6401),atlas(6402)
        assert surface.size==lower.size==(640,448)
        surface.save(tmp/"surface.png")
        lower.save(tmp/"lower.png")
        generated=tmp/"series-demo.gmap"
        subprocess.run([str(args.gmap_build.resolve()),"--output",str(generated),
                        "--pixels-per-meter","1",str(tmp/"surface.png"),str(tmp/"lower.png")],
                       capture_output=True,check=True)
        expected=digest(original)
        if digest(generated)!=expected:
            raise ValueError("Original synthetic map hash changed; do not pack mismatched demo textures")
        surface.convert("RGB").save(out/"world.bmp",format="BMP")
        lower.convert("RGB").save(out/"world-1.bmp",format="BMP")
    names=["series.json","P01.groute","P02.groute","P03.groute","series-demo.gmap","review.html"]
    for k in names:
        shutil.copyfile(source/k,out/k)
    title=json.loads((out/"series.json").read_text(encoding="utf-8"))
    assert title["bvid"]=="BV1xx0000000"
    for view in ("world.bmp","world-1.bmp"):
        raw=(out/view).read_bytes()
        assert raw[:2]==b"BM" and int.from_bytes(raw[28:30],"little")==24
        assert int.from_bytes(raw[18:22],"little",signed=True)==640
        assert int.from_bytes(raw[22:26],"little",signed=True)==448
        assert int.from_bytes(raw[30:34],"little")==0
    print(json.dumps(dict(synthetic_only=True,width=640,height=448,layers=2,
                          map_sha256=expected,parts=len(title["parts"]))))


if __name__=="__main__":
    main()
