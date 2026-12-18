#!/usr/bin/env python3
"""Create a verified R6 full portable ZIP, then derive the mapless delivery."""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import shutil
import tempfile
from zipfile import ZipFile

import package_r3 as r3
import package_r4 as r4
from package_r5 import windows_files, expected_data_sha
from check_r6_zip import PREFIX, ATLAS, audit_archive, manifest_path


ROOT = Path(__file__).resolve().parents[1]


def without_map_from(full: Path, destination: Path) -> None:
    checked = audit_archive(full, full=True)
    with tempfile.TemporaryDirectory(prefix="tg-r6-release-") as tmp, ZipFile(full) as archive:
        base = Path(tmp)
        values: dict[str,Path] = {}
        for name in checked["checksums"]:
            if name == ATLAS:
                continue
            path = base / name
            path.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(manifest_path(name)) as source, path.open("xb") as out:
                shutil.copyfileobj(source, out, length=1 << 20)
            path.chmod((archive.getinfo(manifest_path(name)).external_attr >> 16) & 0o777)
            values[name] = path
        r4.write(destination, PREFIX, values)
    slim = audit_archive(destination, full=False)
    if slim["checksums"] != {k:v for k,v in checked["checksums"].items() if k != ATLAS}:
        raise ValueError("Mapless ZIP is not a byte-identical payload subset")

def main() -> None:
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("kind", choices=("source","portable"))
    cli.add_argument("destination", type=Path)
    for key in ("bin","demo","runtime-python","real-data","series-check","player-start","without-map-from"):
        cli.add_argument("--"+key,type=Path)
    a = cli.parse_args()
    r3.SUFFIX.update({".svg",".png"})
    r3.ROOT_FILES.update({"launcher_tk.py","DELIVERY_REPORT_R4.md","DELIVERY_REPORT_R5.md","DELIVERY_REPORT_R6.md"})
    if a.kind == "source":
        if any(getattr(a,k) is not None for k in ("bin","demo","runtime_python","real_data","series_check","player_start","without_map_from")):
            cli.error("Source is independent of binary and real data inputs")
        r3.STARTER += ("launcher_tk.py","DELIVERY_REPORT_R6.md")
        source = r3.source_files(ROOT)
        if any(k.endswith((".gmap",".groute")) and not k.startswith("examples/synthetic_three_p/") for k in source):
            raise ValueError("Only demonstration assets are allowed in source")
        r4.write(a.destination, "teyvat-guide", source)
        return
    if a.without_map_from:
        if any(getattr(a,k) is not None for k in ("bin","demo","runtime_python","real_data","series_check","player_start")):
            cli.error("Mapless delivery must come solely from the checked full ZIP")
        without_map_from(a.without_map_from, a.destination)
        return
    if not a.real_data or not a.series_check:
        cli.error("The full portable build requires --real-data and --series-check")
    binaries = windows_files(a.bin,a.player_start)
    real, facts = r4.validation_paths(a.real_data,a.series_check)
    if facts["map_sha256"] != expected_data_sha or facts["compiled_routes"] != 28:
        raise ValueError("Expected the complete V3 atlas and all 28 routes")
    m = json.loads(real[r4.DATA_DIR+"/series.json"].read_bytes())
    if (m.get("review_status"),m.get("evidence"),m.get("auto_mark_allowed"),m.get("auto_mark_requires_opt_in"),m.get("default_scale")) != (
        "anchor_verified_v3","v3_supplied_video_routes_anchor_checked",True,True,1.43):
        raise ValueError("Missing validated V3 policy or default scale")
    r3.STARTER += ("launcher_tk.py","DELIVERY_REPORT_R6.md")
    entries = r3.portable_files(ROOT,a.bin,a.demo,a.runtime_python,ROOT/"运行库与许可.md")
    entries.update(binaries)
    entries.update(real)
    entries["R6_CONTENTS.json"]=(json.dumps({**facts,
        "route_release":"V3", "default_scale":1.43,
        "anchor_verification":"P02@75s; intermediate waypoint interpolation, not a complete gameplay audit",
        "atlas_for_mapless_release": ATLAS},ensure_ascii=False,indent=2)+"\n").encode()
    r4.write(a.destination,PREFIX,entries)
    audit_archive(a.destination,full=True)


if __name__ == "__main__":
    main()
