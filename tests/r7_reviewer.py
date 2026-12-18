#!/usr/bin/env python3
"""Offline editor: retain the actual P02 V4 maps and report invalid segment links."""
import argparse
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile, ZIP_STORED
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from learner.groute_learner.groute_io import read_archive
from r1_learner_csp import FILE, sealed

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--route",required=True,type=Path)
    p.add_argument("--chromium",required=True,type=Path)
    args=p.parse_args()
    html=FILE.read_text(encoding="utf-8")
    assert html==sealed(html) and "connect-src 'none'" in html
    original,images=read_archive(args.route)
    assert len(original["teleports"])==6 and len(images)==33
    with TemporaryDirectory() as root,sync_playwright() as pw:
        browser=pw.chromium.launch(executable_path=str(args.chromium.resolve()),headless=True,
          args=["--disable-gpu","--disable-background-networking","--disable-sync","--no-sandbox"])
        page=browser.new_page(offline=True,accept_downloads=True,viewport={"width":1280,"height":920})
        errors=[]
        page.on("pageerror",lambda e:errors.append(str(e)))
        page.on("request",lambda r:errors.append(r.url) if r.url.startswith(("https:","http:")) else None)
        page.goto(FILE.as_uri())
        broken=Path(root)/"duplicate.groute"
        with ZipFile(broken,"w",compression=ZIP_STORED) as z:
            invalid={**original,"teleports":original["teleports"]+original["teleports"][:1]}
            z.writestr("route.json",json.dumps(invalid))
            for key,data in images.items():
                z.writestr(key,data)
        page.set_input_files("#upload",broken)
        page.wait_for_selector("#feedback.error",timeout=5000)
        assert "重复" in page.locator("#feedback").inner_text() and not page.locator("#workspace").is_visible()
        page.set_input_files("#upload",args.route)
        page.wait_for_selector("#workspace",timeout=5000)
        assert page.locator("#rows button").count()==27
        page.fill("#hint","本地测试 · 仅核对这个点")
        page.click("#apply")
        with page.expect_download(timeout=5000) as download:
            page.click("#save")
        out=Path(root)/"reviewed.groute"
        download.value.save_as(out)
        after,assets=read_archive(out)
        assert after["points"][0]["hint"]=="本地测试 · 仅核对这个点"
        assert after["teleports"]==original["teleports"] and after["waypoints"]==original["waypoints"]
        assert assets==images and not errors,errors
        browser.close()
        print("CSP sealed; duplicate anchor rejected. P02 V4 edit/export/reopen: all 6 anchors, 71 waypoints and 33 WebP assets preserved; 0 HTTP requests.")
if __name__=="__main__":
    main()
