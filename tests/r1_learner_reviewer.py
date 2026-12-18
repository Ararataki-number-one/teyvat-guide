#!/usr/bin/env python3
"""Exercise the single-file editor against the real FFmpeg synthetic fixture.

Run after tests/e2e/run.py. Playwright is a test-only package; no browser
extension, HTTP server, network or existing profile is used.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

from playwright.sync_api import expect, sync_playwright

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner.groute_learner.groute_io import read_archive, write_archive, reviewer  # noqa: E402
from r1_learner_csp import FILE, sealed  # noqa: E402


def drag_first(page, data):
    """Real pointer events at the initial fitted viewport, then numerical checks."""
    page.locator("#fit").click()
    canvas = page.locator("#map")
    canvas.scroll_into_view_if_needed()
    box = canvas.bounding_box()
    assert box
    all_rows = data["points"] + data["waypoints"]
    x, y = ([row[k] for row in all_rows] for k in ("x", "y"))
    scale = min((box["width"]-80)/max(24, max(x)-min(x)), (box["height"]-86)/max(24, max(y)-min(y)))
    px = box["x"] + box["width"]/2 + scale*(x[0] - (min(x)+max(x))/2)
    py = box["y"] + box["height"]/2 + scale*(y[0] - (min(y)+max(y))/2)
    page.mouse.move(px, py)
    page.mouse.down()
    page.mouse.move(px+38, py+29, steps=9)
    page.mouse.up()
    for key, expected in (("x", x[0]+38/scale), ("y", y[0]+29/scale)):
        moved = float(page.locator("#"+key).input_value())
        assert abs(moved-expected) < 1.5/scale, (key, moved, expected)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixture", type=Path)
    p.add_argument("--chromium", default=shutil.which("chromium"))
    p.add_argument("--validate-python", default=sys.executable)
    p.add_argument("--screenshots", type=Path, help="Optional synthetic-only PNG output directory")
    opt = p.parse_args()
    fixture = opt.fixture.resolve()
    source = fixture / "synthetic.groute"
    original, images = read_archive(source)
    assert len(original["points"]) == len(images) == 2
    html = FILE.read_text(encoding="utf-8")
    assert html == sealed(html) and "unsafe-inline" not in html and "unsafe-eval" not in html
    assert "connect-src 'none'" in html and ".innerHTML" not in html
    if opt.screenshots:
        opt.screenshots.mkdir(parents=True, exist_ok=True)

    with TemporaryDirectory() as folder, sync_playwright() as pw:
        work = Path(folder)
        browser = pw.chromium.launch(headless=True, executable_path=opt.chromium)
        try:
            ctx = browser.new_context(offline=True, accept_downloads=True,
                                      viewport={"width": 1280, "height": 920}, reduced_motion="reduce")
            page = ctx.new_page()
            page.set_default_timeout(8_000)
            requests, errors = [], []
            page.on("pageerror", lambda err: errors.append(str(err)))
            page.on("request", lambda req: requests.append(req.url))
            page.add_init_script("""window.reviewerCsp = [];
                document.addEventListener('securitypolicyviolation',e=>{
                    window.reviewerCsp.push([e.effectiveDirective,e.blockedURI]);
                });""")

            def shot(name):
                if opt.screenshots:
                    page.screenshot(path=opt.screenshots / (name+".png"), full_page=True)

            def theme(name):
                expect(page.locator("html")).to_have_attribute("data-theme", name)
                expect(page.locator("#"+name)).to_have_attribute("aria-pressed", "true")

            page.goto(FILE.as_uri())
            theme("itto")
            expect(page).to_have_title("荒泷派摸箱工作台 · Itto Edition")
            expect(page.locator("#empty")).to_be_visible()
            expect(page.locator(".ushi")).to_be_visible()
            shot("itto-start")
            page.get_by_role("button", name="暗夜极简").click()
            theme("minimal")
            expect(page.locator(".ushi")).to_be_hidden()
            page.reload()
            theme("minimal")
            page.get_by_role("button", name="荒泷一斗萌系").click()
            with page.expect_file_chooser() as chooser:
                page.locator("#choose").click()
            chooser.value.set_files(source)
            expect(page.locator("#workspace")).to_be_visible()
            page.wait_for_function("document.getElementById('photo').naturalWidth === 480")
            expect(page.locator("#progress")).to_have_text("已核对 0 / 2")
            beetle = page.locator("#beetle")
            start = beetle.get_attribute("transform")
            shot("itto-loaded")
            text = "先点火，再到右侧调查。"
            page.locator("#hint").fill(text)
            page.locator("#x").fill("207.25")
            page.locator("#kind").select_option("investigate")
            page.locator("#minimal").click()
            theme("minimal")
            expect(page.locator("#hint")).to_have_value(text)
            page.locator("#save").click()
            expect(page.locator("#feedback")).to_contain_text("请先")
            page.locator("#apply").click()
            expect(page.locator("#progress")).to_have_text("已核对 1 / 2")
            shot("minimal-edit")
            page.locator("#itto").click()
            theme("itto")
            expect(beetle).to_be_visible()
            assert beetle.get_attribute("transform") != start
            expected = deepcopy(original)
            expected["points"][0].update(x=207.25, hint=text, kind="investigate", reviewed=True)
            drag_first(page, expected)
            expect(page.locator("#progress")).to_have_text("已核对 0 / 2")
            page.locator("#undo").click()
            expect(page.locator("#x")).to_have_value("207.25")
            expect(page.locator("#progress")).to_have_text("已核对 1 / 2")
            page.locator("#pending").click()
            expect(page.locator("#selected")).to_have_text(expected["points"][1]["id"])
            page.locator("#remove").click()
            expect(page.locator("#rows button")).to_have_count(1)
            page.locator("#undo").click()
            expect(page.locator("#rows button")).to_have_count(2)
            page.locator("#waypoints").click()
            page.locator("#layer").select_option("1")
            count = sum(w["layer"] == 1 for w in expected["waypoints"])
            expect(page.locator("#rows button")).to_have_count(count)
            page.locator("#add").click()
            page.locator("#map").click(position={"x": 126, "y": 100})
            expect(page.locator("#selected")).to_have_text("manual1")
            page.keyboard.press("Control+z")
            expect(page.locator("#waypoints")).to_have_attribute("aria-pressed", "true")
            expect(page.locator("#rows button")).to_have_count(count)
            page.locator("#layer").select_option("-1")
            page.locator("#points").click()
            with page.expect_download() as download:
                page.locator("#save").click()
            assert download.value.suggested_filename == "reviewed.groute"
            out = work / "reviewed.groute"
            download.value.save_as(out)
            route, exported = read_archive(out)
            assert exported == images and route == expected
            verification = subprocess.run([opt.validate_python, "-B", "-m", "learner", "validate", str(out),
                                           "--map", str(fixture / "synthetic.gmap")],
                                          capture_output=True, text=True, check=True, cwd=ROOT)
            valid = json.loads(verification.stdout)
            assert valid["valid"] and valid["map_verified"]
            page.reload()
            expect(page.locator("#empty")).to_be_visible()
            # Re-import through the drop path, using an actual browser File object.
            page.evaluate("""bytes=>{
                const dt=new DataTransfer();
                dt.items.add(new File([new Uint8Array(bytes)],'reviewed.groute'));
                window.dispatchEvent(new DragEvent('drop',{dataTransfer:dt,cancelable:true}));
            }""", list(out.read_bytes()))
            expect(page.locator("#hint")).to_have_value(text)
            expect(page.locator("#progress")).to_have_text("已核对 1 / 2")
            assert page.evaluate("Object.keys(localStorage)") == ["TeyvatGuide.reviewer.theme.v1"]
            for width in (320, 375, 400, 768, 790, 812, 1024, 1280):
                page.set_viewport_size({"width": width, "height": 860})
                assert page.evaluate("document.documentElement.scrollWidth <= innerWidth"), width
                if width == 375:
                    shot("itto-phone")
            # Bad CRC does not replace the active route.
            damaged = bytearray(out.read_bytes())
            damaged[53] ^= 1
            page.locator("#upload").set_input_files({"name": "damaged.groute",
                                                       "mimeType": "application/zip", "buffer": bytes(damaged)})
            expect(page.locator("#feedback")).to_contain_text("校验失败")
            expect(page.locator("#hint")).to_have_value(text)
            assert not page.evaluate("window.reviewerCsp")
            payload = "</script><script>window.injected=1</script><img src='https://invalid.example/' onerror='window.injected=1'>"
            expected["title"] = expected["points"][0]["hint"] = payload
            untrusted, wrapper = work / "text.groute", work / "embedded.html"
            write_archive(untrusted, expected, images)
            reviewer(untrusted, wrapper)
            page.goto(wrapper.as_uri())
            expect(page.locator("#source")).to_have_text(payload)
            expect(page.locator("#hint")).to_have_value(payload)
            assert not page.evaluate("window.injected || window.reviewerCsp.length")
            # Deliberately insert an unpinned script in this isolated test only:
            # demonstrate CSP enforcement, not just the presence of a meta tag.
            page.evaluate("""()=>{
              const s=document.createElement('script');
              s.textContent='window.injected=1';
              document.body.append(s);
            }""")
            page.wait_for_function("window.reviewerCsp.some(([d,u])=>d.startsWith('script-src') && u==='inline')")
            assert not page.evaluate("window.injected")
            assert not [u for u in requests if not u.startswith(("file:", "blob:"))], requests
            assert not errors, errors
            print(f"PASS Chromium {browser.version}: standalone/embedded, themes + persistence, "
                  "edit/drag/delete/add/undo, layers, export/drop re-import, CRC rejection, "
                  "no network, CSP blocks injected script, eight viewport widths; Python", valid)
        finally:
            browser.close()


if __name__ == "__main__":
    main()
