#!/usr/bin/env python3
"""Headless Chromium QA on the supplied R5 data and the actual native storage CLI.

Only the Win32 overlay lifetime is simulated, by a separate cooperative pipe
child. Never opens a game, existing browser profile or user progress database.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
from unittest.mock import patch

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner import player
from r4_player_browser import http, ready


class PipeSignal:
    """Linux test-only stop seam. Not a Windows event implementation."""
    def __init__(self):
        self.token = secrets.token_hex(16)
        self.r, self.w = os.pipe()
        self.sends = self.closes = 0

    def send(self):
        self.sends += 1
        os.write(self.w, b'Q')

    def close(self):
        self.closes += 1
        os.close(self.r)
        os.close(self.w)


def check_layout(page, widths, listing=False):
    for width in widths:
        page.set_viewport_size({"width":width,"height":890 if width > 710 else 860})
        errors = page.evaluate("""listing => {
          const get = sel=>document.querySelector(sel);
          const issues=[];
          const visible = e=>Boolean(e && e.getClientRects().length);
          const collide = (a,b)=>{
            if(!visible(a)||!visible(b))return false;
            const x=a.getBoundingClientRect(),y=b.getBoundingClientRect();
            return x.left<y.right && x.right>y.left && x.top<y.bottom && x.bottom>y.top;
          };
          if (document.body.scrollWidth>innerWidth) issues.push('body');
          const selector= listing ? '#info,#items,.item,.item-meta,#listNote,#listFoot,.toggle' :
            '.card,.toolbar,.dock,.hero,.actions,.top .wrap,.controls,.progress,.tag,.place,.hero h1,.headline,.global,#next,#risk,.setting,.toolgrid';
          for (const el of document.querySelectorAll(selector))
            if(visible(el)&&el.scrollWidth>el.clientWidth+1)
              issues.push([el.id||el.className,el.scrollWidth,el.clientWidth]);
          for (const [a,b] of [['.brand','.actions'],['#title','#next'],['#ushi','#title'],
                 ['#ushi','#next'],['#ushi','.global'],['#summary','#globalCount'],['.selection','#start'],
                 ['#risk','#start'],['.selection','#stop'],['#explain','#track']])
            if (collide(get(a),get(b))) issues.push([a,b]);
          return issues;
        }""",listing)
        assert not errors, (width, errors)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, required=True, help="directory containing tg-r4-probe and demo/")
    parser.add_argument("--data", type=Path, default=ROOT / "data" / "snezhnaya_7_0")
    parser.add_argument("--chromium", type=Path, required=True)
    parser.add_argument("--screenshots", type=Path, default=ROOT / "docs" / "evidence")
    args = parser.parse_args()
    shots = args.screenshots
    shots.mkdir(parents=True,exist_ok=True)
    probe = args.bin.resolve() / "tg-r4-probe"
    original = subprocess.Popen
    starts, signals, errors, outside, thumbs = [], [], [], [], []
    widths = [320,360,390,410,411,420,440,500,550,551,630,680,700,710,711,780,920,921,1024,1025,1080,1150,1180,1181,1280,1366]

    class Tested(player.Player):
        def executable(self):
            return probe
        def make_stop(self):
            signal = PipeSignal()
            signals.append(signal)
            return signal
        def snapshot(self):
            snap = super().snapshot()
            if snap["running"]:
                snap["notice"] = "Linux 界面测试：仅模拟 Windows 引导进程，未启动游戏。"
            return snap

    def intercept(command, *a, **kw):
        if not (isinstance(command,list) and command and command[0] == str(probe)
                and "--part" in command and "--theme" in command):
            return original(command,*a,**kw)
        assert not kw["shell"] and command[-2:] == ["--stop-token",signals[-1].token]
        assert command[command.index("--auto-mark-mode")+1] == "off"
        checked = subprocess.run(command[:command.index("--theme")],capture_output=True,check=True,timeout=30)
        requested = int(command[command.index("--part")+1])
        assert json.loads(checked.stdout)["current"] == requested
        starts.append(requested)
        rd = signals[-1].r
        return original([sys.executable,"-B","-c",
            "import os,sys; sys.exit(0 if os.read(int(sys.argv[1]),1)==b'Q' else 2)",str(rd)],
            pass_fds=(rd,),**kw)

    with tempfile.TemporaryDirectory(prefix="TG-R5-check-") as tmp, sync_playwright() as pw:
        os.environ["TG_R4_PROBE_LOCAL"] = str(Path(tmp)/"progress")
        os.environ.pop("LOCALAPPDATA", None)
        app = Tested(args.data.resolve()/"series.json")
        app.auto = "all"  # confirm supplied data stays manual despite stale settings
        browser = pw.chromium.launch(executable_path=str(args.chromium.resolve()), headless=True,
                          args=["--disable-gpu","--disable-background-networking","--disable-sync","--no-sandbox"])
        page = browser.new_page(viewport={"width":1280,"height":890},reduced_motion="reduce")
        page.set_default_timeout(25000)
        page.on("pageerror",lambda exc: errors.append(str(exc)))
        page.on("console",lambda msg: errors.append(msg.text) if msg.type=="error" else None)
        page.on("request",lambda req: thumbs.append(req.post_data_json["id"]) if req.url.endswith("/api/thumb") else None)
        def shot(name):
            page.screenshot(path=shots / f"r5-launcher-{name}.png")
        def settle():
            ready(page,28)
        def wait_items():
            page.wait_for_selector("#info.listing[open] .item.pending")
            page.wait_for_function("""() => document.querySelectorAll('#items img').length >= 3 &&
                [...document.querySelectorAll('#items img')].every(img=>img.naturalWidth===480 && img.naturalHeight===270)""")
        with http(app) as srv, patch.object(player.subprocess,"Popen",intercept):
            def isolate(route):
                if route.request.url.startswith(srv.origin+"/"):
                    route.continue_()
                else:
                    outside.append(route.request.url)
                    route.abort()
            page.route("**/*",isolate)
            page.goto(srv.url)
            settle()
            print("Loaded",page.locator("#summary").inner_text(),page.locator("#warning").inner_text(),flush=True)
            assert "0 / 448" in page.locator("#summary").inner_text()
            assert page.locator("#edition").inner_text()=="至冬 7.0"
            assert "0 P" in page.locator("#explain").inner_text() and "R4" not in page.locator("body").inner_text()
            assert page.locator("#risk").is_visible() and page.locator("#start").is_enabled()
            assert "宝箱 14" in page.locator(".card").first.inner_text() and not thumbs
            assert "挑一条" in page.locator("#ushi").inner_text()
            check_layout(page,widths)
            print("Desktop and narrow layout passed",flush=True)
            page.set_viewport_size({"width":1280,"height":890})
            page.click("[data-theme-pick=minimal]")
            settle()
            assert not page.locator(".sunrise").is_visible()
            check_layout(page,widths)
            page.set_viewport_size({"width":1280,"height":890})
            page.click("[data-theme-pick=itto]")
            settle()
            page.click("#more")
            assert page.locator("#auto").is_disabled() and not page.locator("#maintenance").evaluate("e=>e.open")
            page.click("#maintenance summary")
            assert page.locator("#import").is_visible()
            page.keyboard.press("Escape")
            page.fill("#keyword","P29")
            assert page.locator("#badge").inner_text()=="P29"
            page.click("#next")
            assert page.locator("#badge").inner_text()=="P02"
            assert not starts and not (Path(tmp)/"progress").exists()
            page.click(".card[data-part='3'] .mark")
            page.click("#confirm")
            settle()
            assert page.locator("[data-status=done]").count()==1
            page.click(".card[data-part='2'] .text")
            wait_items()
            first_count=len(thumbs)
            assert 1<=first_count<26 and "p02_026" not in thumbs,thumbs
            assert page.locator(".item .stamp").first.inner_text()=="00:12"
            assert "标题：宝箱 19" in page.locator("#listNote").inner_text()
            page.locator(".item .toggle").first.click()
            settle()
            wait_items()
            assert page.locator(".item.completed").count()==1 and "17 / 448" in page.locator("#summary").inner_text()
            page.locator(".item .toggle").first.click()
            settle()
            assert page.locator(".item.completed").count()==0
            page.locator(".item .toggle").first.click()
            settle()
            wait_items()
            page.wait_for_selector("#toast",state="hidden")
            shot("checklist")
            check_layout(page,[320,420,550,551,710,711,1280],True)
            page.locator(".thumb").last.scroll_into_view_if_needed()
            page.wait_for_function("() => document.querySelector('.item:last-child img')?.naturalWidth===480")
            assert "p02_026" in thumbs
            page.locator(".thumb").last.click()
            assert page.locator(".item.expanded").count()==1
            page.keyboard.press("Escape")
            page.evaluate("window.scrollTo(0,0)")
            assert page.locator("[data-status=doing]").count()==1
            assert page.locator("[data-status=fresh]").count()==26
            assert "17 个" in page.locator("#ushi").inner_text()
            shot("home")
            page.set_viewport_size({"width":420,"height":860})
            shot("narrow")
            print("Real list and isolated completion passed; visible WebPs",first_count,flush=True)
            page.click("#start")
            settle()
            assert page.locator("#stop").is_enabled() and page.locator(".card .mark:enabled").count()==0
            assert page.locator(".card .text:enabled").count()==0
            assert page.locator(".card .choose:enabled").count()==0
            assert "模拟 Windows" in page.locator("#toast").inner_text()
            page.set_viewport_size({"width":1280,"height":890})
            shot("running")
            page.fill("#keyword","P29")
            assert page.locator("#badge").inner_text()=="P02"
            check_layout(page,[420,550,710,1280])
            page.fill("#keyword","")
            page.click("#stop")
            settle()
            assert starts==[2] and signals[0].sends==signals[0].closes==1 and app.native is None
            assert page.locator("#start").is_enabled()
            page.click(".card[data-part='2'] .text")
            wait_items()
            page.click("#resetPart")
            page.wait_for_selector("#choices:not([hidden])")
            page.click("#choices [data-close]")
            assert "17 / 448" in page.locator("#summary").inner_text()
            page.click(".card[data-part='2'] .text")
            wait_items()
            page.click("#resetPart")
            page.click("#confirm")
            settle()
            assert "16 / 448" in page.locator("#summary").inner_text()
            page.reload()
            settle()
            assert "16 / 448" in page.locator("#summary").inner_text()
            assert page.locator(".card[data-part='3'][data-status=done]").count()==1
            page.click("#more")
            page.click("#demo")
            ready(page,3)
            assert "0 / 6" in page.locator("#summary").inner_text()
            for n in range(1,4):
                page.click(f".card[data-part='{n}'] .mark")
                page.click("#confirm")
                ready(page,3)
            assert "全打勾" in page.locator("#ushi").inner_text() and not page.locator("#next").is_visible()
            page.click("#more")
            page.click("#demo")
            settle()
            assert "16 / 448" in page.locator("#summary").inner_text()
            assert not errors,errors
            assert not outside,outside
            browser.close()
        print(json.dumps(dict(passed=True, verified_columns=widths, real_data_archives=28, candidate_points=448,
            field_verified_routes=0, initial_visible_thumbnails=first_count, inventory_items=26,
            marked_for_QA_only="P03 all + P02 first in temporary native DB; 17/448",
            windows_overlay_executed=False, child="Linux pipe simulation, actual C++ storage",
            stop_signal_requests=signals[0].sends, handles_closed=signals[0].closes,
            page_errors=len(errors), external_requests=len(outside)),ensure_ascii=False))


if __name__ == "__main__":
    main()
