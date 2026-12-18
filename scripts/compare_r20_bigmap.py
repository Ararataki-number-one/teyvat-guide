#!/usr/bin/env python3
"""Offline two-version benchmark through the unchanged public Big Map ABI.

Inputs are bilinearly reprojected exact atlas pixels, not live game screenshots.
No decode/calibration/index initialization is counted in local solve times.
"""
from argparse import ArgumentParser
import ctypes as c
import json
import math
from pathlib import Path
from statistics import mean,median
from time import perf_counter_ns
import numpy as np
from PIL import Image

class Pose(c.Structure):
    _fields_=[(k,c.c_double) for k in ("x","y","scale","score")]+[(k,c.c_int32) for k in ("layer","status")]

def raster(gray,cx,cy,s):
    off=np.arange(256)-127.5
    x=cx+off*s;y=cy+off*s
    ix=np.floor(x).astype(int);iy=np.floor(y).astype(int)
    fx=x-ix;fy=(y-iy)[:,None];iy=iy[:,None]
    a=(1-fx)*gray[iy,ix]+fx*gray[iy,ix+1]
    b=(1-fx)*gray[iy+1,ix]+fx*gray[iy+1,ix+1]
    u=np.rint((1-fy)*a+fy*b).astype(np.uint8)
    pic=np.empty((256,256,4),dtype=np.uint8)
    pic[:,:,:3]=u[:,:,None];pic[:,:,3]=255
    return pic

def library(path):
    lib=c.CDLL(str(path.resolve())); h=c.c_void_p
    lib.gt_open.argtypes=[c.c_char_p];lib.gt_open.restype=h
    lib.gt_close.argtypes=[h];lib.gt_close.restype=None
    lib.gt_bigmap_reset.argtypes=[h];lib.gt_bigmap_reset.restype=c.c_int32
    lib.gt_bigmap_track.argtypes=[h,c.c_void_p,c.c_int32,c.c_int32,c.c_int32,c.c_int32,c.c_double,c.c_int32,c.POINTER(Pose)]
    lib.gt_bigmap_track.restype=c.c_int32
    return lib

def probe(lib,atlas,scenarios,repeats):
    h=lib.gt_open(bytes(atlas.resolve()))
    if not h: raise RuntimeError("Could not open atlas")
    dur=[]; errs=[]; serr=[]; lost=0; cold_bad=0
    pose=Pose()
    try:
        assert lib.gt_bigmap_reset(h)==0
        for rep in range(repeats):
            for frames in scenarios:
                assert lib.gt_bigmap_reset(h)==0
                for i,((x,y,s),pic) in enumerate(frames):
                    ptr=pic.ctypes.data
                    start=perf_counter_ns()
                    rc=lib.gt_bigmap_track(h,ptr,256,256,1024,4,1+i*.016,2 if i==0 else 1,c.byref(pose))
                    dt=(perf_counter_ns()-start)/1e6
                    if rc: raise RuntimeError("Big Map v1 ABI error")
                    if i==0:
                        cold_bad+=(pose.status!=2)
                        continue
                    if i<5: continue
                    dur.append(dt)
                    if pose.status!=1 or pose.layer!=0:
                        lost+=1
                    else:
                        errs.append(math.hypot(x-pose.x,y-pose.y))
                        serr.append(100*abs(pose.scale/s-1))
    finally:
        lib.gt_close(h)
    d=sorted(dur)
    return dict(frames=len(dur),lost=lost,cold_failed=cold_bad,mean_ms=mean(d),p50_ms=median(d),
                p95_ms=d[math.ceil(len(d)*.95)-1],max_center_px=max(errs,default=None),
                max_scale_pct=max(serr,default=None))

def main():
    ap=ArgumentParser(description=__doc__)
    for key in ("r19","r20","atlas","luma","report"):
        ap.add_argument("--"+key,type=Path,required=True)
    ap.add_argument("--repeats",type=int,default=2,choices=(1,2,3,4))
    a=ap.parse_args()
    with Image.open(a.luma) as im:
        gray=np.asarray(im.convert("L"))
    seq=[]
    for x,y,s in ((1150.,3880.,2.2),(2650.,3180.,5.5),(4920.,2260.,4.0)):
        frames=[]
        for i in range(64):
            truth=(x+1.55*i+2.3*math.sin(i/12),y+.92*i+1.8*math.sin(i/15),s*(1+.16*math.sin(i/24)))
            frames.append((truth,raster(gray,*truth)))
        seq.append(frames)
    r19=probe(library(a.r19),a.atlas,seq,a.repeats)
    r20=probe(library(a.r20),a.atlas,seq,a.repeats)
    result=dict(r19=r19,r20=r20,speedup_mean=r19["mean_ms"]/r20["mean_ms"],sample="3 identical smooth atlas-derived streams, 16 ms timestamps, first 4 local frames excluded")
    a.report.write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")
    print(json.dumps(result))
if __name__=="__main__":
    main()
