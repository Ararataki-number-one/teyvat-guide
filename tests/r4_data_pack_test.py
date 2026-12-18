#!/usr/bin/env python3
"""Release-data gate on disposable simulated input, never bundled as game data."""
from __future__ import annotations

import argparse
import copy
import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
sys.path.insert(0,str(ROOT/"scripts"))

from learner.groute_learner.groute_io import read_archive, sha256, write_archive
from learner.groute_learner.series_catalog import reconcile
from package_r4 import DATA_DIR, validation_paths


def prepared(base: Path, builder: Path):
    demo=ROOT/"examples/synthetic_three_p"
    doc=json.loads((ROOT/"docs/catalog/BV1BMgj6MEz4.series.json").read_text(encoding="utf-8"))
    sample,thumbs=read_archive(demo/"P01.groute")
    ppm=base/"simulated_atlas.ppm"
    header=b"P6\n640 448\n255\n"
    ppm.write_bytes(header+bytes((13*i+59*(i//640))%256 for i in range(640*448*3)))
    gmap=base/"snezhnaya_7_0.gmap"
    subprocess.run([str(builder),"--output",str(gmap),str(ppm)],check=True,capture_output=True)
    ppm.unlink()
    digest=sha256(gmap)
    doc.update(map=gmap.name,map_sha256=digest)
    for row in doc["parts"]:
        n=row["part"]
        if n not in range(2,30): continue
        route=copy.deepcopy(sample)
        route.update(series={"bvid":doc["bvid"],"part":n},map=gmap.name,map_sha256=digest,
                     title="SYNTHETIC GATE TEST")
        for v in route["waypoints"]+route["points"]:
            v["layer"]=0
            for k in ("realm","realm_index"):v.pop(k,None)
        row["route"]=f"P{n:02}.groute"
        row["status"]="learned"
        row["actual"],row["reconciliation"]=reconcile(route["points"],row["expected"])
        write_archive(base/row["route"],route,thumbs)
    return doc, gmap


def main() -> None:
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gmap-build",type=Path,required=True)
    parser.add_argument("--series-check",type=Path,required=True)
    a=parser.parse_args()
    T=unittest.TestCase()
    with TemporaryDirectory(prefix="R4 SYNTHETIC gate ") as d:
        base=Path(d)
        doc,gmap=prepared(base,a.gmap_build.resolve(strict=True))
        manifest=base/"series.json"
        def save(v):
            manifest.write_text(json.dumps(v,ensure_ascii=False),encoding="utf-8")
        save(doc)
        files,stats=validation_paths(base,a.series_check)
        T.assertEqual(stats["main_routes"],28)
        T.assertEqual(stats["catalog_parts"],31)
        T.assertEqual(stats["compiled_routes"],28)
        T.assertEqual(len(files),30)
        T.assertIn(DATA_DIR+"/P02.groute",files)
        removed=copy.deepcopy(doc)
        removed["parts"][1].update(route=None,status="metadata_only")
        for key in ("actual","reconciliation"): removed["parts"][1].pop(key,None)
        save(removed)
        with T.assertRaisesRegex(ValueError,"Main routes missing"):
            validation_paths(base,a.series_check)
        save(doc)
        (base/"P29.groute").unlink()
        with T.assertRaisesRegex(ValueError,"missing or unsafe"):
            validation_paths(base,a.series_check)
        shutil.copy(ROOT/"examples/synthetic_three_p/series.json",manifest)
        with T.assertRaisesRegex(ValueError,"Wrong video series"):
            validation_paths(base,a.series_check)
    print("Tested: 28 simulated routes/31 titles accepted, missing main metadata/file and demo identity rejected. No game asset tested.")

if __name__=="__main__":
    main()
