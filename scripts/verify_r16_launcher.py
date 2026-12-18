#!/usr/bin/env python3
"""Real R16 launcher loopback, native Linux catalog/storage and two fresh processes.
Inputs are disposable copies of the authentic route.json geometry; no Windows gameplay."""
import argparse, json, os, tempfile, zipfile
from pathlib import Path
from verify_r15_launcher import launch, previous

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    for name in ("probe","fixtures","series","report"):
        ap.add_argument("--"+name,required=True,type=Path)
    a=ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="R16 scoped auto ") as tmp:
        root=Path(tmp); series,atlas=previous.prepare(root,a); isolated=root/"disposable-state"; isolated.mkdir()
        env={**os.environ,"TG_R4_PROBE_CONFIG":str(root),"TG_R4_PROBE_LOCAL":str(isolated),
             "LOCALAPPDATA":str(isolated),"LD_LIBRARY_PATH":str(root),"PYTHONDONTWRITEBYTECODE":"1"}
        config=root/"config.json"
        config.write_text(json.dumps({"auto_mark_mode":"all","hud_scale":107,"custom":"keep"}),encoding="utf8")
        def check(expected,new=None,allowed=True):
            with launch(root,series,atlas,env) as call:
                state=call("state")
                assert not state["warning"] and state["anchor_verified"] is allowed and state["manual_only"] is not allowed
                assert state["auto"]==expected and sum(p["available"] for p in state["parts"])==28
                if new:
                    row=call("settings",revision=state["revision"],theme="minimal",auto=new,preview=False)
                    assert row["auto"]==new and row["manual_only"] is False
        check("off","core");check("core","all");check("all","off");check("off","all")
        # Change only a single verified route.json byte stream (trailing whitespace),
        # keeping its ZIP metadata, art, manifest, IDs and full atlas geometrically valid.
        name=json.loads(series.read_bytes())["parts"][28]["route"]
        target=series.parent/name;temp=target.with_suffix(".tmp")
        with zipfile.ZipFile(target) as z,zipfile.ZipFile(temp,"w",zipfile.ZIP_STORED) as out:
            for member in z.namelist():
                raw=z.read(member);out.writestr(member,raw+b" " if member=="route.json" else raw)
        temp.replace(target);check("off",allowed=False)
        cfg=json.loads(config.read_bytes());assert cfg["hud_scale"]==107 and cfg["custom"]=="keep"
        assert not any(isolated.rglob("*.sqlite"))
        report=dict(passed=True,scope="Linux loopback + shared native policy/persistence, no Windows or game",
                    geometry="28 verified V4 route.json files, test archives",fresh_process_launches=5,
                    states=["off->core","core->all","all->off","off->all","one changed route => manual-only"],
                    unrelated_settings_preserved=True,progress_db_created=False)
        a.report.write_text(json.dumps(report,ensure_ascii=False,indent=2)+"\n",encoding="utf8");print(json.dumps(report))
if __name__=="__main__": main()
