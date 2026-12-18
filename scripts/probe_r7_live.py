#!/usr/bin/env python3
"""Compare the exact supplied live frames through the actual Linux C ABI."""
import argparse
import ctypes as c
import json
import math
from pathlib import Path
import statistics
import sys
import time
import numpy as np
from PIL import Image

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from learner.groute_learner.gtrack_binding import Tracker,GT_GLOBAL_ONLY,GT_LOCAL_ONLY,GT_BGRA8,_Pose,B,I

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("fixture","patch","full","core"):
        p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trials",type=int,default=3)
    p.add_argument("--bgra",action="store_true",help="Use the identical pixel order to the game capture DLL")
    p.add_argument("--nominal",type=float,help="Test the default series scale and turn on scale search")
    p.add_argument("--auto-angle",action="store_true")
    p.add_argument("--follow",type=int,default=0,help="Repeat the same still on the local path after each warm lock; not real motion")
    p.add_argument("--out",type=Path)
    p.add_argument("--require",action="store_true",help="Fail unless all unseeded locks are within 3 pixels")
    args=p.parse_args()
    samples=json.loads((args.fixture/"real_live_r7_calibration.json").read_bytes())["samples"]
    report=[]
    for frame in samples:
        with Image.open(args.fixture/frame["file"]) as im:
            rgb=np.asarray(im.convert("RGB"))
        for m,truth in ((args.patch,"true_pos_in_patch"),(args.full,"true_pos_full_map")):
            times=[];poses=[]; follow=[]
            scale=args.nominal or frame["scale"]
            pix=rgb
            if args.bgra:
                pix=np.empty((*rgb.shape[:2],4),dtype=np.uint8)
                pix[:,:,:3]=rgb[:,:,::-1];pix[:,:,3]=255
            for _ in range(args.trials):
                with Tracker(args.core,m,scale=scale,rotation=math.nan if args.auto_angle else 0.) as tr:
                    if args.nominal:
                        f=tr.lib.gt_set_scale_search
                        f.argtypes=[c.c_void_p,I];f.restype=I
                        tr._call("gt_set_scale_search",1)
                    def track(t,flag,status):
                        if not args.bgra:
                            return tr.track(pix,t,flags=flag)
                        v=_Pose();h,w=pix.shape[:2]
                        tr._call("gt_track",pix.ctypes.data_as(c.POINTER(B)),w,h,pix.strides[0],GT_BGRA8,t,flag,c.byref(v))
                        return v if v.status==status else None
                    start=time.perf_counter_ns()
                    pose=track(.1,GT_GLOBAL_ONLY,2)
                    times.append((time.perf_counter_ns()-start)/1e6)
                    if pose and args.follow:
                        locals_=[track(.1+i/30.,GT_LOCAL_ONLY,1) for i in range(1,args.follow+1)]
                        errors=[math.dist((v.x,v.y),frame[truth]) for v in locals_ if v and v.status==1]
                        follow.append({"lost":args.follow-len(errors),"frames":args.follow,
                            "max_error_px":max(errors,default=None)})
                poses.append(None if not pose else {"status":pose.status,"xy":[pose.x,pose.y],"ncc":pose.score,"scale":pose.scale,"rotation":pose.rotation,
                                                    "error_px":math.dist((pose.x,pose.y),frame[truth])})
            report.append({"frame":frame["file"],"map":"patch" if truth.endswith("patch") else "full",
                           "scale":scale,"truth":frame[truth],"trials":poses,"ms":times,
                           "median_ms":statistics.median(times),"static_local_follow":follow})
    result={"scope":"Linux in-memory C ABI; cold; no seed", "bgra":args.bgra,"auto_angle":args.auto_angle,"scale_search":bool(args.nominal), "samples":report,
            "passes":all(all(x and x["status"]==2 and x["error_px"]<=3 for x in r["trials"]) for r in report)}
    out=json.dumps(result,indent=2)
    if args.out:args.out.write_text(out+"\n",encoding="utf-8")
    print(out)
    return int(args.require and not result["passes"])

if __name__=="__main__": raise SystemExit(main())
