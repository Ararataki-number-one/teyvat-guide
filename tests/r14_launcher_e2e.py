#!/usr/bin/env python3
"""R14 via real launcher.py --no-browser and isolated Linux native catalog.
Options identical to r11_launcher_e2e.py (--probe --fixtures --series --chromium).
Only the *additional* Windows CTA rendering below is simulated; no UAC or game.
"""
import os
from r11_launcher_e2e import main
def api(post, ok, snap):
    assert os.name != "nt", "portable harness only; never execute a real Windows launch"
    rev = snap["revision"]
    assert not snap["can_request_elevation"] and not snap["primary_elevated"] and not snap["diagnostic_warning"]
    assert post("start-elevated", revision=rev, part=2)[0] == 400
    assert post("state", path="live_diag.log")[0] == 400
    demo = ok("switch", scope="demo", revision=rev)
    assert demo["scope"] == "demo" and len(demo["parts"]) == 3
    assert not demo["primary_elevated"] and not demo["can_request_elevation"] and not demo["diagnostic_warning"]
    assert post("start-elevated", part=1, revision=demo["revision"])[0] == 400
    real = ok("switch", scope="real", revision=demo["revision"])
    assert real["parts"] == snap["parts"] and real["navigation_mode"] == "up_graph"
    print("PASS real Linux and three-part demo refuse elevation; switch preserved route data and modes.")

def browser(page, origin, active):
    from r5_player_browser import check_layout
    assert page.locator("#start").inner_text().strip() == "启动跑图引导 →"
    assert not page.locator("#adminLaunch").is_visible()
    assert page.locator(".card").count() == 28 and active
    assert "启动手动试跑" not in page.locator("body").inner_text()
    # Alternate OS rendering only; API starts intercepted BEFORE network.
    # The credentials, catalog and assets still originate from the real local server.
    last = {}
    calls = []
    def handler(route):
        data=route.request.post_data_json or {}
        if data.get("op") in ("start","start-elevated"):
            calls.append((data["op"],data["part"]));route.fulfill(json=last.copy());return
        response=route.fetch(); result=response.json()
        if "parts" in result:
            result.update(primary_elevated=True, can_request_elevation=True);last.update(result)
        route.fulfill(response=response,json=result)
    page.route(origin+"/api",handler)
    try:
        page.click("#refresh");page.wait_for_selector("#adminLaunch:enabled")
        assert page.locator("#adminLaunch.primary").inner_text()=="管理员启动引导 →"
        assert page.locator("#start").inner_text()=="普通启动（无弹窗/窗口测试）"
        check_layout(page,[320,390,510,710,811,920,1024,1280])
        page.click("#adminLaunch");page.wait_for_function("document.querySelector('main').getAttribute('aria-busy')==='false'")
        page.click("#start");page.wait_for_function("document.querySelector('main').getAttribute('aria-busy')==='false'")
        assert len(calls)==2 and calls[0][0]=="start-elevated" and calls[1]==("start",calls[0][1]),calls
    finally:
        page.unroute(origin+"/api",handler)
        page.click("#refresh");page.wait_for_selector("#adminLaunch",state="hidden")
    print("PASS Chromium: real Linux fallback; simulated Win64 primary and ordinary clicks dispatch distinct operations, no native launch.")

if __name__=="__main__":
    main(api,browser)
