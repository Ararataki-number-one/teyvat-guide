#!/usr/bin/env python3
"""90k synthetic pin table, with one eligible observation and immutable evidence."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys
import tempfile
from time import perf_counter

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from learner.groute_learner.groute_io import sha256
from learner.groute_learner.pin_snap import Matcher


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--map",type=Path,default=ROOT/"examples/synthetic_three_p/series-demo.gmap")
    a=p.parse_args()
    digest=sha256(a.map)
    rows=[dict(id=f"synthetic-{i}",kind="chest",x=i%400+20,y=i//400+20,layer=0) for i in range(90000)]
    route={"map":a.map.name,"map_sha256":digest,"title":"SYNTHETIC ONLY",
           "points":[dict(id="observed",kind="chest",x=21.1,y=20.05,layer=0,t=2.125,
                          segment=0,evidence=["counter:+1"],hint="",thumbnail="thumbs/observed.webp")],
           "waypoints":[dict(x=21.0,y=20.0,layer=0,t=2.125,segment=0)]}
    with tempfile.TemporaryDirectory() as d:
        path=Path(d)/"fixture.json"
        path.write_text(json.dumps({"format_version":1,"map":a.map.name,"map_sha256":digest,
                                    "coordinate_system":"gmap_pixels","pins":rows},separators=(",",":")))
        start=perf_counter()
        match=Matcher(path,a.map,radius_m=.3)
        match.observe(route)
        stats=match.finish()
        match.apply(route)
    point=route["points"][0]
    assert stats["table_pins"]==90000 and stats["matched_points"]==1,stats
    assert point["x"]==21 and point["y"]==20
    assert point["t"]==2.125 and point["thumbnail"]=="thumbs/observed.webp" and point["evidence"]==["counter:+1"]
    assert point["pin_match"]["id"]=="synthetic-1"
    print(f'PASS 90,000 synthetic pins, 1/1 unique supported snap, original time/reference retained; {perf_counter()-start:.3f}s loading, indexing, and matching.')

if __name__=="__main__":
    main()
