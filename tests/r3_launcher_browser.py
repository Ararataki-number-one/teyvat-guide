#!/usr/bin/env python3
"""Offline launcher-created pages. No HTTP server, external media or existing browser profile."""
import argparse
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory

from playwright.sync_api import expect, sync_playwright

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from learner.launcher_core import demo_series, review_page, load_catalog
from learner.groute_learner.series_catalog import write_doc
from learner.groute_learner.groute_io import read_archive
from r1_learner_csp import sealed


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--chromium",default=shutil.which("chromium"))
    args=parser.parse_args()
    with TemporaryDirectory() as temp,sync_playwright() as pw:
        out=Path(temp)
        doc=demo_series()
        single=doc.parent/"P02.groute"
        catalog=out/"metadata.json"
        write_doc(load_catalog(),catalog)
        scenarios=(("all",doc,32<<20),("explicit",doc,0),("single",single,0),
                   ("catalog",catalog,0),("empty",None,0))
        browser=pw.chromium.launch(executable_path=args.chromium,headless=True)
        ctx=browser.new_context(offline=True,accept_downloads=True,viewport={"width":1080,"height":860})
        page=ctx.new_page()
        page.set_default_timeout(8000)
        page.add_init_script("""window.violations=[];
            document.addEventListener("securitypolicyviolation", e=>window.violations.push(e.blockedURI));""")
        requests,errors=[],[]
        page.on("request",lambda req:requests.append(req.url))
        page.on("pageerror",lambda e:errors.append(str(e)))
        try:
            for name,source,limit in scenarios:
                dest=out/(name+".html")
                linked,rest=review_page(source,dest,embed_limit=limit)
                html=dest.read_text(encoding="utf-8")
                assert html==sealed(html) and "connect-src 'none'" in html
                page.goto(dest.as_uri())
                if name=="all":
                    assert len(linked)==3 and not rest
                    expect(page.locator("#seriesSummary")).to_contain_text("已打开 3 / 3")
                    page.locator('#partGrid [data-part="3"]').click()
                    expect(page.locator("#differences")).to_contain_text("缺号：枪械蓝图 64")
                    expect(page.locator("#differences")).to_contain_text("标题外：枪械蓝图 63")
                    with page.expect_download() as save:
                        page.locator("#save").click()
                    assert save.value.suggested_filename=="P03.groute"
                    saved=out/"P03.groute"
                    save.value.save_as(saved)
                    assert read_archive(saved)==read_archive(doc.parent/"P03.groute")
                elif name=="explicit":
                    assert not linked and len(rest)==3
                    expect(page.locator("#seriesSummary")).to_contain_text("已打开 0 / 3")
                    page.locator("#partsUpload").set_input_files(single)
                    expect(page.locator("#seriesSummary")).to_contain_text("已打开 1 / 3")
                    expect(page.locator("#workspace")).to_be_visible()
                elif name=="single":
                    expect(page.locator("#workspace")).to_be_visible()
                    expect(page.locator("#series")).to_be_hidden()
                    expect(page.locator("#source")).to_contain_text("合成第2段")
                elif name=="catalog":
                    expect(page.locator("#partGrid button")).to_have_count(31)
                    expect(page.locator("#workspace")).to_be_hidden()
                else:
                    expect(page.locator("#empty")).to_be_visible()
                assert not page.evaluate("window.violations.length"),name
            assert not errors,errors
            assert not [r for r in requests if r.startswith(("http:","https:"))],requests
            print(f"PASS Chromium {browser.version}: all 3 P auto-linked, explicit fallback, P3 conflict + "
                  "round-trip, single P, 31P title-only, blank. No network/CSP errors.")
        finally:
            browser.close()


if __name__=="__main__":
    main()
