#!/usr/bin/env python3
"""R7 mixed-fixture browser check. Linux native catalog + isolated progress; no Windows capture."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch
from zipfile import ZipFile

from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner import player
from learner.tests.test_r4_player import request
from r4_player_browser import http, ready


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, required=True, help="Linux directory containing tg-r4-probe")
    parser.add_argument("--chromium", type=Path, required=True)
    parser.add_argument("--data", type=Path, required=True, help="P02 V4 + previous V3 P03..29, matching map")
    parser.add_argument("--screenshots", type=Path, default=ROOT/"docs"/"evidence")
    args = parser.parse_args()
    shots = args.screenshots
    shots.mkdir(parents=True,exist_ok=True)
    series = args.data.resolve()/"series.json"
    doc = json.loads(series.read_text(encoding="utf-8"))
    filename = next(row["route"] for row in doc["parts"] if row["part"]==2)
    with ZipFile(series.parent/filename) as z:
        route = json.loads(z.read("route.json"))
        anchors = {tp["segment"]: z.read(tp["thumbnail"]) for tp in route["teleports"]}
    assert len(anchors)==6
    by_id = {i["id"]:i["segment"] for i in route["points"]}
    expected = list(dict.fromkeys(by_id.values()))
    assert expected == [0,2,3,4,5]
    probe = args.bin.resolve()/"tg-r4-probe"

    class Native(player.Player):
        def executable(self):
            return probe

    saved_config = player.core.default_config
    with tempfile.TemporaryDirectory(prefix="tg-r7-") as private, sync_playwright() as pw:
        local = Path(private)/"test-only"
        os.environ["TG_R4_PROBE_LOCAL"] = str(local)
        os.environ.pop("LOCALAPPDATA",None)
        with patch.object(player.core,"default_config",side_effect=lambda:saved_config(local)):
            app=Native(series)
            app.refresh()
            assert app.source.manual_only and app.auto=="off" and not app.source.anchor_verified
            with http(app) as srv:
                # The browser cannot supply an archive name, path, segment, or arbitrary ordinal.
                rev=app.source.revision
                code,_,raw=request(srv,dict(op="list",part=2,revision=rev))
                assert code==200 and b".webp" not in raw and b"route_key" not in raw
                listing=json.loads(raw)
                assert len(listing["items"])==27 and all("teleport" in i for i in listing["items"])
                payload=dict(part=2,id=listing["items"][0]["id"],revision=rev,ticket=listing["ticket"])
                endpoint="/api/teleport"
                code,headers,image=request(srv,payload,url=endpoint)
                assert code==200 and headers["Content-Type"]=="image/webp" and headers["Cache-Control"]=="no-store"
                assert image==anchors[0]
                for seg in expected:
                    pid=next(k for k,v in by_id.items() if v==seg)
                    ok,_,picture=request(srv,{**payload,"id":pid},url=endpoint)
                    assert ok==200 and picture==anchors[seg]
                for bad in ({"Origin":None},{"Origin":"null"},{"X-TG-Session":"invalid"},
                            {"Sec-Fetch-Site":"cross-site"},{"Host":"localhost:1"}):
                    assert request(srv,payload,url=endpoint,**bad)[0]==403
                for bad in ({"part":True},{"id":"../../secret"},{"path":"thumbs/tp_seg_00.webp"},
                            {"segment":0},{"part":3},{"revision":"x"},{"ticket":"stale"}):
                    assert request(srv,{**payload,**bad},url=endpoint)[0]==400
                assert request(srv,url=endpoint,method="GET")[0]==404
                app.open_list(3)
                assert request(srv,payload,url=endpoint)[0]==400
                for invalid in (1,None,"false",{}):
                    assert request(srv,dict(op="markers",revision=rev,show_other_parts_markers=invalid))[0]==400
                assert not local.exists(),"read-only queries wrote progress or config"
                print("Authenticated TP bytes, stale tickets, origin, scope and payload negatives passed",flush=True)
                browser=pw.chromium.launch(executable_path=str(args.chromium.resolve()),headless=True,
                    args=["--disable-gpu","--disable-background-networking","--disable-sync","--no-sandbox"])
                page=browser.new_page(viewport={"width":1280,"height":900},reduced_motion="reduce")
                page.set_default_timeout(15000)
                outside,errors,requested=[],[],[]
                def isolate(route):
                    if route.request.url.startswith(srv.origin+"/"):
                        route.continue_()
                    else:
                        outside.append(route.request.url)
                        route.abort()
                page.route("**/*",isolate)
                page.on("pageerror",lambda e:errors.append(str(e)))
                page.on("console",lambda m:errors.append(m.text) if m.type=="error" else None)
                page.on("request",lambda r:requested.append(r.post_data_json["id"])
                        if r.url.endswith(endpoint) else None)
                def shot(name):
                    page.screenshot(path=shots/f"r7-launcher-{name}.png")
                def settle():
                    ready(page,28)
                def viewport(w):
                    page.set_viewport_size({"width":w,"height":900 if w>=670 else 835})
                def segments():
                    return page.locator(".teleport:visible").evaluate_all(
                        "b=>b.map(x=>Number(x.dataset.segment))")
                def wait_images():
                    page.wait_for_function("""() => [...document.querySelectorAll('#items .thumb img')]
                        .some(img=>img.naturalWidth===480 && img.naturalHeight===270)""")
                page.goto(srv.url)
                settle()
                assert len(requested)==0 and "436" in page.locator("#summary").inner_text()
                page.click("#more")
                toggle=page.locator("#show_other_parts_markers")
                assert toggle.is_checked() and page.locator("#auto").is_disabled()
                shot("settings")
                toggle.uncheck()
                settle()
                assert not toggle.is_checked() and not Native(series).show_other_parts_markers
                assert list(local.iterdir())==[local/"config.json"]
                toggle.check()
                settle()
                assert toggle.is_checked() and Native(series).show_other_parts_markers
                assert list(local.iterdir())==[local/"config.json"]
                page.keyboard.press("Escape")
                page.click(".card[data-part='2'] .text")
                settle()
                wait_images()
                assert not requested and segments()==expected
                assert page.locator(".item:visible").count()==27
                assert page.evaluate("""()=>[...document.querySelectorAll('.teleport')].every(
                  b=>b.nextElementSibling.matches('.item') && b.dataset.segment===b.nextElementSibling.dataset.segment)""")
                shot("checklist")
                for w in (320,360,390,411,550,710,711,920,1280):
                    viewport(w)
                    assert page.evaluate("""()=>[...document.querySelectorAll(
                        '#info,#items,.teleport,.item')].every(e=>e.scrollWidth<=e.clientWidth+1)"""),w
                    if w==390:
                        shot("narrow")
                for n in expected:
                    banner=page.locator(f".teleport[data-segment='{n}']")
                    with page.expect_response(lambda r:r.url.endswith(endpoint)) as response:
                        banner.click()
                    page.wait_for_function("""()=>{const i=document.querySelector('#photo');
                        return i.closest('dialog').open && i.naturalWidth===480 && i.naturalHeight===270}""")
                    assert response.value.status==200 and by_id[requested[-1]]==n
                    assert int(response.value.headers["content-length"])==len(anchors[n])
                    assert page.locator("#photo").get_attribute("src").startswith("blob:")
                    assert "游戏内自行传送" in page.locator("#photoNote").inner_text()
                    if n==2:
                        assert "七天神像" in page.locator("#photoTitle").inner_text()
                        shot("teleport")
                    page.keyboard.press("Escape")
                    assert banner.evaluate("e=>e===document.activeElement")
                assert len(requested)==5
                page.locator(".teleport").first.click()
                page.wait_for_selector("#lightbox[open]")
                page.keyboard.press("Escape")
                assert len(requested)==5,"cached picture re-requested"
                page.locator(".item .toggle").nth(1).click()
                settle()
                page.click("[data-state=completed]")
                assert segments()==[2] and page.locator(".item:visible").count()==1
                page.click("[data-state=pending]")
                assert segments()==expected and page.locator(".item:visible").count()==26
                assert page.locator(".teleport[data-segment='2']").evaluate(
                    "e=>e.nextElementSibling.matches('.item:not([hidden])')")
                page.click("[data-state=skipped]")
                assert not segments()
                page.keyboard.press("Escape")
                page.click("[data-theme-pick=minimal]")
                settle()
                page.click(".card[data-part='3'] .text")
                settle()
                wait_images()
                assert not segments() and len(requested)==5
                page.keyboard.press("Escape")
                browser.close()
                assert not outside and not errors,(outside,errors)
                print(json.dumps({"series":"mixed_manual_only","points":len(by_id),
                      "anchor_entries":len(anchors),"segments_with_one_banner":expected,
                      "authenticated_clicks":len(requested),"native_config_only":True,
                      "filter_reanchors":True,"P03_legacy_banners":0,"external_requests":0,
                      "P02_seg2_webp_sha256":hashlib.sha256(anchors[2]).hexdigest(),
                      "platform":"Linux Chromium + native CLI, not Windows D2D"},sort_keys=True))


if __name__=="__main__":
    main()
