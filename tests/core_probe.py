#!/usr/bin/env python3
"""Independent native L1 replay probe. Generates its own texture and exact truth."""
import argparse
import ctypes as C
import json
import math
from pathlib import Path
import platform
import statistics
import subprocess
import tempfile
import time

import numpy as np
from PIL import Image, ImageDraw


class Pose(C.Structure):
    _fields_ = [(n, C.c_double) for n in ("x", "y", "heading", "score", "scale", "rotation")] + [
        ("layer", C.c_int32), ("status", C.c_int32)
    ]


def texture(seed, side=864):
    rng = np.random.default_rng(seed)
    total = np.zeros((side, side), np.float32)
    for step, weight in ((13, .30), (39, .27), (96, .19), (210, .13), (432, .11)):
        v = rng.integers(0, 256, (step, step), np.uint8)
        total += weight * np.asarray(Image.fromarray(v).resize((side, side), Image.Resampling.BICUBIC), dtype=np.float32)
    gray = Image.fromarray(np.uint8(np.clip(30 + .82 * total, 0, 255)))
    draw = ImageDraw.Draw(gray)
    for _ in range(24):
        xy = rng.integers(12, side - 13, size=(6, 2))
        draw.line([tuple(p) for p in xy], fill=int(rng.integers(55, 180)), width=int(rng.integers(1, 4)))
    return gray


def bilinear(img, x, y, side):
    a = np.arange(side, dtype=np.float64) - side // 2
    gx, gy = x + a, y + a
    ix, iy = np.floor(gx).astype(int), np.floor(gy).astype(int)
    fx, fy = gx - ix, (gy - iy)[:, None]
    v = (1 - fy) * ((1-fx)*img[iy[:, None], ix] + fx*img[iy[:, None], ix+1])
    return v + fy * ((1-fx)*img[iy[:, None]+1, ix] + fx*img[iy[:, None]+1, ix+1])


def prepare(img, side, count, scenario, rng):
    samples = []
    x0, y0 = 420.0, 426.0
    c = np.arange(side) - side // 2
    xx, yy = np.meshgrid(c, c)
    radial = (xx / side) ** 2 + (yy / side) ** 2
    icon = (np.abs(np.sqrt((xx-.20*side)**2+(yy+.17*side)**2)-.125*side) <= max(1.5,.022*side))
    for i in range(count + 10):
        ctr = (x0+.57*i+.31*math.sin(i*.33), y0+.36*i+.37*math.sin(i*.21))
        raster = bilinear(img, *ctr, side)
        if scenario == "dim_weather_yellow":
            exposure = .74 + .08 * math.sin(i*.51)
            raster = raster*exposure + 18 + 5.0 * radial + rng.normal(0, .65, raster.shape)
        u = np.uint8(np.clip(np.rint(raster), 0, 255))
        # BGR map colors are mildly blue. Gold disk simulates a dynamic mission marker.
        pic = np.dstack([np.clip(u.astype(int)+8,0,255),u,np.clip(u.astype(int)-5,0,255)]).astype(np.uint8)
        if scenario == "dim_weather_yellow":
            pic[icon] = (15, 206, 244)
        pic = np.ascontiguousarray(pic)
        samples.append((pic, pic.ctypes.data_as(C.POINTER(C.c_uint8)), ctr))
    return samples


def bindings(name):
    lib = C.CDLL(str(name.resolve()))
    handle = C.c_void_p
    lib.gt_abi_version.restype = C.c_int32
    lib.gt_last_error.restype = C.c_char_p
    lib.gt_open.argtypes, lib.gt_open.restype = [C.c_char_p], handle
    lib.gt_seed.argtypes = [handle,C.c_double,C.c_double,C.c_int32,C.c_double]
    lib.gt_close.argtypes = [handle]
    lib.gt_track.argtypes = [handle,C.POINTER(C.c_uint8),C.c_int32,C.c_int32,C.c_int32,C.c_int32,C.c_double,C.c_int32,C.POINTER(Pose)]
    if lib.gt_abi_version() != 1:
        raise RuntimeError("unexpected ABI")
    return lib


def probe(lib, map_name, side, scenario, samples):
    h = lib.gt_open(bytes(map_name.resolve()))
    if not h:
        raise RuntimeError(lib.gt_last_error().decode(errors="replace"))
    try:
        obj = Pose()
        x0, y0 = samples[0][2]
        if lib.gt_seed(h,x0-.5,y0+.4,0,0.0) != 0:
            raise RuntimeError("failed to seed")
        durations, errors, lost = [], [], {}
        for j,(pic, ptr, truth) in enumerate(samples):
            t = (j+1)/8.0
            ns = time.perf_counter_ns()
            rc = lib.gt_track(h,ptr,side,side,pic.strides[0],3,t,1,C.byref(obj))
            dt = (time.perf_counter_ns()-ns)/1e6
            if rc != 0:
                raise RuntimeError(lib.gt_last_error().decode(errors="replace"))
            if j<10: continue
            durations.append(dt)
            if obj.status == 1 and obj.layer == 0 and math.isfinite(obj.x) and math.isfinite(obj.y):
                errors.append(math.dist((obj.x,obj.y),truth))
            else:
                s = str(obj.status)
                lost[s] = lost.get(s,0)+1
        pct=lambda a,p: round(float(np.percentile(a,p)),6) if a else None
        return {"side_px":side,"scenario":scenario,"frames":len(durations),"tracked":len(errors),
                "nonlocal_status_counts":lost,
                "mean_ms":round(statistics.mean(durations),6),"p50_ms":pct(durations,50),"p95_ms":pct(durations,95),
                "max_px":round(max(errors),6) if errors else None,"p95_px":pct(errors,95)}
    finally:
        lib.gt_close(h)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin", required=True, type=Path)
    p.add_argument("--frames", default=160, type=int)
    p.add_argument("--json", type=Path)
    a = p.parse_args()
    if not 20 <= a.frames <= 300:
        p.error("--frames must be in [20,300]")
    lib = bindings(a.bin / "libgtrack_core.so")
    tests=[]
    with tempfile.TemporaryDirectory(prefix="teyvat-l1-") as wd:
        w = Path(wd)
        map_name = w/"independent.gmap"
        img = texture(46309)
        img.save(w/"texture.png")
        subprocess.run([str((a.bin/"gmap-build").resolve()),"--output",str(map_name),"--pixels-per-meter","1",str(w/"texture.png")],check=True)
        ary = np.asarray(img,dtype=np.float32)
        for side in (96,240):
            for case in ("clean","dim_weather_yellow"):
                samples=prepare(ary,side,a.frames,case,np.random.default_rng(9931+side))
                tests.append(probe(lib,map_name,side,case,samples))
    result = {"machine":platform.machine(),"python":platform.python_version(),
              "scope":"local-only L1; normalizing, masking and pose bookkeeping included",
              "samples":tests}
    rendered = json.dumps(result,indent=2)
    if a.json: a.json.write_text(rendered+"\n",encoding="utf-8")
    print(rendered)


if __name__ == "__main__":
    main()
