"""Optional browser regression test on the synthetic output of run.py only.

Requires Playwright and an offline-capable Chromium installation. Uses a new
isolated headless context and temporary downloads, never an existing profile.
"""

from __future__ import annotations

from pathlib import Path
import sys
import tempfile
import argparse
import shutil

from playwright.sync_api import sync_playwright, expect

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from learner.groute_learner.groute_io import read_archive, reviewer, write_archive  # noqa: E402


def test_editor(work: Path, chromium: str | None):
    route_path = work / "synthetic.groute"
    original, images = read_archive(route_path)
    assert len(original["points"]) == 2
    with tempfile.TemporaryDirectory() as folder, sync_playwright() as playwright:
        tmp = Path(folder)
        browser = playwright.chromium.launch(headless=True, executable_path=chromium)
        try:
            ctx = browser.new_context(accept_downloads=True, offline=True, viewport={"width": 1300, "height": 900})
            page = ctx.new_page()
            page.set_default_timeout(7000)
            errors, urls = [], []
            page.on("pageerror", lambda error: errors.append(str(error)))
            page.on("request", lambda request: urls.append(request.url))
            page.goto((work / "review.html").as_uri())
            expect(page.locator("#workspace")).to_be_visible()
            expect(page.locator("#rows button")).to_have_count(2)
            expect(page.locator("#hint")).to_have_value(original["points"][0]["hint"])
            page.wait_for_function("document.getElementById('photo').naturalWidth===480")
            page.locator("#hint").fill("测试：先向右，再调查箱子。")
            page.locator("#x").fill("207.25")
            page.locator("#kind").select_option("investigate")
            page.locator("#apply").click()
            expect(page.locator("#progress")).to_have_text("已核对 1 / 2")
            page.locator("#remove").click()
            expect(page.locator("#rows button")).to_have_count(1)
            page.locator("#undo").click()
            expect(page.locator("#rows button")).to_have_count(2)
            page.locator("#waypoints").click()
            expect(page.locator("#rows button")).to_have_count(len(original["waypoints"]))
            page.locator("#layer").select_option("1")
            expect(page.locator("#rows button")).to_have_count(
                sum(w["layer"] == 1 for w in original["waypoints"]))
            page.locator("#layer").select_option("-1")
            page.locator("#points").click()
            page.locator("#add").click()
            page.locator("#map").click(position={"x": 110, "y": 115})
            expect(page.locator("#rows button")).to_have_count(3)
            page.locator("#undo").click()
            expect(page.locator("#rows button")).to_have_count(2)
            with page.expect_download() as pending:
                page.locator("#save").click()
            export = tmp / "reviewed.groute"
            pending.value.save_as(export)
            route, exported = read_archive(export)
            assert exported == images
            assert route["points"][0]["reviewed"] and route["points"][0]["x"] == 207.25
            assert route["points"][0]["hint"] == "测试：先向右，再调查箱子。"
            assert route["points"][0]["kind"] == "investigate"
            # Test the standalone local editor, including a download imported back into it.
            page.goto((ROOT / "learner/groute_learner/reviewer.html").as_uri())
            expect(page.locator("#empty")).to_be_visible()
            page.locator("#upload").set_input_files(str(export))
            expect(page.locator("#x")).to_have_value("207.25")
            page.set_viewport_size({"width": 390, "height": 850})
            expect(page.locator("#workspace")).to_be_visible()
            assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
            payload = "</script><img src='https://example.invalid/' onerror='window.injection=1'>"
            original["points"][0]["hint"] = payload
            original["title"] = payload
            unsafe, generated = tmp / "text.groute", tmp / "text.html"
            write_archive(unsafe, original, images)
            reviewer(unsafe, generated)
            page.goto(generated.as_uri())
            expect(page.locator("#hint")).to_have_value(payload)
            expect(page.locator("#source")).to_have_text(payload)
            assert not page.evaluate("Boolean(window.injection)")
            assert not [u for u in urls if u.startswith(("http:", "https:"))], urls
            assert not errors, errors
            print("PASS: embedded + standalone, edit/delete/undo/add, layers, export/import, "
                  "mobile width, untrusted text, no HTTP requests; Chromium " + browser.version)
        finally:
            browser.close()


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("fixture", type=Path)
    p.add_argument("--chromium", default=shutil.which("chromium"))
    options = p.parse_args()
    test_editor(options.fixture.resolve(), options.chromium)
