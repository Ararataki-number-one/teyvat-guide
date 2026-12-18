#!/usr/bin/env python3
"""Frozen-seed independent RGB snow/haze probe; two library variants, same input."""
import argparse
import ctypes as C
import json
import math
from pathlib import Path
import statistics
import subprocess
import tempfile
import time

import numpy as np
from core_probe import Pose, bilinear, bindings, texture
from PIL import Image


def create(img, mode, n):
    n+=16
    side=240
    c=np.arange(side)-side//2
    x,y=np.meshgrid(c,c)
    rng=np.random.default_rng(825103 if mode=="snow_glare_mask" else 825109)
    for i in range(n):
        cx=430.7+0.42*i+0.31*math.sin(.31*i)
        cy=405.1+0.37*i+0.44*math.sin(.22*i)
        terrain=bilinear(img,cx,cy,side)
        rr=(x/120)**2+(y/120)**2
        if mode=="snow_glare_mask":
            gray=152+(.60+.06*math.cos(i*.3))*terrain+3.0*rr
            noise=.82
        else:
            gray=188+(.36+.03*math.sin(i*.33))*terrain+3.7*(x/120)+3*rr
            noise=1.27
        illumination=8*np.exp(-((x+35-(i%19))**2+(y+52)**2)/2400)
        gray=gray+illumination+rng.normal(0,noise,terrain.shape)
        rgb=np.stack([gray+6,gray+2,gray-3],axis=2)
        # BGR ordering. No fabricated screenshot pixels from any game source.
        icon=np.abs(np.hypot(x-(41+(i%13)),y+39)-24)<(2.8 if mode=="snow_glare_mask" else 3.3)
        rgb[icon]=[27,202,247]
        frame=np.ascontiguousarray(np.uint8(np.clip(np.rint(rgb),0,255)))
        yield frame,frame.ctypes.data_as(C.POINTER(C.c_uint8)),(cx,cy)


def bench(lib,gmap,replay):
    h=lib.gt_open(bytes(gmap))
    if not h:
        raise RuntimeError(lib.gt_last_error().decode())
    t=[];e=[];lost=0
    p=Pose()
    try:
        for i,(image,pixels,target) in enumerate(replay):
            if not i:
                if lib.gt_seed(h,target[0]-.2,target[1]+.2,0,0):
                    raise RuntimeError("seed failed")
            ti=time.perf_counter_ns()
            rc=lib.gt_track(h,pixels,240,240,image.strides[0],3,(i+1)*.125,1,C.byref(p))
            elapsed=(time.perf_counter_ns()-ti)/1e6
            if rc:
                raise RuntimeError(lib.gt_last_error().decode())
            if i<16:
                continue
            t.append(elapsed)
            if p.status!=1:
                lost+=1
            else:
                e.append(math.hypot(p.x-target[0],p.y-target[1]))
    finally:
        lib.gt_close(h)
    q=lambda values,p:round(float(np.percentile(values,p)),6) if values else None
    return dict(frames=len(t),tracked=len(e),lost=lost,p50_ms=q(t,50),p95_ms=q(t,95),p99_ms=q(t,99),
                max_ms=round(max(t),6),median_error_px=q(e,50),p95_error_px=q(e,95),
                max_error_px=round(max(e),6) if e else None)


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--r1-bin",type=Path,required=True)
    ap.add_argument("--r2-bin",type=Path,required=True)
    ap.add_argument("--json",type=Path,required=True)
    ap.add_argument("--repeat",type=int,default=3)
    ap.add_argument("--frames",type=int,default=240)
    args=ap.parse_args()
    if not 1<=args.repeat<=10 or not 100<=args.frames<=300:
        ap.error("use 1..10 repetitions and 100..300 frames")
    a=args.r1_bin.resolve(); b=args.r2_bin.resolve()
    lib={"R1":bindings(a/"libgtrack_core.so"),"R2":bindings(b/"libgtrack_core.so")}
    tests={}
    with tempfile.TemporaryDirectory(prefix="r2-snow-") as d:
        tmp=Path(d)
        m=texture(908812)
        m.save(tmp/"world.png")
        gmap=tmp/"winter.gmap"
        subprocess.run([str(a/"gmap-build"),"--output",str(gmap),str(tmp/"world.png")],
                       check=True,capture_output=True)
        original=np.asarray(m,dtype=np.float32)
        for mode in ("snow_glare_mask","ice_blue_haze"):
            frames=list(create(original,mode,args.frames))
            times={"R1":[],"R2":[]}
            for i in range(args.repeat):
                for variant in (("R1","R2") if not i%2 else ("R2","R1")):
                    times[variant].append(bench(lib[variant],gmap,frames))
            tests[mode]={k:dict(runs=parts,median_of_runs=
                      {m:statistics.median(v[m] for v in parts) for m in ("p50_ms","p95_ms","p99_ms")},
                      max_error_px=max((p["max_error_px"] for p in parts if p["max_error_px"] is not None),default=None),
                      missed=sum(v["lost"] for v in parts)) for k,parts in times.items()}
    result=dict(scope="synthetic bright snow/blue haze, 240x240 BGR L1 via C ABI",
                seed=908812, frames_per_run=args.frames, cases=tests)
    out=json.dumps(result,indent=2,allow_nan=False)+"\n"
    args.json.write_text(out,encoding="utf-8")
    print(out,end="")


if __name__=="__main__":
    main()
