#!/usr/bin/env python3
"""Package R7 source/fixtures or a six-file Windows hot update."""
from __future__ import annotations
import argparse
from pathlib import Path
import package_r3 as r3
import package_r4 as r4
from package_r5 import bin_zip, windows_files

ROOT=Path(__file__).resolve().parents[1]

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("kind", choices=("source","bin"))
    p.add_argument("destination", type=Path)
    p.add_argument("--bin",type=Path)
    p.add_argument("--player-start",type=Path)
    a=p.parse_args()
    if a.kind=="bin":
        bin_zip(a.destination,windows_files(a.bin,a.player_start))
        return
    if a.bin or a.player_start:
        p.error("Source does not accept binaries")
    r3.SUFFIX.update({".svg",".png"})
    r3.ROOT_FILES.update({"launcher_tk.py", "DELIVERY_REPORT_R4.md", "DELIVERY_REPORT_R5.md",
                         "DELIVERY_REPORT_R6.md","DELIVERY_REPORT_R7.md"})
    r3.STARTER += ("launcher_tk.py","DELIVERY_REPORT_R7.md")
    files=r3.source_files(ROOT)
    fixture=ROOT/"tests/fixtures/genshin7_live/P02_v4_tp.groute"
    if not r3.regular(ROOT,fixture):
        raise ValueError("Missing original, user-supplied V4 integration fixture")
    files[fixture.relative_to(ROOT).as_posix()]=fixture
    if any(p.endswith("snezhnaya_7_0.gmap") or p.endswith("snezhnaya_7_0_luma.png") for p in files):
        raise ValueError("Do not bundle the full official map in the hot update")
    r4.write(a.destination,"teyvat-guide",files)

if __name__=="__main__":
    main()
