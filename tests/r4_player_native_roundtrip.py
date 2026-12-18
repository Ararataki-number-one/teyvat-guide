#!/usr/bin/env python3
"""Loopback launcher ↔ real C++ catalog/progress. No Windows or game is run."""
from __future__ import annotations

import argparse
import http.client
import json
from pathlib import Path
import shutil
import sys
import tempfile
import threading
import time
from unittest import mock

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from learner import player
from r4_data_pack_test import prepared


def post(server, data):
    conn=http.client.HTTPConnection("127.0.0.1",server.server_port,timeout=55)
    try:
        conn.request("POST","/api",body=json.dumps(data).encode(),headers={
            "Content-Type":"application/json","Origin":server.origin,"X-TG-Session":server.token})
        response=conn.getresponse()
        return response.status,json.loads(response.read())
    finally:
        conn.close()


def passed(server,data):
    code,obj=post(server,data)
    assert code==200,(code,obj,data)
    return obj


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe",type=Path,required=True)
    parser.add_argument("--builder",type=Path,required=True)
    parser.add_argument("--demo",type=Path,required=True)
    a=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="R4 LIVE NATIVE QA ") as td:
        target=Path(td).resolve()
        live=target/"data"/"snezhnaya_7_0"
        live.mkdir(parents=True)
        doc,gmap=prepared(live,a.builder.resolve())
        series=live/"series.json"
        series.write_text(json.dumps(doc,ensure_ascii=False),encoding="utf-8")
        native=target/"tg-r4-probe"
        shutil.copy2(a.probe,native)
        shutil.copytree(a.demo,target/"demo")
        shim=target/"TeyvatGuide.exe"
        # Probe executes the exact R4 finder and native progress code. On the
        # ordinary Windows launch path only, a process-lifetime stub substitutes
        # for the Win32 capture/UI; it checks requested --part was forwarded.
        script=f'''#!{sys.executable}
import json, os, pathlib, subprocess, sys, time
here=pathlib.Path(__file__).parent
argv=sys.argv[1:]
args=[]
value_options={{"--series","--map","--part","--r4-mark-part","--r4-list-part","--expect-route"}}
skip={{"--theme","--auto-mark-mode"}}
i=0
while i<len(argv):
    flag=argv[i]; i+=1
    if flag in value_options:
        args.extend((flag,argv[i])); i+=1
    elif flag in skip:
        i+=1
    elif flag in ("--demo","--r4-status"):
        args.append(flag)
    elif flag not in ("--calibrate","--preview-roi"):
        sys.exit("unexpected launcher flag")
env=os.environ.copy()
env["TG_R4_PROBE_LOCAL"]=str(here/"local-data")
r=subprocess.run([str(here/"tg-r4-probe"),*args],env=env,capture_output=True)
if any(x.startswith("--r4-") for x in args):
    sys.stdout.buffer.write(r.stdout)
    sys.stderr.buffer.write(r.stderr)
    sys.exit(r.returncode)
if r.returncode:
    sys.exit(r.returncode)
(here/"requested.json").write_text(json.dumps(args),encoding="utf-8")
time.sleep(.8)
'''
        shim.write_text(script,encoding="utf-8"); shim.chmod(0o755)
        with mock.patch.object(player,"ROOT",target),mock.patch.object(player.core,"demo_series",lambda:target/"demo"/"series.json"):
            app=player.Player(series,gmap)
            with player.LocalServer(app) as server:
                t=threading.Thread(target=server.serve_forever,daemon=True)
                t.start()
                try:
                    live1=passed(server,{"op":"state"})
                    rev=live1["revision"]
                    assert len(live1["parts"])==28 and all(x["available"] for x in live1["parts"]),live1
                    p2=next(p for p in live1["parts"] if p["number"]==2)
                    assert p2["remaining"]>0
                    base={"revision":rev,"part":2}
                    lst=passed(server,{"op":"list",**base})
                    assert lst["number"]==2 and all(x["state"]=="pending" for x in lst["items"]),lst
                    assert post(server,{"op":"mark","confirm":"invalid",**base})[0]==400
                    confirm=passed(server,{"op":"prepare",**base})["confirm"]
                    live2=passed(server,{"op":"mark","confirm":confirm,**base})
                    p2=next(p for p in live2["parts"] if p["number"]==2)
                    assert p2["remaining"]==0 and p2["completed"]>0
                    assert post(server,{"op":"mark","confirm":confirm,**base})[0]==400
                    chosen=passed(server,{"op":"start","part":29,"revision":rev})
                    assert chosen["running"],chosen
                    deadline=time.monotonic()+2
                    while not (target/"requested.json").is_file() and time.monotonic()<deadline:
                        time.sleep(.02)
                    args=json.loads((target/"requested.json").read_text())
                    assert args[args.index("--part")+1]=="29",args
                    if app.native is not None: app.native.wait(timeout=3)
                    restart=passed(server,{"op":"state"})
                    assert next(p for p in restart["parts"] if p["number"]==2)["remaining"]==0
                    demo=passed(server,{"op":"switch","scope":"demo","revision":rev})
                    assert len(demo["parts"])==3 and all(x["completed"]==0 for x in demo["parts"]),demo
                    assert post(server,{"op":"list",**base})[0]==400
                    passed(server,{"op":"switch","scope":"real","revision":demo["revision"]})
                finally:
                    server.shutdown()
                    t.join(3)
    print("PASS loopback + actual tg-r4-probe: 28/28 fixture parts, list/mark/persist, P29 argv, replay rejection, demo isolation. No Win32 UI run.")


if __name__=="__main__":
    main()
