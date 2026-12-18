#!/usr/bin/env python3
"""Benchmark an entirely synthetic 90k table. No names, media or coordinates from a real map."""
from pathlib import Path
import sys
import json
import tempfile
from time import perf_counter
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from learner.launcher_core import demo_series
from learner.groute_learner.groute_io import sha256
from learner.groute_learner.pin_snap import Matcher


def main():
    gmap = demo_series().parent / "series-demo.gmap"
    with tempfile.TemporaryDirectory() as t:
        f = Path(t) / "pins.json"
        doc = {"format_version":1,"map":gmap.name,"map_sha256":sha256(gmap),"coordinate_system":"gmap_pixels"}
        # Two layers, grid step 2, all deterministic synthetic points.
        pins = [dict(id=f"t{i}",kind="chest",x=2*(i%300)+1,y=2*((i//300)%150)+1,layer=i//45000)
                for i in range(90000)]
        f.write_text(json.dumps({**doc,"pins":pins},separators=(",",":")),encoding="utf-8")
        route = {**doc,"waypoints":[],"points":[]}
        truth = []
        for i in range(500):
            p = pins[(i*337) % len(pins)]
            truth.append(p["id"])
            at = dict(x=p["x"]+.06,y=p["y"]+.04,layer=p["layer"],segment=i,t=i*4.)
            route["waypoints"].append(at)
            route["points"].append({**at,"id":f"p{i}","kind":"chest","hint":"","evidence":["counter:+1"]})
        del pins
        start = perf_counter()
        matcher = Matcher(f,gmap,radius_m=1.5)
        ready = perf_counter()
        matcher.observe(route)
        report = matcher.finish()
        matcher.apply(route)
        end = perf_counter()
        assert report["table_pins"] == 90000 and report["matched_points"] == 500
        assert [p["pin_match"]["id"] for p in route["points"]] == truth
        print(json.dumps({"synthetic":True,"table_size_bytes":f.stat().st_size,"table_rows":90000,
                          "supported_events":500,"expected_assignments":500,"actual_assignments":500,
                          "load_index_seconds":round(ready-start,4),"assignment_seconds":round(end-ready,4)}))


if __name__ == "__main__":
    main()

