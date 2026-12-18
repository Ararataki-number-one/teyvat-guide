#!/usr/bin/env python3
"""Reproducible R4 source and Win64 package; optional verified full data payload."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import sys
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile, ZipInfo

import package_r3 as baseline

ROOT = Path(__file__).resolve().parents[1]
OFFICIAL_BV = "BV1BMgj6MEz4"
MAINS = set(range(2, 30))
BASE = "TeyvatGuide_R4_Win64"
DATA_DIR = "data/snezhnaya_7_0"
DEMO_HASH = "af640220000cfe6312d4681758da377024df36c03ab6ad03614fb15199054ac3"


def validation_paths(data: Path, series_check: Path) -> tuple[dict[str, Path], dict]:
    """Validate integrity and fixture separation, not geographic accuracy."""
    sys.path.insert(0, str(ROOT))
    from learner.groute_learner.groute_io import read_archive
    from learner.groute_learner.series import validate_series
    from learner.groute_learner.series_catalog import read_doc, validate_manifest

    if data.is_symlink() or not data.is_dir():
        raise ValueError("Data must be a real directory")
    data = data.resolve(strict=True)
    manifest = data / "series.json"
    if not baseline.regular(data, manifest) or manifest.stat().st_size > 2 * 1024 * 1024:
        raise ValueError("Missing or invalid series manifest")
    doc = validate_manifest(read_doc(manifest))
    if doc["bvid"] != OFFICIAL_BV:
        raise ValueError("Wrong video series; the demo cannot be used as a real data pack")
    rows = {row["part"]: row for row in doc["parts"]}
    if set(rows) != set(range(1, 32)) or any(rows[n]["role"] != "main" for n in MAINS):
        raise ValueError("The complete 31P directory and all main parts are required")
    missing = sorted(n for n in MAINS if not rows[n].get("route"))
    if missing:
        raise ValueError("Main routes missing: " + ", ".join(f"P{n:02}" for n in missing))
    map_name = doc.get("map", "snezhnaya_7_0.gmap")
    if (not isinstance(map_name, str) or not re.fullmatch(r"[\w -]{1,140}\.gmap", map_name)
            or map_name.startswith((" ", "-")) or map_name.rstrip() != map_name):
        raise ValueError("Unsafe or unsupported map filename")
    map_path = data / map_name
    if not baseline.regular(data, map_path):
        raise ValueError("Bound map is not a local regular file")
    with map_path.open("rb") as src:
        if src.read(4) != b"GMAP":
            raise ValueError("Invalid map header")
    verified = validate_series(manifest, map_path)
    digest = doc.get("map_sha256")
    if not verified["map_verified"] or not digest or digest == DEMO_HASH:
        raise ValueError("Missing real map binding or matches demo map")
    entries = {"series.json": manifest, map_name: map_path}
    counts = {}
    for n in verified["verified_routes"]:
        name = rows[n]["route"]
        p = data / name
        route, _ = read_archive(p, decode_images=False)
        if n in MAINS and (not route["waypoints"] or not route["points"]):
            raise ValueError(f"P{n:02} needs both an observed trajectory and collection points")
        entries[name] = p
        counts[n] = len(route["points"])
    # The native validator also checks coordinates against physically mapped GMAP bounds.
    checked = subprocess.run([str(series_check.resolve(strict=True)), str(manifest), str(map_path)],
                             capture_output=True, text=True, encoding="utf-8", timeout=900)
    if checked.returncode or "SERIES OK" not in checked.stdout:
        raise ValueError("Native map or series verification failed: " + checked.stderr[:400])
    return {DATA_DIR + "/" + k: p for k, p in entries.items()}, {
        "catalog_parts": len(rows), "main_routes": len(MAINS), "compiled_routes": len(counts),
        "collection_points": sum(counts.values()), "map_sha256": digest
    }


def write(out: Path, prefix: str, entries: dict[str, Path | bytes]) -> None:
    if out.exists():
        raise FileExistsError(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    staging = out.with_suffix(out.suffix + ".partial")
    folded, sums = set(), {}
    for name, value in sorted(entries.items()):
        p = PurePosixPath(name)
        if (p.is_absolute() or ".." in p.parts or "\\" in name or len(name) > 218
                or name.casefold() in folded or name == "SHA256SUMS.txt"):
            raise ValueError("Unsafe package name: " + name)
        folded.add(name.casefold())
        sums[name] = baseline.sum256(value)
    manifest = "".join(f"{v}  {k}\n" for k, v in sums.items()).encode()
    with ZipFile(staging, "x", compression=ZIP_DEFLATED, compresslevel=6) as z:
        for k, p in sorted({**entries, "SHA256SUMS.txt": manifest}.items()):
            info = ZipInfo(f"{prefix}/{k}", date_time=baseline.STAMP)
            info.create_system = 3
            executable = isinstance(p, Path) and bool(p.stat().st_mode & stat.S_IXUSR)
            info.external_attr = (0o100755 if executable else 0o100644) << 16
            # Real high-resolution atlases need streaming and Zip64, not a huge read_bytes().
            info.compress_type = ZIP_STORED if PurePosixPath(k).suffix.lower() in (".groute", ".zip") else ZIP_DEFLATED
            if isinstance(p, bytes):
                z.writestr(info, p)
            else:
                info.file_size = p.stat().st_size
                with p.open("rb") as src, z.open(info, "w", force_zip64=(info.file_size >= 2**30)) as dst:
                    shutil.copyfileobj(src, dst, length=2**20)
    try:
        with ZipFile(staging) as z:
            if z.read(f"{prefix}/SHA256SUMS.txt") != manifest or len(z.infolist()) != len(sums)+1:
                raise ValueError("ZIP member count or checksum manifest mismatch")
            for name, digest in sums.items():
                with z.open(f"{prefix}/{name}") as member:
                    if hashlib.file_digest(member, "sha256").hexdigest() != digest:
                        raise ValueError("ZIP CRC/digest verification failed for " + name)
        staging.rename(out)
    finally:
        staging.unlink(missing_ok=True)
    print(json.dumps({"file":out.name,"bytes":out.stat().st_size,"members":len(sums)+1,
                      "sha256":baseline.sum256(out)}, ensure_ascii=False))


def main() -> None:
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("kind", choices=("source", "portable"))
    cli.add_argument("destination", type=Path)
    for name in ("bin", "demo", "runtime-python", "real-data", "series-check", "player-start"):
        cli.add_argument("--" + name, type=Path)
    a = cli.parse_args()
    baseline.SUFFIX.update({".svg",".png"})
    baseline.ROOT_FILES.update({"launcher_tk.py", "DELIVERY_REPORT_R4.md"})
    baseline.STARTER += ("launcher_tk.py", "DELIVERY_REPORT_R4.md")
    if a.kind == "source":
        if a.real_data or a.series_check:
            cli.error("Source package never includes user game media")
        write(a.destination, "teyvat-guide", baseline.source_files(ROOT))
        return
    entries = baseline.portable_files(ROOT, a.bin, a.demo, a.runtime_python, ROOT/"运行库与许可.md")
    if not a.player_start or not a.player_start.is_file():
        cli.error("--player-start needs the compiled GUI launcher")
    with a.player_start.open("rb") as app:
        if app.read(2)!=b"MZ": cli.error("--player-start is not a Windows executable")
    entries["打开荒泷派宝箱助手.exe"]=a.player_start
    if a.real_data:
        if not a.series_check:
            cli.error("--real-data needs a verified native --series-check")
        routes, facts = validation_paths(a.real_data, a.series_check)
        entries.update(routes)
    else:
        facts = {"catalog_parts":31, "main_routes":0, "compiled_routes":0,
                 "demo_routes":3, "real_data_included":False}
    facts["real_data_included"] = bool(a.real_data)
    entries["R4_CONTENTS.json"] = (json.dumps(facts, ensure_ascii=False, indent=2)+"\n").encode()
    write(a.destination, BASE, entries)


if __name__ == "__main__":
    main()
