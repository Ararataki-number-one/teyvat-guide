#!/usr/bin/env python3
"""Independent angular sweep through shared-library ABI, not tracker internals."""
import argparse
import ctypes as C
import json
import math
from pathlib import Path
import subprocess
import tempfile

import numpy as np

from core_probe import Pose, bilinear, bindings, texture


def measure(bin_dir):
    lib = bindings(bin_dir / "libgtrack_core.so")
    handle, f64, u8 = C.c_void_p, C.c_double, C.POINTER(C.c_uint8)
    lib.gt_view_yaw.argtypes = (handle, C.POINTER(f64), C.POINTER(f64))
    lib.gt_view_yaw.restype = C.c_int32
    lib.gt_reset.argtypes = (handle,)
    dim, center = 240, (431.33, 375.27)
    img = texture(343256)
    source = bilinear(np.asarray(img,dtype=np.float64), *center, dim)
    g = np.arange(dim)-dim//2
    x,y = np.meshgrid(g,g)
    dist = np.hypot(x,y)
    polar = np.degrees(np.arctan2(x,-y)) % 360
    rng = np.random.default_rng(4051)
    compass = (np.abs((polar-214+180)%360-180) < 31) & (dist < 13)
    gold = np.abs(np.hypot(x-65,y+45)-13) < 2
    truth = np.arange(0,360,15)+5.4
    blank = []
    rows = []

    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        img.save(directory / "textured.png")
        subprocess.run([str((bin_dir/"gmap-build").resolve()), "--output",
                       str(directory/"textured.gmap"), str(directory/"textured.png")],
                       check=True,capture_output=True)
        t = lib.gt_open(bytes(directory/"textured.gmap"))
        if not t:
            raise RuntimeError(lib.gt_last_error().decode())
        def query():
            yaw, confidence = f64(999), f64(-1)
            assert lib.gt_view_yaw(t,C.byref(yaw),C.byref(confidence)) == 0
            return (yaw.value if math.isfinite(yaw.value) else None,confidence.value)
        def observe(frame, fmt=3):
            assert lib.gt_reset(t) == 0
            assert query() == (None,0.)
            assert lib.gt_seed(t,*center,0,0.) == 0
            assert query() == (None,0.)
            out = Pose()
            p = frame.ctypes.data_as(u8)
            assert lib.gt_track(t,p,dim,dim,frame.strides[0],fmt,.125,1,C.byref(out)) == 0
            yaw, c = query()
            return out, yaw, c
        try:
            for name in ("clean", "dim_noise_icon"):
                if name == "clean":
                    base = source
                else:
                    base = source*.81 + 10
                for angle in truth:
                    angular_distance = np.abs((polar-angle+180)%360-180)
                    mask = (angular_distance < 38) & (dist >= 21) & (dist < 90)
                    frame = np.repeat(base[:,:,None],3,axis=2)
                    tint = np.array([240,217,164]) if name=="clean" else np.array([250,225,155])
                    frame[mask] = .71*frame[mask]+.29*tint
                    frame[compass] = (248,248,248)
                    if name == "dim_noise_icon":
                        frame[gold] = (18,202,243)
                        frame += rng.normal(0,1.7,frame.shape)
                    pic = np.ascontiguousarray(np.uint8(np.clip(frame,0,255)))
                    result,yaw,confidence = observe(pic)
                    rows.append(dict(scenario=name, true=float(angle), yaw=yaw, confidence=confidence,
                                     angular_error=abs((yaw-angle+180)%360-180) if yaw is not None else None,
                                     heading=result.heading if math.isfinite(result.heading) else None,
                                     status=result.status, xy_error=math.dist((result.x,result.y),center) if result.status==1 else None))
            gray = np.ascontiguousarray(np.uint8(np.clip(source,0,255)))
            colored = np.repeat(gray[:,:,None],3,axis=2)
            colored[compass] = (248,248,248)
            blue = np.ascontiguousarray(np.uint8(np.rint(.78*colored+.22*np.array([240,217,164]))))
            opposing = colored.copy()
            a = np.abs((polar+180)%360-180)
            mask = ((a<36)|(a>144)) & (dist>=21) & (dist<90)
            opposing[mask] = np.uint8(np.rint(.71*opposing[mask]+.29*np.array([240,217,164])))
            for name,pic,fmt in (("gray",gray,1),("avatar_only",colored,3),("tinted_map_no_sector",blue,3),
                                 ("two_opposing_sectors",opposing,3),("lost_dark",np.zeros_like(gray),1)):
                pose,yaw,confidence = observe(pic,fmt)
                blank.append(dict(scenario=name,yaw=yaw,confidence=confidence,status=pose.status))
        finally:
            lib.gt_close(t)

    stats = {}
    for name in ("clean","dim_noise_icon"):
        part = [r for r in rows if r["scenario"]==name]
        found = [r["angular_error"] for r in part if r["angular_error"] is not None and r["status"]==1]
        stats[name] = dict(n=len(part), valid=len(found), median_deg=float(np.median(found)) if found else None,
                           p95_deg=float(np.percentile(found,95)) if found else None,
                           max_deg=max(found) if found else None)
    return dict(rows=rows,negative=blank,summary=stats)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin", type=Path,required=True)
    p.add_argument("--json", type=Path,required=True)
    a = p.parse_args()
    result = measure(a.bin)
    a.json.write_text(json.dumps(result,indent=2,allow_nan=False)+"\n",encoding="utf-8")
    print(json.dumps({k:result[k] for k in ("summary","negative")},indent=2))
    ok = all(d["valid"] == d["n"] and d["max_deg"] <= 15 for d in result["summary"].values())
    ok &= all(d["yaw"] is None and d["confidence"] == 0 for d in result["negative"])
    headings = [r["heading"] for r in result["rows"]]
    ok &= all(h is not None for h in headings)
    if all(h is not None for h in headings):
        ok &= max(headings)-min(headings)<3
    ok &= all(0 < r["confidence"] <= 1 for r in result["rows"])
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
