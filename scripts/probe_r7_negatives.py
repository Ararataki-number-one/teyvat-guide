#!/usr/bin/env python3
"""Linux BGRA C-ABI controls for live snow: no valid location in the tested atlas."""
import argparse
import ctypes as c
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import time
import numpy as np
from PIL import Image
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from learner.groute_learner.gtrack_binding import Tracker,GT_GLOBAL_ONLY,GT_BGRA8,_Pose,B


def rgb(f):
    with Image.open(f) as im:
        return np.asarray(im.convert("RGB")).copy()


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for opt in ("core","builder","atlas","atlas-png","patch","fixture","old-fixture","out"):
        p.add_argument("--"+opt,type=Path,required=True)
    a=p.parse_args()
    control={
        "white":np.full((240,240,3),255,np.uint8),
        "black":np.zeros((240,240,3),np.uint8),
        "flat-pale":np.broadcast_to(np.linspace(173,224,240,dtype=np.uint8)[None,:,None],(240,240,3)).copy(),
        "real-indoor":rgb(a.old_fixture/"minimap_140_p02_150s_snow_indoor.png"),
    }
    live={k:rgb(a.fixture/f"real_live_{k}_240.png") for k in ("beach","snow_glare")}
    out=[]
    def probe(tag,gm,im):
        h,w=im.shape[:2]
        f=np.empty((h,w,4),dtype=np.uint8);f[:,:,:3]=im[:,:,::-1];f[:,:,3]=255
        v=_Pose()
        with Tracker(a.core,gm,scale=1.46,rotation=0.) as tr:
            start=time.perf_counter_ns()
            tr._call("gt_track",f.ctypes.data_as(c.POINTER(B)),w,h,f.strides[0],GT_BGRA8,
                     .1,GT_GLOBAL_ONLY,c.byref(v))
            row={"case":tag,"status":v.status,"ms":(time.perf_counter_ns()-start)/1e6}
            if v.status:row.update(xy=[v.x,v.y],score=v.score)
            out.append(row)
    for tag,gm in (("patch",a.patch),("full",a.atlas)):
        for k,frame in control.items():
            probe(tag+":"+k,gm,frame)
    with Image.open(a.atlas_png) as m,TemporaryDirectory(prefix="r7-disjoint-") as dr:
        d=Path(dr)
        for n,(x,y) in enumerate(((1600,1000),(3100,1200),(4500,2450),(6000,2800)),1):
            mi=d/f"disjoint{n}.png";gm=d/f"disjoint{n}.gmap"
            m.crop((x,y,x+1024,y+1024)).save(mi)
            subprocess.run([str(a.builder),"--output",str(gm),"--pixels-per-meter","2",str(mi)],check=True,capture_output=True)
            for k,frame in live.items():probe(f"disjoint{n}:"+k,gm,frame)
    locks=sum(x["status"]!=0 for x in out)
    a.out.write_text(json.dumps({"cases":len(out),"false_locks":locks,
                                "scope":"cold Linux BGRA, fixed north and scale 1.46","rows":out},indent=2)+"\n")
    print(f"R7 live negative suite: {locks}/{len(out)} false locks")
    return int(bool(locks))


if __name__=="__main__":sys.exit(main())
