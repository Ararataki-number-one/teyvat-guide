#!/usr/bin/env python3
"""Actual launcher.py → authenticated loopback → native catalog/SQLite → local Chromium.
No Windows process, browser session, actual user configuration or game is touched.
Uses the supplied fixture P02 or an explicitly supplied full series; never synthesizes an atlas.
"""
import argparse
import contextlib
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile
from urllib.parse import urlparse


ROOT = Path(__file__).resolve().parents[1]
TOTALS = {"chest":407, "oculus":145, "wingdrop":42, "mora":113, "spincrystal":18}
DIGEST = "98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db"


def prepare(root, opts):
    for file in ("launcher.py","launcher_tk.py"):
        shutil.copy2(ROOT/file,root/file)
    shutil.copytree(ROOT/"learner",root/"learner",ignore=shutil.ignore_patterns("__pycache__","tests","models"))
    shutil.copytree(ROOT/"examples/synthetic_three_p",root/"demo")
    shutil.copy2(opts.probe,root/"TeyvatGuide.exe")  # Linux ELF portable harness, not the Win64 executable
    shared=opts.probe.parent/"libgtrack_core.so"
    if shared.is_file(): shutil.copy2(shared,root/shared.name)
    if opts.series:
        target=root/"full-series"; target.mkdir()
        source=opts.series.resolve()
        doc=json.loads(source.read_text(encoding="utf-8"))
        shutil.copy2(source,target/"series.json")
        for part in doc["parts"]:
            if part.get("route"):
                name=part["route"]
                assert Path(name).name==name and name.endswith(".groute")
                shutil.copy2(source.parent/name,target/name)
        shutil.copy2(opts.fixtures/"official_collectibles.json",target/"official_collectibles.json")
        return target/"series.json",opts.fixtures.resolve()/"snezhnaya_7_0.gmap"
    d = root/"one-supplied-fixture"
    d.mkdir()
    for file in ("official_collectibles.json","P02_v4_tp.groute"):
        shutil.copy2(opts.fixtures/file,d/file)
    doc = json.loads((ROOT/"docs/catalog/BV1BMgj6MEz4.series.json").read_text())
    doc.update(map="snezhnaya_7_0.gmap", map_sha256=DIGEST)
    p = next(p for p in doc["parts"] if p["part"]==2)
    p.update(route="P02_v4_tp.groute",status="learned")
    (d/"series.json").write_text(json.dumps(doc),encoding="utf-8")
    return d/"series.json", opts.fixtures.resolve()/doc["map"]


def main(extra_api=None, extra_browser=None):
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--probe",required=True,type=Path)
    ap.add_argument("--fixtures",required=True,type=Path)
    ap.add_argument("--series",type=Path)
    ap.add_argument("--chromium",type=Path,help="Optional existing offline Chromium executable; otherwise only loopback/native is tested")
    ap.add_argument("--screenshots",type=Path)
    ap.add_argument("--report",type=Path,help="Write verified summary with no paths or session identifiers")
    opts=ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="R11 native launcher QA ") as d:
        root=Path(d); series,atlas=prepare(root,opts); local=root/"solo-progress"; local.mkdir()
        env={**os.environ,"TG_R4_PROBE_LOCAL":str(local),"TG_R4_PROBE_CONFIG":str(root),"LOCALAPPDATA":str(local),
             "LD_LIBRARY_PATH":str(root),"PYTHONDONTWRITEBYTECODE":"1"}
        proc=subprocess.Popen([sys.executable,"-B",root/"launcher.py","--no-browser","--series",series,"--map",atlas],
                              cwd=root,env=env,stdout=subprocess.PIPE,text=True)
        try:
            url=proc.stdout.readline().strip()
            parsed=urlparse(url); assert parsed.hostname=="127.0.0.1" and len(parsed.fragment)>30
            origin="http://"+parsed.netloc
            def post(op, **args):
                conn=HTTPConnection("127.0.0.1",parsed.port,timeout=120)
                try:
                    conn.request("POST","/api",body=json.dumps(dict(op=op,**args)),headers={"Origin":origin,
                                 "Content-Type":"application/json","X-TG-Session":parsed.fragment})
                    response=conn.getresponse(); return response.status,json.loads(response.read())
                finally: conn.close()
            def ok(op,**args):
                status,obj=post(op,**args); assert status==200,(status,obj);return obj
            snap=ok("state")
            assert not snap["warning"],snap["warning"]
            rev=snap["revision"]; stats=snap["official_progress"]
            assert {k:r["total"] for k,r in stats["categories"].items()}==TOTALS
            assert stats["completed"]==0 and not snap["can_reset_official"]
            active=sum(p["available"] for p in snap["parts"])
            assert len(snap["parts"])==28 and (not opts.series or active==28)
            assert snap["navigation_mode"]=="up_graph"
            assert post("navigation-mode",revision=rev,navigation_mode="--config")[0]==400
            for mode in ("terrain_guess","video","up_graph"):
                assert ok("navigation-mode",revision=rev,navigation_mode=mode)["navigation_mode"]==mode
                assert json.loads((root/"config.json").read_text())["nav_mode"]==mode
            if extra_api:
                extra_api(post, ok, snap)
                rev=ok('state')['revision']
            # One real P02 route edit creates schema. Seed official clicks only in the discarded test DB.
            token=ok("prepare",part=2,revision=rev)["confirm"]
            snap=ok("mark",part=2,confirm=token,revision=rev)
            route_before=snap["parts"]; assert route_before[0]["completed"]>0
            path=local/"progress.sqlite"; assert path.is_file()
            def insert(row):
                with contextlib.closing(sqlite3.connect(path)) as db,db:
                    db.execute("INSERT INTO official_progress_v1 VALUES (?,?,?,?)",row)
            insert((DIGEST,107686,1,100))
            insert(("f"*64,107686,1,100))
            with contextlib.closing(sqlite3.connect(path)) as db:
                route_sql=db.execute("SELECT * FROM progress_v1 ORDER BY route,id").fetchall()
                focus_sql=db.execute("SELECT * FROM series_focus_v2 ORDER BY scope").fetchall()
            stale=ok("prepare-official-reset",revision=rev)["confirm"]
            with contextlib.closing(sqlite3.connect(path)) as db,db:
                db.execute("UPDATE official_progress_v1 SET updated_at=101 WHERE map_sha256=?", (DIGEST,))
            assert post("reset_official",confirm=stale,revision=rev)[0]==400
            assert post("reset_official",confirm="nothing",revision=rev)[0]==400
            assert post("prepare-official-reset",revision="stale")[0]==400
            errors=[]; external=[]
            if opts.chromium:
                from playwright.sync_api import sync_playwright
                from r5_player_browser import check_layout
                with sync_playwright() as pw:
                    b=pw.chromium.launch(executable_path=str(opts.chromium),headless=True,args=["--no-sandbox",
                        "--disable-sync","--disable-background-networking","--disable-component-update","--disable-gpu"])
                    page=b.new_page(viewport={"width":1280,"height":900},reduced_motion="reduce")
                    def isolate(route):
                        if route.request.url.startswith(origin+"/"): route.continue_()
                        else: external.append(route.request.url);route.abort()
                    page.route("**/*",isolate)
                    page.on("pageerror",lambda err:errors.append(str(err)))
                    page.goto(url)
                    page.wait_for_selector("#resetOfficial:enabled",timeout=90000)
                    assert page.locator(".category").count()==5
                    assert page.locator(".category h3").all_text_contents()==["宝箱","冰神瞳","影生翼滴","摩拉","玉帛"]
                    assert page.locator(".category progress").first.get_attribute("aria-label")=="宝箱：已收集 1，共 407，剩余 406"
                    assert page.locator("#navigation_mode").input_value()=="up_graph"
                    if extra_browser:
                        extra_browser(page, origin, active)
                    page.click("#more")
                    page.select_option("#navigation_mode","terrain_guess")
                    page.wait_for_function("document.getElementById('navigation_mode').value==='terrain_guess' && !document.getElementById('navigation_mode').disabled")
                    assert ok("state")["navigation_mode"]=="terrain_guess"
                    page.click("#drawer .close")
                    assert not page.locator("#adminLaunch").is_visible()  # Linux
                    assert page.locator("#ushiMood").get_attribute("src")=="/ushi_happy.png"
                    assert page.locator(".brand .seal").bounding_box()["width"]==48
                    assert page.locator(".sunrise img").evaluate("e=>e.naturalWidth") == 420
                    height=page.locator(".hero").bounding_box()["height"]; assert 250<=height<=290, height
                    art=page.locator(".sunrise img").bounding_box()
                    assert min(art["height"],art["width"])>=250,art
                    assert page.locator("#beetle").evaluate("e=>e.complete && e.naturalWidth===192 && getComputedStyle(e).transitionDuration==='0s'")
                    if opts.screenshots:
                        opts.screenshots.mkdir(parents=True,exist_ok=True)
                        page.screenshot(path=opts.screenshots/"r11-launcher-wide.png")
                    check_layout(page,[320,390,510,710,711,810,811,920,1024,1280])
                    page.click("[data-theme-pick=minimal]")
                    page.wait_for_selector("body[data-theme=minimal]")
                    assert all(not page.locator(s).is_visible() for s in (".sunrise img","#beetle","#ushiMood",".seal"))
                    check_layout(page,[320,510,710,811,1280])
                    page.click("[data-theme-pick=itto]")
                    page.wait_for_selector("body[data-theme=itto]")
                    page.click("#resetOfficial"); page.wait_for_selector("#officialConfirm[open]")
                    assert "28 集视频路线进度不受影响" in page.inner_text("#officialConfirm")
                    page.click("#officialConfirm [data-close]")
                    assert ok("state")["official_progress"]["completed"]==1
                    page.click("#resetOfficial"); page.click("#officialSubmit")
                    page.wait_for_selector("#resetOfficial:disabled",timeout=90000)
                    assert page.locator(".category progress").first.get_attribute("aria-label")=="宝箱：已收集 0，共 407，剩余 407"
                    assert not errors and not external,(errors,external)
                    b.close()
            else:
                print("No browser requested: no rendered pixels or browser interaction claimed.")
                permit=ok("prepare-official-reset",revision=rev)["confirm"]
                after=ok("reset_official",confirm=permit,revision=rev)
                assert after["official_progress"]["completed"]==0
                assert post("reset_official",confirm=permit,revision=rev)[0]==400
            after=ok("state"); assert after["parts"]==route_before and not after["can_reset_official"]
            with contextlib.closing(sqlite3.connect(path)) as db:
                assert route_sql==db.execute("SELECT * FROM progress_v1 ORDER BY route,id").fetchall()
                assert focus_sql==db.execute("SELECT * FROM series_focus_v2 ORDER BY scope").fetchall()
                assert db.execute("SELECT * FROM official_progress_v1").fetchall()==[("f"*64,107686,1,100)]
            print("PASS launcher.py actual loopback + portable native catalog/SQLite:",
                  "true category totals 407/145/42/113/18, stale revision blocked,",
                  "confirmed reset left route, focus and unrelated atlas untouched. Windows UI not executed.")
            if opts.chromium: print("Chromium responsive/mood/progress checks passed; hero height", height)
            if opts.report:
                opts.report.write_text(json.dumps({"passed":True,"entrypoint":"launcher.py --no-browser",
                    "transport":"capability-bound loopback HTTP","native":"portable C++ catalog using SQLite WAL",
                    "available_main_parts":active,"listed_main_parts":len(snap["parts"]),
                    "official_total":stats["total"],"category_totals":TOTALS,"official_seeded":1,
                    "stale_pin_revision_rejected":True,"wrong_source_revision_rejected":True,
                    "unguarded_reset_rejected":True,"official_completed_after_reset":after["official_progress"]["completed"],
                    "p02_completed_unchanged":route_before[0]["completed"],"all_part_counts_unchanged":True,
                    "route_sql_rows_and_focus_unchanged":True,"foreign_map_row_preserved":True,
                    "disposable_progress":True,"chromium_rendered":bool(opts.chromium),"win32_executed":False
                },indent=2)+"\n",encoding="utf-8")
        finally:
            proc.terminate();proc.wait(timeout=10)

if __name__=="__main__":
    main()
