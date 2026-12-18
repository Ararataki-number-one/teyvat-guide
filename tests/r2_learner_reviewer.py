#!/usr/bin/env python3
"""Offline Chromium checks on the R2 three-part synthetic CLI fixture only."""
from __future__ import annotations

import argparse
import copy
import json
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory

from playwright.sync_api import expect, sync_playwright

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from learner.groute_learner.groute_io import KINDS, read_archive, reviewer
from learner.groute_learner.series import validate_series
from learner.groute_learner.series_catalog import load_catalog, write_doc
from r1_learner_csp import FILE, sealed


def inbound(name, contents):
    return {"name": name, "mimeType": "application/json",
            "buffer": json.dumps(contents, ensure_ascii=False).encode("utf-8")}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixture", type=Path, help="Directory with synthetic 3P series.json and P01-P03.groute")
    p.add_argument("--chromium", default=shutil.which("chromium"))
    p.add_argument("--screenshots", type=Path)
    opt = p.parse_args()
    path = opt.fixture.resolve() / "series.json"
    doc = json.loads(path.read_text(encoding="utf-8"))
    assert doc["bvid"] == "BV1xx0000000" and len(doc["parts"]) == 3
    assert validate_series(path)["verified_routes"] == [1, 2, 3]
    files = [path.parent / p["route"] for p in doc["parts"]]
    raw = FILE.read_text(encoding="utf-8")
    assert raw == sealed(raw) and ".innerHTML" not in raw and "unsafe-inline" not in raw
    with TemporaryDirectory() as folder, sync_playwright() as pw:
        work = Path(folder)
        browser = pw.chromium.launch(headless=True, executable_path=opt.chromium)
        try:
            ctx = browser.new_context(offline=True, accept_downloads=True,
                                      viewport={"width": 1320, "height": 920}, reduced_motion="reduce")
            page = ctx.new_page()
            page.set_default_timeout(6000)
            requests, errors = [], []
            page.on("pageerror", lambda e: errors.append(str(e)))
            page.on("request", lambda req: requests.append(req.url))
            page.add_init_script("""window.violations=[];
            document.addEventListener("securitypolicyviolation",e=>window.violations.push(e.blockedURI));""")

            def shot(name):
                if opt.screenshots:
                    opt.screenshots.mkdir(parents=True, exist_ok=True)
                    page.screenshot(path=opt.screenshots / (name+".png"), full_page=True)

            def check_widths():
                for width in (320, 375, 600, 790, 812, 1024, 1320):
                    page.set_viewport_size({"width": width, "height": 915})
                    assert page.evaluate("document.documentElement.scrollWidth<=innerWidth"), width

            def select(n):
                page.locator(f'#partGrid [data-part="{n}"]').click()
                expect(page.locator("#partTitle")).to_contain_text(f"P{n} ·")

            page.goto(FILE.as_uri())
            with page.expect_file_chooser() as prompt:
                page.locator("#openSeries").click()
            prompt.value.set_files(path)
            expect(page.locator("#series")).to_be_visible()
            expect(page.locator("#partGrid button")).to_have_count(3)
            expect(page.locator("#workspace")).to_be_hidden()
            expect(page.locator("#seriesSummary")).to_contain_text("已打开 0 / 3")
            expect(page.locator("#partStatus")).to_contain_text("尚未验证")
            page.locator("#partsUpload").set_input_files(files[:2])
            expect(page.locator("#seriesSummary")).to_contain_text("已打开 2 / 3")
            expect(page.locator("#workspace")).to_be_visible()
            select(2)
            expect(page.locator("#kindRows")).to_contain_text("影生翼滴")
            expect(page.locator("#unresolved button")).to_have_count(2)
            page.locator("#unresolved button").nth(1).click()
            expect(page.locator("#kind")).to_have_value("wingdrop")
            select(3)
            expect(page.locator("#workspace")).to_be_hidden()
            page.locator("#exportSeries").click()
            expect(page.locator("#feedback")).to_contain_text("缺少 P03.groute")
            wrong = {"name": "P03.groute", "mimeType": "application/zip", "buffer": files[1].read_bytes()}
            page.locator("#partsUpload").set_input_files(wrong)
            expect(page.locator("#feedback")).to_contain_text("分 P 编号")
            expect(page.locator("#seriesSummary")).to_contain_text("已打开 2 / 3")
            page.locator("#partsUpload").set_input_files(files[2])
            expect(page.locator("#seriesSummary")).to_contain_text("已打开 3 / 3")
            expect(page.locator("#workspace")).to_be_visible()
            expect(page.locator('#partGrid [data-part="3"]')).to_contain_text("核对 0/2 · 缺 1")
            expect(page.locator("#seriesScope")).to_contain_text("不读取 Windows")
            expect(page.locator("#differences")).to_contain_text("缺号：枪械蓝图 64")
            expect(page.locator("#differences")).to_contain_text("标题外：枪械蓝图 63")
            check_widths()
            shot("three-p")
            page.locator("#unresolved button").nth(1).click()
            expect(page.locator("#kind")).to_have_value("blueprint")
            for k in sorted(KINDS):
                page.locator("#kind").select_option(k)
                expect(page.locator("#kind")).to_have_value(k)
            page.locator("#kind").select_option("blueprint")
            page.locator("#collectionID").fill("64")
            page.locator("#realm").select_option("4")
            page.locator("#minimal").click()
            expect(page.locator("#collectionID")).to_have_value("64")
            page.locator("#apply").click()
            expect(page.locator("#differences")).not_to_contain_text("缺号")
            expect(page.locator("#unresolved button")).to_have_count(1)
            page.locator('#partGrid [data-part="1"]').click()
            expect(page.locator("#feedback")).to_contain_text("切换前")
            expect(page.locator("#partTitle")).to_contain_text("P3 ·")
            page.locator("#undo").click()
            expect(page.locator("#differences")).to_contain_text("缺号")
            page.locator("#collectionID").fill("64")
            page.locator("#realm").select_option("4")
            page.locator("#apply").click()
            with page.expect_download() as download:
                page.locator("#save").click()
            assert download.value.suggested_filename == files[2].name
            download.value.save_as(work / files[2].name)
            edited, images = read_archive(work / files[2].name)
            prior, old_images = read_archive(files[2])
            selected = edited["points"][1]
            assert images == old_images and selected["realm"] == "shadow_realm" and selected["realm_index"] == 4
            assert selected["collection_id"] == 64 and selected["label"] == 63
            assert selected["layer"] == prior["points"][1]["layer"]
            select(1)
            select(3)
            expect(page.locator("#progress")).to_have_text("已核对 1 / 2")
            expect(page.locator('#partGrid [data-part="3"]')).to_contain_text("核对 1/2")
            for f in files[:2]:
                shutil.copyfile(f, work / f.name)
            with page.expect_download() as manifest:
                page.locator("#exportSeries").click()
            assert manifest.value.suggested_filename == "series.json"
            manifest.value.save_as(work / "series.json")
            assert validate_series(work / "series.json")["verified_routes"] == [1, 2, 3]
            saved = json.loads((work / "series.json").read_text(encoding="utf-8"))
            assert saved["parts"][2]["actual"]["confirmed_ids"] == {"blueprint": [64]}
            # Browser export must preserve hashes and not read an unselected path.
            assert saved["map_sha256"] == doc["map_sha256"]
            bad = copy.deepcopy(doc)
            bad["parts"][0]["route"] = "../P01.groute"
            page.locator("#seriesUpload").set_input_files(inbound("series.json", bad))
            expect(page.locator("#feedback")).to_contain_text("不安全")
            expect(page.locator("#seriesSummary")).to_contain_text("已打开 3 / 3")
            page.locator("#seriesUpload").set_input_files([files[2], path, files[0], files[1]])
            expect(page.locator("#partTitle")).to_contain_text("P1 ·")
            expect(page.locator("#seriesSummary")).to_contain_text("已打开 3 / 3")
            assert not page.evaluate("window.violations.length")
            # Real 31P metadata; no videos or coordinates embedded.
            title_only = load_catalog()
            title_only["title"] = "</script><img src='https://invalid.example' onerror='window.injected=1'>"
            index = work / "catalog.json"
            write_doc(title_only, index)
            wrapper = work / "catalog.html"
            reviewer(index, wrapper)
            page.goto(wrapper.as_uri())
            expect(page.locator("#seriesTitle")).to_have_text(title_only["title"])
            expect(page.locator("#partGrid button")).to_have_count(31)
            expect(page.locator("#workspace")).to_be_hidden()
            select(2)
            expect(page.locator("#kindRows")).to_contain_text("标题 19 · 候选 — · 确认 —")
            expect(page.locator("#auditNotes")).to_contain_text("成就数累计 18")
            select(3)
            expect(page.locator("#auditNotes")).to_contain_text("影域 1")
            select(30)
            expect(page.locator("#kindRows")).to_be_empty()
            select(31)
            expect(page.locator("#auditNotes")).to_contain_text("复查 36 个旧箱")
            check_widths()
            assert not page.evaluate("window.injected||window.violations.length")
            assert not [u for u in requests if not u.startswith(("file:", "blob:"))], requests
            assert not errors, errors
            print(f"PASS Chromium {browser.version}: 31P titles and 3P local routes; "
                  "missing/extra IDs, revised manifest + Python re-read, all kinds, shadow realm, "
                  "undo, wrong binding/traversal rejection, seven widths, no network or CSP violations.")
        finally:
            browser.close()


if __name__ == "__main__":
    main()
