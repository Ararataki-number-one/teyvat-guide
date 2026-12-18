#!/usr/bin/env python3
"""Audit packaged candidates, map binding and supplied calibration consistency."""
from __future__ import annotations
import argparse
from collections import Counter
import csv
import hashlib
import json
import math
from pathlib import Path
from subprocess import run
import sys

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from learner.groute_learner.groute_io import read_archive
from learner.groute_learner.series import validate_series
from learner.groute_learner.series_catalog import read_doc

KINDS=("chest","oculus","wingdrop","button","blueprint","mora","spincrystal","investigate","other")
D="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db"

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("data",type=Path)
    p.add_argument("--native-check",type=Path,required=True)
    p.add_argument("--fixture",type=Path,required=True)
    p.add_argument("--out",type=Path,required=True)
    a=p.parse_args()
    series=a.data/"series.json"
    doc=read_doc(series)
    atlas=a.data/doc["map"]
    with atlas.open('rb') as f: digest=hashlib.file_digest(f,'sha256').hexdigest()
    if digest!=D:
        raise ValueError("Rebuilt atlas differs from supplied SHA-256")
    verification=validate_series(series,atlas)
    assert verification["verified_routes"]==list(range(2,30))
    native=run([str(a.native_check),str(series),str(atlas)],capture_output=True,text=True,check=True,timeout=120)
    assert "compiled=28" in native.stdout and "map_validated=yes" in native.stdout
    a.out.mkdir(parents=True,exist_ok=True)
    (a.out/"r5-routes-native.txt").write_text(native.stdout,encoding="utf-8")
    rows=[]
    kinds=Counter()
    expected=Counter()
    th=Counter()
    main={r["part"]:r for r in doc["parts"] if r["role"]=="main"}
    for n,r in sorted(main.items()):
        route,thumbs=read_archive(a.data/r["route"],decode_images=False)
        kinds_here=Counter(x["kind"] for x in route["points"])
        exp=Counter({k:v for k,v in r["expected"]["counts"].items() if k in KINDS})
        expected.update(exp);kinds.update(kinds_here)
        for value in thumbs.values(): th[hashlib.sha256(value).hexdigest()]+=1
        segs={(w["layer"],w["segment"]) for w in route["waypoints"]}
        rows.append(dict(part=n,segments=len(segs),candidates=len(route["points"]),route_waypoints=len(route["waypoints"]),
                         thumbnail_entries=len(thumbs),manually_reviewed_field=sum(x.get("reviewed") is True for x in route["points"]),
                         structurally_valid=True,atlas_sha_valid=True,**{k:kinds_here[k] for k in KINDS},
                         **{"title_expected_"+k:exp[k] for k in KINDS}))
    with (a.out/"r5-routes-by-part.csv").open("w",encoding="utf-8-sig",newline="") as f:
        writer=csv.DictWriter(f,rows[0].keys());writer.writeheader();writer.writerows(rows)
    route,_=read_archive(a.data/main[2]["route"],decode_images=False)
    true=tuple(json.loads(a.fixture.read_text(encoding="utf-8-sig"))["minimap_sample_75s"]["true_pos_in_full_map"])
    w0=max((v for v in route["waypoints"] if v["t"]<=75),key=lambda v:v["t"])
    w1=min((v for v in route["waypoints"] if v["t"]>=75),key=lambda v:v["t"])
    delta=[math.dist((v["x"],v["y"]),true) for v in (w0,w1)]
    assert w0["segment"]==w1["segment"] and w0["layer"]==w1["layer"]
    summary={"main_parts_structurally_valid":len(rows),"user_supplied_video_route_files":len(rows),
            "main_parts_confirmed_in_game":0,"total_candidates":sum(x["candidates"] for x in rows),
            "total_waypoints":sum(x["route_waypoints"] for x in rows),
            "total_recorded_segments":sum(x["segments"] for x in rows),
            "reviewed_marker_count":sum(x["manually_reviewed_field"] for x in rows),
            "total_thumbnail_entries":sum(th.values()),"thumbnail_distinct_bytes":len(th),
            "atlas_sha256":digest,"collection_kinds":dict(kinds),"title_counts_by_kind":dict(expected),
            "P02_75s_supplied_anchor":{"xy":true,"bracketing_waypoints":(w0,w1),"distance_of_waypoints_px":delta},
            "p02_chests":{"observed_candidates":rows[0]["chest"],"expected_by_title":rows[0]["title_expected_chest"]},
            "p12_chests":{"observed_candidates":rows[10]["chest"],"expected_by_title":rows[10]["title_expected_chest"]},
            "note":"Files passed decoding, coordinates/bounds and hash checks. That does not confirm event-level alignment or complete collection coverage. Thumbnail bytes repeated across some observations are not alone proof of bad coordinates."}
    (a.out/"r5-routes-audit.json").write_text(json.dumps(summary,ensure_ascii=False,indent=2)+"\n",encoding="utf-8")
    print(json.dumps(summary,ensure_ascii=False,indent=2))
if __name__=="__main__":
    main()
