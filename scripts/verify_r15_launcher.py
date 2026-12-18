#!/usr/bin/env python3
"""Real launcher HTTP -> shared native display parser + config writer; all writes disposable.
Also reruns R14's whole prior sample/status/SQL reset regression (no game, Windows or UAC).
"""
from argparse import ArgumentParser
from contextlib import contextmanager
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tests"))
import r11_launcher_e2e as previous
import r14_launcher_e2e


@contextmanager
def launch(root, series, atlas, env):
    proc=subprocess.Popen([sys.executable,"-B",str(root/"launcher.py"),"--no-browser",
                           "--series",str(series),"--map",str(atlas)],cwd=root,env=env,
                          stdout=subprocess.PIPE,text=True)
    try:
        url=urlsplit(proc.stdout.readline().strip())
        assert url.hostname=="127.0.0.1" and len(url.fragment)>30
        def call(op, expected=200, **fields):
            conn=HTTPConnection("127.0.0.1",url.port,timeout=120)
            try:
                conn.request("POST","/api",json.dumps({"op":op,**fields}),headers={"Origin":"http://"+url.netloc,
                    "Content-Type":"application/json","X-TG-Session":url.fragment})
                reply=conn.getresponse();data=json.loads(reply.read());assert reply.status==expected,(reply.status,data)
                return data
            finally: conn.close()
        yield call
    finally:
        proc.terminate();proc.wait(timeout=10);proc.stdout.close()


def verify(opts):
    if os.name=="nt":
        raise ValueError("This test only drives a portable catalog test executable, never a live Windows guide.")
    defaults=dict(overlay_opacity=95,hud_scale=100,auto_hide_menus=True)
    custom=dict(overlay_opacity=63,hud_scale=111,auto_hide_menus=False)
    with tempfile.TemporaryDirectory(prefix="R15 loopback ") as temp:
        root=Path(temp);series,atlas=previous.prepare(root,opts);local=root/"isolated-state";local.mkdir()
        env={**os.environ,"TG_R4_PROBE_LOCAL":str(local),"TG_R4_PROBE_CONFIG":str(root),"LOCALAPPDATA":str(local),
             "LD_LIBRARY_PATH":str(root),"PYTHONDONTWRITEBYTECODE":"1"}
        path=root/"config.json"
        base={"format_version":1,"nav_mode":"up_graph","theme":"itto","r15_preserve":"yes"}
        path.write_text(json.dumps(base),encoding="utf8")
        with launch(root,series,atlas,env) as call:
            state=call("state");rev=state["revision"];assert not state["warning"]
            assert sum(p["available"] for p in state["parts"])==(28 if opts.series else 1)
            for k,v in defaults.items():assert state[k]==v
            for fields in (dict(custom,overlay_opacity=59),dict(custom,hud_scale=115.0),
                           dict(custom,auto_hide_menus="on"),dict(custom,path="config.json")):
                call("display-prefs",400,revision=rev,**fields)
            assert json.loads(path.read_text())==base
            saved=call("display-prefs",revision=rev,**custom)
            assert all(saved[k]==v for k,v in custom.items())
            assert json.loads(path.read_text())=={**base,**custom}
        with launch(root,series,atlas,env) as call:
            snap=call("state")
            assert snap["revision"]!=rev and all(snap[k]==v for k,v in custom.items())
            call("display-prefs",400,revision=rev,**defaults)
            assert json.loads(path.read_text())=={**base,**custom}
            call("display-prefs",revision=snap["revision"],**defaults)
            assert json.loads(path.read_text())=={**base,**defaults}
            assert snap["parts"]==state["parts"] and snap["official_progress"]==state["official_progress"]
        assert not list(local.rglob("*.sqlite*")), "no progress write expected for display changes"
    print("PASS R15 actual launcher.py x2: source validation, strict/reversible prefs, preserved unrelated keys, cold reopen, no progress writes.")

def browser(page,origin,active):
    r14_launcher_e2e.browser(page,origin,active)
    page.click("#more")
    page.locator("#overlay_opacity").focus(); page.keyboard.press("Home")
    page.wait_for_function("document.querySelector('#opacity_value').textContent==='60%' && !document.querySelector('#overlay_opacity').disabled")
    page.locator("#hud_scale").focus(); page.keyboard.press("End")
    page.wait_for_function("document.querySelector('#scale_value').textContent==='115%' && !document.querySelector('#hud_scale').disabled")
    page.uncheck("#auto_hide_menus")
    page.click("#displayDefaults")
    page.wait_for_function("document.querySelector('#opacity_value').textContent==='95%' && document.querySelector('#auto_hide_menus').checked && document.querySelector('#hud_scale').value==='100'")
    page.click("#drawer .close")
    print("PASS R15 Chromium sliders / checkbox / reset against local native test binary.")

if __name__=="__main__":
    # The inherited suite accepts additional --chromium, --screenshots and --report options.
    p=ArgumentParser(add_help=False);p.add_argument("--probe",type=Path,required=True)
    p.add_argument("--fixtures",type=Path,required=True);p.add_argument("--series",type=Path)
    opts,_=p.parse_known_args();verify(opts)
    previous.main(r14_launcher_e2e.api,browser)
