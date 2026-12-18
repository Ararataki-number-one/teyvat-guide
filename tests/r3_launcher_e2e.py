#!/usr/bin/env python3
"""Run the actual launcher command builders and pipe collector on synthetic clips only."""
import argparse
from pathlib import Path
import sys
import tempfile

from PIL import Image

ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT),str(ROOT/"tests/e2e")]
from learner import launcher_core as core
from fixture import REGIONS


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin",type=Path,required=True)
    parser.add_argument("--fixture",type=Path,required=True,help="Output folder of r2_series_e2e.py")
    args=parser.parse_args()
    bins,source=args.bin.resolve(),args.fixture.resolve()
    with tempfile.TemporaryDirectory(prefix="Teyvat R3 & 试用 ") as d:
        work=Path(d)
        gm=work/"已配准地图 & 01.gmap"
        logs=[]
        def run(cmd):
            code=core.run_lines(cmd,logs.append)
            if code:
                raise RuntimeError(f"worker returned {code}: {logs[-5:]}")
        with Image.open(source/"surface.png") as src:
            src.convert("RGB").save(work/"合法测试.jpg",quality=95)
        run(core.map_command([work/"合法测试.jpg"],"1.25",work/"test-jpg.gmap",bins))
        assert core.map_info(work/"test-jpg.gmap")== (640,448,1,1.25)
        run(core.map_command([source/"surface.png",source/"underground.png"],"1",gm,bins))
        assert core.map_info(gm)== (640,448,2,1.)
        assert core.sha256(gm)==core.sha256(source/"series-demo.gmap")
        roi={k:",".join(map(str,v)) for k,v in REGIONS.items()}
        run(core.preview_command(source/"videos/P02.mp4","1",roi,work/"画面.png",bins))
        with Image.open(work/"画面.png") as image:
            assert image.size==(960,540)
        study=core.Study((1,2,3),str(gm),str(source/"videos"),str(work/"分 P"),True)
        command=core.study_command(study,roi,bins,catalog=source/"synthetic-pagelist.json")
        assert "--allow-public-download" not in command
        run(command)
        out=work/"分 P"/"series.json"
        good,rows=core.result_lines(out,study.selected)
        assert good==3 and any("缺号 蓝图 64" in s and "标题外 蓝图 63" in s for s in rows)
        assert all(any(f"P{p:02d} 已生成路线" in line for line in logs) for p in (1,2,3)),logs
        assert any("解码 " in line for line in logs)
        assert core.review_page(out,work/"编辑.html")==(["P01.groute","P02.groute","P03.groute"],[])
        print("PASS: launcher worker, PNG layers + JPEG, calibration frame, three clips and embedded review.")
        print("\n".join(rows))


if __name__=="__main__":
    main()
