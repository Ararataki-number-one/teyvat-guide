#!/usr/bin/env python3
"""Controlled blank, indoor-snow, and geographically disjoint GMAP holdouts."""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import perf_counter

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from learner.groute_learner.gtrack_binding import Tracker, GT_GLOBAL_ONLY
import numpy as np
from PIL import Image


def main():
    a=argparse.ArgumentParser(description=__doc__)
    for k in ('core','gmap-builder','patch','atlas','atlas-png','fixture'):
        a.add_argument('--'+k,type=Path,required=True)
    x=a.parse_args()
    shots={}
    for fname,label in [('minimap_140_p02_75s.png','140'),('minimap_184_p02_75s.png','184'),
                        ('minimap_140_p02_150s_snow_indoor.png','indoor-snow')]:
        with Image.open(x.fixture/fname) as im: shots[label]=np.array(im.convert('RGB'))
    shots.update({"blank-white":np.full((140,140,3),255,np.uint8),
                  "blank-black":np.zeros((140,140,3),np.uint8),
                  "flat-varying-snow":np.broadcast_to(
                   np.linspace(228,241,140,dtype=np.uint8)[None,:,None],(140,140,3)).copy()})
    results={}
    def probe(atlas,case,frame):
        with Tracker(x.core,atlas,scale=1.65,rotation=0) as t:
            now=perf_counter(); pose=t.track(frame,.1,flags=GT_GLOBAL_ONLY)
        results[case]=dict(locked=pose is not None,ms=round((perf_counter()-now)*1000,3))
        if pose:
            results[case].update(x=pose.x,y=pose.y,score=pose.score)
    for atlas,tag in ((x.patch,'patch'),(x.atlas,'full')):
        for k in ('indoor-snow','blank-white','blank-black','flat-varying-snow'):
            probe(atlas,f"{tag}:{k}",shots[k])
    crops=[(1600,1000),(3100,1200),(4500,2450),(6000,2800)]
    with Image.open(x.atlas_png) as atlas,TemporaryDirectory(prefix='tgr5-holdout-') as temp:
        root=Path(temp)
        for i,(cx,cy) in enumerate(crops):
            pn=root/f'disjoint-{i}.png'; gm=root/f'disjoint-{i}.gmap'
            atlas.crop((cx,cy,cx+1024,cy+1024)).save(pn)
            subprocess.run([str(x.gmap_builder),'--output',str(gm),'--pixels-per-meter','2',str(pn)],
                           check=True,capture_output=True)
            for f in ('140','184'):
                probe(gm,f'disjoint-{i}:{f}',shots[f])
    count=sum(x['locked'] for x in results.values())
    print(json.dumps({"cases":len(results),"false_locks":count, "controls":results,
        "scope":"fixed north, exact source scale 1.65, no prior position"},indent=2))
    return bool(count)


if __name__=="__main__": sys.exit(main())
