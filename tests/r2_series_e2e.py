#!/usr/bin/env python3
"""Real FFmpeg→C ABI→three independent route archives→canonical series→C++ check.

The clips are original synthetic frames with translated poses and distinctive
counter labels. None are frames from the target walkthrough. No network.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "tests/e2e")]
import fixture as base  # noqa: E402
from PIL import ImageDraw, ImageFont  # noqa: E402

BV = "BV1xx0000000"
# Explicit expected label mismatch in the third P ensures title reconciliation
# doesn't silently snap a learned point's label to a catalog expectation.
PARTS = (
    (1, "P1.mkv", (0,0), 21, "oculus", "冰神瞳", 23, (84,174,227), "ffv1"),
    (2, "P02.mp4", (20,12), 41, "wingdrop", "影生翼滴", 43, (135,112,220), "libx264"),
    (3, "P3-test.mkv", (-19,21), 61, "blueprint", "枪械蓝图", 64, (84,174,227), "ffv1"),
)


def check(ok, why):
    if not ok:
        raise AssertionError(why)


def run(cmd):
    r = subprocess.run(list(map(str,cmd)), cwd=ROOT, capture_output=True,
                       encoding="utf-8", errors="replace", timeout=240)
    if r.returncode:
        raise RuntimeError(f"{cmd[0]} returned {r.returncode}:\n{r.stdout}\n{r.stderr}")
    return r.stdout.strip()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def generate(root, bins):
    media = root/"videos"; media.mkdir(parents=True,exist_ok=False)
    maps = [base.atlas(6401),base.atlas(6402)]
    for name,image in zip(("surface.png","underground.png"),maps):
        image.save(root/name)
    gm=root/"series-demo.gmap"
    run([bins/"gmap-build","--output",gm,"--pixels-per-meter",1,root/"surface.png",root/"underground.png"])
    old_truth=base.truth
    rows=[];font=ImageFont.load_default(size=22)
    for part,name,(dx,dy),counter,kind,caption,expected,color,codec in PARTS:
        def translated(frame):
            truth=old_truth(frame)
            return truth if isinstance(truth,str) else (truth[0]+dx,truth[1]+dy,truth[2])
        base.truth=translated
        try:
            full=media/name
            profile=["-c:v","ffv1","-level","3","-pix_fmt","bgr0"] if codec=="ffv1" else [
                "-c:v","libx264","-crf","22","-pix_fmt","yuv420p"]
            cmd=["ffmpeg","-nostdin","-hide_banner","-v","error","-n","-f","rawvideo",
                 "-pix_fmt","rgb24","-s",f"{base.WIDTH}x{base.HEIGHT}","-r",str(base.FPS),
                 "-i","pipe:0",*profile,str(full)]
            with subprocess.Popen(cmd,stdin=subprocess.PIPE) as writer:
                for i in range(base.N):
                    im=base.scene(i,maps)
                    if not isinstance(translated(i),str):
                        d=ImageDraw.Draw(im)
                        d.rounded_rectangle((862,67,933,94),radius=4,fill="#142832")
                        d.text((879,67),f"{counter+(i>=14)+(i>=38):03d}",font=font,fill="white")
                        if (38<=i<=41):
                            # Additional colour cue; retain the caption as an
                            # independent source and don't reveal any truth coords.
                            d.line([(59,257),(59,280)],fill=color,width=2)
                    writer.stdin.write(im.tobytes())
                writer.stdin.close()
                check(writer.wait()==0,f"clip {part} failed")
            full.with_suffix(".srt").write_text(
                f"1\n00:00:01,000 --> 00:00:04,500\n点燃火把，打开宝箱。\n\n"
                f"2\n00:00:07,000 --> 00:00:10,000\n沿石壁拾取{caption}。\n\n"
                "3\n00:00:12,000 --> 00:00:15,000\n路过甜甜花，不要拾取。\n",encoding="utf-8")
        finally:
            base.truth=old_truth
        rows.append(dict(page=part,cid=1000+part,duration=16,
            part=f"合成第{part}段 共1个({counter+1})成就数{part} {caption}{expected}"))
    cat=root/"synthetic-pagelist.json"
    cat.write_text(json.dumps({"bvid":BV,"title":"R2 synthetic route cross-P test",
        "videos":3,"duration":48,"pages":rows},ensure_ascii=False),encoding="utf-8-sig")
    return gm,media,cat


def verify(bins,root):
    from learner.groute_learner.groute_io import read_archive
    gm,media,cat=generate(root,bins)
    dest=root/"output"; viewer=root/"series-review.html"
    box=[x for k,v in base.REGIONS.items() for x in ("--"+k,",".join(map(str,v)))]
    cmd=[sys.executable,"-B","-m","learner","learn-series",BV,"--catalog",cat,"--videos",media,
        "--parts","1-3","--map",gm,"--core",bins/"libgtrack_core.so","--fps","4",
        "--hwaccel","none",*box,"--telemetry","--review",viewer,"-o",dest]
    learned=run(cmd)
    m=dest/"series.json"; manifest=json.loads(m.read_text(encoding="utf-8"))
    check(manifest["bvid"]==BV and len(manifest["parts"])==3,"missing series metadata")
    rows=[]; archives=set(); first_xy=set()
    for entry,spec in zip(manifest["parts"],PARTS):
        part,name,(dx,dy),counter,kind,caption,expected,color,codec=spec
        check(entry["part"]==part and entry["route"],f"P{part} did not produce a route")
        path=dest/entry["route"]; doc,thumbs=read_archive(path)
        native=run([bins/"groute-check",path,gm])
        archives.add(digest(path))
        check(doc.get("series")=={"bvid":BV,"part":part} or
              (doc.get("series",{}).get("bvid")==BV and doc.get("series",{}).get("part")==part),
              f"P{part} route lacks identity")
        check(len(doc["points"])==2 and len(thumbs)==2,"wrong event or thumbnail count")
        check(len(doc["waypoints"])>=6,"insufficient waypoints")
        actual=[(p["kind"],p.get("label")) for p in doc["points"]]
        check(actual==[("chest",counter+1),(kind,counter+2)],f"P{part} learned wrong labels: {actual}")
        errors=[]
        for point in doc["points"]:
            frame=round(point["t"]*base.FPS)
            x,y,layer=base.truth(frame)
            errors.append(((point["x"]-x-dx)**2+(point["y"]-y-dy)**2)**.5)
            check(point["layer"]==layer,"wrong geometric layer")
        check(max(errors)<1.2,f"bad event pose {errors}")
        first_xy.add(tuple(round(doc["points"][0][k],2) for k in ("x","y")))
        missing=entry.get("reconciliation",{}).get("missing",{})
        unexpected=entry.get("reconciliation",{}).get("unexpected",{})
        if part<3:
            check(not any(missing.values()) and not any(unexpected.values()),f"P{part} wrongly disputed truth")
        else:
            check(missing.get(kind)==[expected] and unexpected.get(kind)==[counter+2],
                  f"P{part} must report title vs footage conflict, found {missing}; {unexpected}")
        rows.append(dict(part=part,route=entry["route"],input_codec=codec,
            point_labels=actual,waypoints=len(doc["waypoints"]),thumbnails=len(thumbs),
            max_position_error_px=max(errors),missing=missing,unexpected=unexpected,
            cpp_check=native))
    check(len(archives)==len(first_xy)==3,"outputs weren't independently learned")
    check(viewer.is_file(),"series reviewer not emitted")
    validator=bins/"tg-series-check"
    cpp=run([validator,m,gm])
    report=dict(scope="three synthetic parts; no real footage",manifest_part_count=3,
                parts=rows,cpp_series_check=cpp,map_sha256=digest(gm))
    (root/"metrics.json").write_text(json.dumps(report,indent=2,ensure_ascii=False)+"\n",encoding="utf-8")
    print(json.dumps(report,indent=2,ensure_ascii=False))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin",type=Path,required=True);p.add_argument("--output",type=Path,required=True)
    p.add_argument("--prepare-only",action="store_true")
    a=p.parse_args(); root=a.output.resolve()
    if root.exists() and any(root.iterdir()):
        p.error("--output must be new or empty")
    root.mkdir(parents=True,exist_ok=True)
    if a.prepare_only: generate(root,a.bin.resolve())
    else: verify(a.bin.resolve(),root)


if __name__=="__main__":
    main()
