#!/usr/bin/env python3
"""Production browser assets + native Linux progress harness. No Windows GUI, capture or network."""
from __future__ import annotations
import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
from time import perf_counter
import threading
from unittest.mock import patch
from urllib.parse import urlsplit

from PIL import Image
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from learner import player
from learner.groute_learner.groute_io import sha256,write_archive
from learner.groute_learner.series_catalog import write_doc


def generate(path, builder):
    """A separate 28-part synthetic validation fixture; never written into the shipped product."""
    image_path = path / "synthetic.png"
    atlas = path / "synthetic.gmap"
    Image.frombytes("RGB",(320,240),random.Random(7631).randbytes(320*240*3)).save(image_path)
    subprocess.run([builder,"--output",atlas,"--pixels-per-meter","1",image_path],check=True,
                   capture_output=True,timeout=30)
    bvid = "BV1test00000"
    digest = sha256(atlas)
    doc = dict(format_version=1,bvid=bvid,title="Synthetic HTTP test only",
               map=atlas.name,map_sha256=digest,parts=[])
    for n in range(2,30):
        name = f"P{n:02d}.groute"
        title = f"合成测试 {n} 共2个(1-2)"
        doc["parts"].append(dict(part=n,role="main",title=title,route=name,status="learned"))
        xy = dict(layer=0,segment=0)
        route = dict(format_version=1,map=atlas.name,map_sha256=digest,
                     series=dict(bvid=bvid,part=n),title=title,source="synthetic",
                     waypoints=[dict(**xy,t=0,x=60,y=80),dict(**xy,t=5,x=90,y=90)],
                     points=[dict(**xy,t=2,x=75,y=85,kind="chest",id="a",hint="核对 <img data-fixture='not-dom'>",
                                  label=11,thumbnail=""),
                             dict(**xy,t=3,x=82,y=86,kind="chest",id="b",hint="另一个合成测试点。",
                                  label=12,thumbnail="")])
        write_archive(path/name,route,{})
    write_doc(doc,path/"series.json")
    return path/"series.json"


@contextmanager
def http(app):
    with player.LocalServer(app) as s:
        worker = threading.Thread(target=s.serve_forever,args=(.05,),daemon=True)
        worker.start()
        try:
            yield s
        finally:
            s.shutdown()
            worker.join(timeout=3)


def layout(page, shots, label, widths):
    for w,h in widths:
        page.set_viewport_size({"width":w,"height":h})
        assert page.evaluate("document.body.scrollWidth<=innerWidth"),w
        assert page.evaluate("""() => [...document.querySelectorAll('.card,.toolbar,.dock')].every(
            e => e.scrollWidth <= e.clientWidth + 1)"""),w
        if shots:
            page.screenshot(path=shots/f"{label}-{w}.png")


def ready(page, n):
    page.wait_for_function("""count => document.querySelectorAll('.card').length===count &&
        document.getElementById('main').getAttribute('aria-busy')==='false'""",arg=n,timeout=15000)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin",type=Path,required=True,help="Linux bin containing tg-r4-probe, demo and gmap-build")
    p.add_argument("--chromium",type=Path,required=True)
    p.add_argument("--screenshots",type=Path)
    args = p.parse_args()
    probe = args.bin.resolve()/"tg-r4-probe"
    shots = args.screenshots
    if shots:
        shots.mkdir(parents=True,exist_ok=True)
    errors, outside, starts = [], [], []
    real_popen = subprocess.Popen
    begin = perf_counter()

    class Tested(player.Player):
        def executable(self):
            return probe

    class Accepted:
        """The Linux harness reports selection then exits; it cannot open the Windows overlay."""
        returncode = None

        def wait(self,timeout):
            raise subprocess.TimeoutExpired("Windows not executed",timeout)

        def poll(self):
            return self.returncode

    def intercept(command,*a,**kw):
        if not isinstance(command,list) or not command or command[0] != str(probe) or "--part" not in command or "--theme" not in command:
            return real_popen(command,*a,**kw)
        assert not kw["shell"]
        starts.append(command[1:])
        # Test the actual probe's --part decoder, not its unsupported Windows-only presentation flags.
        query = command[:command.index("--theme")]
        result = subprocess.run(query,capture_output=True,timeout=15,check=True)
        assert json.loads(result.stdout)["current"] == int(command[command.index("--part")+1])
        return Accepted()

    with tempfile.TemporaryDirectory(prefix="R4 native player & 试用 ") as folder, sync_playwright() as pw:
        root = Path(folder)
        os.environ["TG_R4_PROBE_LOCAL"] = str(root/"progress")
        series = generate(root,probe.parent/"gmap-build")
        browser = pw.chromium.launch(executable_path=str(args.chromium),
                                     args=["--disable-gpu","--no-sandbox"])
        page = browser.new_page(viewport={"width":1366,"height":930}, reduced_motion="reduce")
        page.set_default_timeout(8500)
        page.on("pageerror",lambda e:errors.append(str(e)))
        page.on("console",lambda msg:errors.append(msg.text) if msg.type=="error" else None)
        def check_origin(req):
            # R5 decodes locally fetched WebPs using ephemeral object URLs.
            # Only same-page loopback blobs qualify; do not exempt foreign blobs.
            url = urlsplit(req.url.removeprefix("blob:"))
            if (url.scheme != "http" or url.hostname != "127.0.0.1" or not url.port
                    or (req.url.startswith("blob:") and url.netloc != urlsplit(page.url).netloc)):
                outside.append(req.url)
        page.on("request",check_origin)

        # First exercise the real launcher.py entry point, including the URL fragment handoff.
        proc = subprocess.Popen([sys.executable,"-B","launcher.py","--no-browser"],cwd=ROOT,
                                stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
        try:
            url = proc.stdout.readline().strip()
            assert url.startswith("http://127.0.0.1:")
            page.goto(url)
            ready(page,28)
            assert "#" not in page.url and "巡猎者木屋" in page.locator(".card").first.inner_text()
            assert "残香之引后续" in page.locator(".card").last.inner_text()
            assert "宝箱 19" in page.locator(".card").first.inner_text()
            assert "冰神瞳 7" in page.locator(".card").first.inner_text()
            assert page.locator("#start").is_disabled()
            assert page.locator(".card .mark:disabled").count() == 28
            layout(page,shots,"catalog",[(1366,930),(1024,768),(768,1000),(390,844),(320,650)])
            page.set_viewport_size({"width":1280,"height":870})
            page.fill("#keyword","凝露镇")
            assert page.locator(".card").count() == 4
            page.click("#group")
            assert page.locator(".region").count()==1
            page.fill("#keyword","P029")
            assert page.locator(".card").count()==1 and page.locator("#badge").inner_text()=="P29"
            page.locator(".card .text").click()
            assert "启圣之尘" in page.locator("#infoCaption").inner_text()
            page.keyboard.press("Escape")
            page.click("[data-filter=done]")
            assert page.locator("#empty").is_visible()
            page.click("#reset")
            assert page.locator(".card").count()==28
            page.click("#more")
            page.select_option("#theme","minimal")
            page.wait_for_selector("body[data-theme=minimal]")
            assert not page.locator(".sunrise").is_visible()
            page.keyboard.press("Escape")
            page.reload()
            ready(page,28)
            page.goto("about:blank")
            assert proc.wait(timeout=12)==0
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=5)

        # Status, progress writes, confirmation, list checks, reloads and selection use the native harness.
        app = Tested(series)
        with http(app) as srv, patch.object(player.subprocess,"Popen",intercept):
            page.goto(srv.url)
            ready(page,28)
            assert "0 / 56" in page.locator("#summary").inner_text(), page.locator("#warning").inner_text()
            assert not page.locator("#start").is_disabled()
            page.click(".card[data-part='29'] .choose")
            page.click(".card[data-part='29'] .text")
            page.wait_for_selector("#info[open]")
            assert "还剩 2 / 2" in page.locator("#infoCaption").inner_text()
            assert page.locator(".item.pending").count()==2 and page.locator("#items img").count()==0
            assert "<img" in page.locator("#items").inner_text()
            page.keyboard.press("Escape")
            page.click(".card[data-part='29'] .mark")
            page.click("#choices [data-close]")
            assert not (root/"progress").exists(), "Opening/canceling confirmation modified state"
            page.click(".card[data-part='29'] .mark")
            page.click("#confirm")
            page.wait_for_selector(".card[data-part='29'] .mark.done")
            assert "2 / 56" in page.locator("#summary").inner_text()
            page.click("[data-filter=done]")
            assert page.locator(".card").count()==1
            page.click("[data-filter=pending]")
            assert page.locator(".card").count()==27
            page.click("[data-filter=all]")
            page.click("#more")
            if shots:
                page.screenshot(path=shots/"settings.png")
            page.click("#demo")
            ready(page,3)
            assert "0 / 6" in page.locator("#summary").inner_text()
            assert "合成" in page.locator("#start").inner_text()
            layout(page,shots,"demo",[(1200,830),(390,844)])
            page.set_viewport_size({"width":1180,"height":860})
            page.click(".card[data-part='2'] .mark")
            page.click("#confirm")
            page.wait_for_selector(".card[data-part='2'] .mark.done")
            assert "2 / 6" in page.locator("#summary").inner_text()
            page.reload()
            ready(page,3)
            assert "2 / 6" in page.locator("#summary").inner_text()
            page.click(".card[data-part='2'] .text")
            page.wait_for_selector("#info[open]")
            assert page.locator(".item.completed").count()==2
            page.keyboard.press("Escape")
            page.click("#more")
            assert page.locator("#auto").is_disabled()
            page.click("#demo")
            ready(page,28)
            assert "2 / 56" in page.locator("#summary").inner_text()
            page.click(".card[data-part='9'] .choose")
            page.click("#more")
            page.select_option("#auto","core")
            ready(page,28)
            page.check("#preview")
            ready(page,28)
            page.keyboard.press("Escape")
            page.click("#start")
            ready(page,28)
            assert len(starts)==1 and starts[0] == ["--series",str(series),"--map",str(root/"synthetic.gmap"),
                "--part","9","--theme","itto","--auto-mark-mode","core","--calibrate"],starts
            assert page.locator("#start").is_disabled()
            assert app.native is not None
            app.native.returncode=0
            page.click("#refresh")
            ready(page,28)
            assert not page.locator("#start").is_disabled()
            assert "2 / 56" in page.locator("#summary").inner_text()
            assert not errors,errors
            assert not outside,outside
            browser.close()
        print(json.dumps({"passed":True,"title_cards":28,"widths":[1366,1024,768,390,320],
                          "native_test_cards":28,"native_demo_cards":3,
                          "isolated_persisted_completion":[29,2],"launch_selection":9,
                          "windows_overlay_executed":False,"external_requests":0,"page_errors":0,
                          "seconds":round(perf_counter()-begin,3)}))


if __name__ == "__main__":
    main()

