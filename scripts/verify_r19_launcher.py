#!/usr/bin/env python3
"""R19 real launcher on loopback + native portable config/catalog; no external URLs fetched."""
import argparse
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
from verify_r15_launcher import launch, previous

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for key in ("probe", "fixtures", "series", "report"):
        p.add_argument("--"+key,type=Path,required=True)
    args=p.parse_args()
    if os.name=="nt":
        raise ValueError("Linux test probe only, not the production game companion")
    display=dict(overlay_opacity=95,hud_scale=100,auto_hide_menus=True)
    with TemporaryDirectory(prefix="R19 loopback ") as temp:
        root=Path(temp)
        series,atlas=previous.prepare(root,args)
        local=root/"isolated"
        local.mkdir()
        config=root/"config.json"
        baseline=dict(format_version=1,keep="on",theme="itto")
        config.write_text(json.dumps(baseline),encoding="utf8")
        env={**os.environ,"TG_R4_PROBE_LOCAL":str(local),"TG_R4_PROBE_CONFIG":str(root),
             "LOCALAPPDATA":str(local),"LD_LIBRARY_PATH":str(root),"PYTHONDONTWRITEBYTECODE":"1"}
        with launch(root,series,atlas,env) as call:
            before=call("state"); rev=before["revision"]
            assert before["allow_capture"] is False and before["show_part_chain"] is True
            assert len(before["parts"])==28 and before["scope"]=="real"
            for r in before["parts"]:
                assert r["video_url"]==f"https://www.bilibili.com/video/BV1BMgj6MEz4?p={r['number']}",r
            call("display-prefs",400,revision=rev,**display,allow_capture=1,show_part_chain=False)
            call("display-prefs",400,revision=rev,**display,allow_capture=True,show_part_chain="off")
            assert json.loads(config.read_bytes())==baseline
            after=call("display-prefs",revision=rev,**display,allow_capture=True,show_part_chain=False)
            assert after["allow_capture"] is True and after["show_part_chain"] is False
        with launch(root,series,atlas,env) as call:
            loaded=call("state")
            assert loaded["allow_capture"] is True and loaded["show_part_chain"] is False
            assert loaded["parts"]==before["parts"]
            call("display-prefs",400,revision=rev,**display,allow_capture=False,show_part_chain=True)
            legacy=dict(display,overlay_opacity=92)
            saved=call("display-prefs",revision=loaded["revision"],**legacy)
            assert saved["allow_capture"] is True and saved["show_part_chain"] is False
            assert json.loads(config.read_bytes())=={**baseline,**legacy,"allow_capture":True,"show_part_chain":False}
            demo=call("switch",revision=loaded["revision"],scope="demo")
            assert demo["scope"]=="demo" and all(not r["video_url"] for r in demo["parts"])
        assert not list(local.rglob("*.sqlite*"))
    report=dict(passed=True,genuine_parts=28,cold_reopen=True,strict_types=True,
                old_display_request_preserves_new_fields=True,stale_revision_rejected=True,
                demo_video_hidden=True,no_progress_writes=True,
                scope="Linux loopback + portable native probe; no external URL opened")
    args.report.write_text(json.dumps(report,ensure_ascii=False,indent=2)+"\n",encoding="utf8")
    print(json.dumps(report, ensure_ascii=False))
if __name__=="__main__":
    main()
