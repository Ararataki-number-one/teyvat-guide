#!/usr/bin/env python3
"""R6 real V3 desktop UI QA. Only the Win32 guide lifetime uses a cooperative test child.
All catalog, checklist, route, and progress operations use the real native CLI with disposable storage.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner import player
from r4_player_browser import http, ready
from r5_player_browser import PipeSignal, check_layout

WIDTHS = [320, 360, 365, 390, 410, 411, 420, 440, 469, 470, 500, 550, 551, 630, 680, 700, 710,
          711, 780, 920, 921, 1024, 1025, 1080, 1150, 1180, 1181, 1280, 1366]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, required=True, help="directory containing tg-r4-probe and demo/")
    parser.add_argument("--data", type=Path, default=ROOT / "data" / "snezhnaya_7_0")
    parser.add_argument("--chromium", type=Path, required=True)
    parser.add_argument("--screenshots", type=Path, default=ROOT / "docs" / "evidence")
    parser.add_argument("--legacy-native", action="store_true", help="negative test only: R5 probe must stay manual")
    args = parser.parse_args()
    shots = args.screenshots
    shots.mkdir(parents=True,exist_ok=True)
    probe = args.bin.resolve() / "tg-r4-probe"
    original = subprocess.Popen
    starts, signals, errors, outside, thumbs = [], [], [], [], []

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
        mode = command[command.index("--auto-mark-mode")+1]
        checked = subprocess.run(command[:command.index("--theme")],capture_output=True,check=True,timeout=30)
        requested = int(command[command.index("--part")+1])
        assert json.loads(checked.stdout)["current"] == requested
        starts.append((requested,mode))
        rd = signals[-1].r
        return original([sys.executable,"-B","-c",
            "import os,sys; sys.exit(0 if os.read(int(sys.argv[1]),1)==b'Q' else 2)",str(rd)],
            pass_fds=(rd,),**kw)

    with tempfile.TemporaryDirectory(prefix="TG-R6-check-") as tmp, sync_playwright() as pw:
        os.environ["TG_R4_PROBE_LOCAL"] = str(Path(tmp)/"progress")
        os.environ.pop("LOCALAPPDATA", None)
        with patch.object(player.core,"default_config",return_value={"auto_mark_mode":"all"}):
            app = Tested(args.data.resolve()/"series.json")
        assert app.auto == "off"
        browser = pw.chromium.launch(executable_path=str(args.chromium.resolve()), headless=True,
                          args=["--disable-gpu","--disable-background-networking","--disable-sync","--no-sandbox"])
        page = browser.new_page(viewport={"width":1280,"height":890},reduced_motion="reduce")
        page.set_default_timeout(15000)
        page.on("pageerror",lambda exc: errors.append(str(exc)))
        page.on("console",lambda msg: errors.append(msg.text) if msg.type=="error" else None)
        page.on("request",lambda req: thumbs.append(req.post_data_json["id"]) if req.url.endswith("/api/thumb") else None)
        def shot(name):
            page.screenshot(path=shots / f"r6-launcher-{name}.png")
        def viewport(width=1280):
            page.set_viewport_size({"width":width,"height":890 if width > 710 else 860})
        def settle():
            ready(page,28)
        def wait_items():
            page.wait_for_selector("#info.listing[open] .item.pending")
            page.wait_for_function("""() => document.querySelectorAll('#items img').length >= 3 &&
                [...document.querySelectorAll('#items img')].every(img=>img.naturalWidth===480 && img.naturalHeight===270)""")
        def beetle():
            assert page.evaluate("""() => {
              const t=document.querySelector('#track').getBoundingClientRect();
              const b=document.querySelector('#beetle').getBoundingClientRect();
              return b.width>0 && b.left>=t.left-.1 && b.right<=t.right+.1;
            }""")
        def count_visible(n):
            assert page.locator("#items .item:visible").count() == n
        def start_stop(mode):
            page.click("#start")
            settle()
            assert starts[-1]==(2,mode) and page.locator("#stop").is_enabled()
            for sel in [".card .mark", ".card .text", ".card .choose", "#auto"]:
                assert page.locator(sel+":enabled").count()==0
            assert "模拟 Windows" in page.locator("#toast").inner_text()
            page.fill("#keyword","P29")
            assert page.locator("#badge").inner_text()=="P02"
            page.fill("#keyword","")
            page.click("#stop")
            settle()
            assert signals[-1].sends == signals[-1].closes == 1 and app.native is None
            assert page.locator("#start").is_enabled()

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
            assert page.locator("#summary").inner_text()=="已收集 0 / 436 个"
            assert page.locator("#edition").inner_text()=="至冬 7.0"
            assert page.locator("#start").inner_text()=="启动跑图引导 →"
            assert page.get_by_role("button",name="启动跑图引导 →",exact=True).count()==1
            assert page.locator("#start [aria-hidden=true]").count()==1
            assert page.locator("#explain").inner_text()=="选好分 P 点「启动跑图引导」，再切回《原神》即可开始导航～"
            assert not any(w in page.locator("body").inner_text() for w in ["候选","校准样本","实地核验","试跑"])
            assert not page.locator("#risk").is_visible() and page.locator("#start").is_enabled()
            assert "宝箱 13" in page.locator(".card").first.inner_text() and not thumbs
            assert app.source.anchor_verified and app.source.manual_only == args.legacy_native
            beetle()
            check_layout(page,WIDTHS)
            viewport(320)
            beetle()
            viewport()
            page.click("[data-theme-pick=minimal]")
            settle()
            assert not page.locator(".sunrise").is_visible()
            check_layout(page,WIDTHS)
            viewport()
            page.click("[data-theme-pick=itto]")
            settle()
            page.click("#shortcuts")
            assert all(x in page.locator("#hotkeys").inner_text() for x in
                       ["F7","F8","F9","F10","F11","Alt+Z","4 秒","Alt+↑","Alt+↓","Alt+PgUp","Alt+PgDn"])
            shot("shortcuts")
            viewport(320)
            assert page.locator("#hotkeys").evaluate("e=>e.scrollWidth<=e.clientWidth")
            page.keyboard.press("Escape")
            assert page.locator("#shortcuts").evaluate("e=>document.activeElement===e")
            page.keyboard.press("?")
            assert page.locator("#hotkeys").is_visible()
            page.click("#hotkeys [data-close]")
            viewport()
            page.click("#more")
            assert page.locator("#auto").is_disabled()==args.legacy_native
            assert page.locator("#auto").input_value()=="off"
            if not args.legacy_native:
                assert "4 秒" in page.locator("#autoNote").inner_text()
                shot("settings")
            assert not page.locator("#maintenance").evaluate("e=>e.open")
            page.click("#maintenance summary")
            assert page.locator("#import").is_visible()
            page.keyboard.press("Escape")
            page.fill("#keyword","P29")
            assert page.locator("#badge").inner_text()=="P29"
            page.click("#next")
            assert page.locator("#badge").inner_text()=="P02"
            assert not starts and not (Path(tmp)/"progress").exists()
            print("Home, both themes, shortcuts, launch consent passed",flush=True)
            page.click(".card[data-part='3'] .mark")
            page.click("#confirm")
            settle()
            assert page.locator("[data-status=done]").count()==1
            assert "P03" in page.locator("#toast").inner_text() and "P04" in page.locator("#toast button").inner_text()
            page.click("#toast button")
            assert page.locator("#badge").inner_text()=="P04" and not starts
            page.click(".card[data-part='2'] .text")
            wait_items()
            first_count=len(thumbs)
            assert 1<=first_count<27 and "p02_027" not in thumbs,thumbs
            assert page.locator(".item .stamp").first.inner_text()=="01:30"
            assert "宝箱 13/19" in page.locator("#listNote").inner_text()
            assert "冰神瞳" not in page.locator("#listNote").inner_text()
            page.click("[data-state=completed]")
            count_visible(0)
            assert page.locator("#listEmpty").is_visible()
            page.click("[data-state=pending]")
            count_visible(27)
            assert page.locator("[data-state=pending]").inner_text()=="待收集"
            page.locator(".item .toggle").first.click()
            settle()
            wait_items()
            count_visible(26)
            assert page.locator("#items .item:visible .toggle").first.evaluate("e=>document.activeElement===e")
            page.click("[data-state=completed]")
            count_visible(1)
            assert "18 / 436" in page.locator("#summary").inner_text()
            page.locator(".item .toggle").first.click()
            settle()
            count_visible(0)
            assert page.locator("[data-state=completed]").evaluate("e=>document.activeElement===e")
            page.click("[data-state=all]")
            wait_items()
            page.locator(".item .toggle").first.click()
            settle()
            wait_items()
            shot("checklist")
            check_layout(page,[320,365,390,420,550,551,710,711,1280],True)
            viewport()
            first = page.locator(".thumb").first
            before = thumbs.count("p02_001")
            first.click()
            page.wait_for_function("""() => {
              const i=document.querySelector('#photo');
              return i.naturalWidth===480 && i.naturalHeight===270 && i.clientWidth===480 && i.clientHeight===270;
            }""")
            assert before==thumbs.count("p02_001")
            assert page.locator("#lightbox [data-close]").evaluate("e=>document.activeElement===e")
            shot("lightbox")
            viewport(390)
            assert page.locator("#photo").evaluate("e=>e.clientWidth<390 && Math.abs(e.clientWidth/e.clientHeight-16/9)<.02")
            shot("narrow-lightbox")
            page.keyboard.press("Escape")
            assert page.locator("#info").is_visible() and first.evaluate("e=>document.activeElement===e")
            shot("narrow-checklist")
            viewport()
            page.locator(".thumb").last.scroll_into_view_if_needed()
            page.wait_for_function("() => document.querySelector('.item:last-child img')?.naturalWidth===480")
            assert "p02_027" in thumbs
            page.locator(".thumb").last.click()
            page.mouse.click(5,5)
            assert not page.locator("#lightbox").is_visible() and page.locator("#info").is_visible()
            page.keyboard.press("Escape")
            page.wait_for_function("() => document.activeElement===document.querySelector('.card[data-part=\"2\"] .text')")
            page.mouse.click(8,10)  # neutral page margin after testing keyboard focus
            page.evaluate("window.scrollTo(0,0)")
            assert page.locator("[data-status=doing]").count()==1
            assert page.locator("[data-status=fresh]").count()==26
            shot("home")
            viewport(390)
            shot("narrow")
            viewport()
            print("Real list, filters, modal focus, visible WebPs:",first_count,flush=True)
            for n in (28,29):
                page.click(f".card[data-part='{n}'] .text")
                page.wait_for_selector("#info.listing[open]")
                assert not page.locator("#listNote").is_visible()
                if n==29:
                    page.locator(".item .toggle").first.click()
                    settle()
                    assert "P29" in page.locator("#toast").inner_text()
                    assert "P02" in page.locator("#toast button").inner_text()
                    page.click("#toast button")
                else:
                    page.keyboard.press("Escape")
            assert not starts
            page.click(".card[data-part='29'] .text")
            page.click("#resetPart")
            page.click("#confirm")
            settle()
            # Native skip in the disposable store: pending includes skips, completed never does.
            app.query("--r5-set-item", 2, expected=app.source.status[2]["route_key"], item=(2,2))
            page.click("#refresh")
            settle()
            page.click(".card[data-part='2'] .text")
            wait_items()
            page.click("[data-state=skipped]")
            count_visible(1)
            assert page.locator(".skipped .toggle").is_visible()
            page.click("[data-state=pending]")
            count_visible(26)
            page.click("[data-state=completed]")
            count_visible(1)
            page.click("#resetPart")
            page.wait_for_selector("#choices:not([hidden])")
            page.click("#choices [data-close]")
            assert "18 / 436" in page.locator("#summary").inner_text()
            page.click(".card[data-part='2'] .text")
            wait_items()
            page.click("#resetPart")
            page.click("#confirm")
            settle()
            assert "17 / 436" in page.locator("#summary").inner_text()
            page.reload()
            settle()
            assert "17 / 436" in page.locator("#summary").inner_text()
            assert page.locator(".card[data-part='3'][data-status=done]").count()==1
            page.click(".card[data-part='2'] .choose")
            start_stop("off")
            if not args.legacy_native:
                for mode in ("core","all"):
                    page.click("#more")
                    page.select_option("#auto", mode)
                    settle()
                    assert app.auto==mode and page.locator("#auto").input_value()==mode
                    page.keyboard.press("Escape")
                    start_stop(mode)
            page.click("#more")
            page.click("#demo")
            ready(page,3)
            assert "0 / 6" in page.locator("#summary").inner_text()
            assert app.auto=="off" and page.locator("#auto").is_disabled()
            for n in range(1,4):
                page.click(f".card[data-part='{n}'] .mark")
                page.click("#confirm")
                ready(page,3)
            assert "全打勾" in page.locator("#ushi").inner_text() and not page.locator("#next").is_visible()
            assert "全部收齐" in page.locator("#toast").inner_text() and not page.locator("#toast button").count()
            beetle()
            viewport(320)
            beetle()
            page.click("#more")
            page.click("#demo")
            settle()
            assert "17 / 436" in page.locator("#summary").inner_text()
            assert page.locator("#auto").input_value()=="off"
            assert not errors,errors
            assert not outside,outside
            browser.close()
        report = dict(passed=True, legacy_probe=args.legacy_native, tested_widths=WIDTHS, real_data_archives=28,
            route_points=436, initial_visible_thumbnails=first_count, inventory_items=27,
            marked_for_QA_only="P03 all + P02 first in temporary native DB; 18/436",
            screenshot_pixels=[480,270], beetle_endpoints=[0,100], windows_overlay_executed=False,
            child="Linux pipe simulation, actual C++ storage", launches=starts,
            stop_signal_requests=sum(s.sends for s in signals), handles_closed=sum(s.closes for s in signals),
            page_errors=len(errors), external_requests=len(outside))
        print(json.dumps(report,ensure_ascii=False))
        (shots / "r6-launcher-browser.json").write_text(json.dumps(report,ensure_ascii=False,indent=2)+"\n",encoding="utf-8")


if __name__ == "__main__":
    main()
