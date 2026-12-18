#!/usr/bin/env python3
"""Independent Python C-ABI triage on the supplied R5 still images, not a Windows run."""
import argparse
from dataclasses import asdict
import json
import math
from pathlib import Path
import sys
import time
ROOT=Path(__file__).resolve().parents[1]
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--repo',type=Path,default=ROOT)
p.add_argument('--core',required=True,type=Path)
p.add_argument('--patch',required=True,type=Path)
p.add_argument('--atlas',required=True,type=Path)
p.add_argument('--fixture',required=True,type=Path)
p.add_argument('--scale',type=float,default=1.65)
p.add_argument('--output',type=Path)
p.add_argument('--auto-rotation',action='store_true')
a=p.parse_args()
sys.path.insert(0,str(a.repo.resolve()))
from learner.groute_learner.gtrack_binding import Tracker,GT_GLOBAL_ONLY,GT_LOCAL_ONLY
from PIL import Image
import numpy as np
frames=[("140",'minimap_140_p02_75s.png'),("184",'minimap_184_p02_75s.png'),
        ("snow",'minimap_140_p02_150s_snow_indoor.png')]
report=[]
def clean(x):
    return None if isinstance(x,float) and not math.isfinite(x) else x
for label,m,truth in [('patch',a.patch,(503,626)),('full',a.atlas,(503,4466))]:
 for fid,n in frames:
  with Image.open(a.fixture/n) as im: f=np.array(im.convert('RGB'))
  kinds=[("global",GT_GLOBAL_ONLY)]+([("seed_local",GT_LOCAL_ONLY)] if fid!="snow" else [])
  for op,flag in kinds:
   with Tracker(a.core,m,scale=a.scale,rotation=math.nan if a.auto_rotation else 0.) as t:
    if op=='seed_local': t.seed(*truth,0,t=0)
    start=time.perf_counter()
    v=t.track(f,.10,flags=flag)
    elapsed=(time.perf_counter()-start)*1000
    row={'map':label,'image':fid,'operation':op,'requested_scale':a.scale,
         'elapsed_ms':round(elapsed,3),'pose':{k:clean(s) for k,s in asdict(v).items()} if v else None,
         'position_error_px':round(math.dist((v.x,v.y),truth),5) if v and fid!='snow' else None}
    report.append(row); print(json.dumps(row,allow_nan=False),flush=True)
if a.output: a.output.write_text(json.dumps(report,indent=2)+"\n")
