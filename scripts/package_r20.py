#!/usr/bin/env python3
"""Create a clean source release and an in-place Win64 update, entirely offline."""
import argparse
import hashlib
import struct
import unicodedata
from pathlib import Path, PurePosixPath
from zipfile import ZipFile, ZIP_DEFLATED, ZipInfo

ROOT = Path(__file__).resolve().parents[1]
KNOWN = {
    "TeyvatGuide.exe": ("TeyvatGuide.exe",),
    "gtrack_core.dll": ("gtrack_core.dll",),
    "gmap_build.exe": ("gmap-build.exe", "gmap_build.exe"),
    "groute_check.exe": ("groute-check.exe", "groute_check.exe"),
    "series_check.exe": ("tg-series-check.exe", "series_check.exe"),
    "打开荒泷派宝箱助手.exe": ("打开荒泷派宝箱助手.exe", "tg-launcher-win.exe", "player_start.exe"),
}

def sha(data):
    return hashlib.sha256(data).hexdigest()

def files(tree):
    for p in sorted(tree.rglob("*")):
        q = p.relative_to(tree)
        if not p.is_file() or p.is_symlink() or any(
            t in {".git", "__pycache__", ".pytest_cache", ".venv", "CMakeFiles", "backups", "build", ".mypy_cache", "node_modules"} or
            t.startswith("build-") for t in q.parts
        ):
            continue
        if p.name.casefold() in {"config.json", "live_diag.log"} or p.name.endswith((".tg-auto","-wal","-shm",".tmp")):
            continue
        # The one small, deterministic example is a fixture, never the real atlas.
        synthetic = q.as_posix() == "examples/synthetic_three_p/series-demo.gmap"
        if not synthetic and p.suffix.lower() in {
            ".pyc", ".pyo", ".o", ".so", ".dll", ".exe", ".gmap", ".sqlite", ".db", ".wal",
        }:
            continue
        if p.stat().st_size > 10 * 1024 * 1024:
            raise ValueError(f"Unexpectedly large source member: {q.as_posix()}")
        yield q.as_posix(), p

def payload(items):
    return {name: path.read_bytes() for name, path in items}

def write_archive(out, prefix, entries):
    entries.pop("SHA256SUMS.txt", None)
    canonical = [unicodedata.normalize("NFC", k).casefold() for k in entries]
    if len(set(canonical)) != len(canonical):
        raise ValueError("Release members would collide on a case-insensitive filesystem")
    entries["SHA256SUMS.txt"] = "".join(
        f"{sha(data)}  {name}\n" for name, data in sorted(entries.items())
    ).encode("utf-8")
    temp = out.with_suffix(".tmp")
    try:
        with ZipFile(temp, "w", compression=ZIP_DEFLATED, compresslevel=9) as z:
            for name, data in sorted(entries.items()):
                member = PurePosixPath(prefix, name)
                if member.is_absolute() or ".." in member.parts or "\\" in name:
                    raise ValueError(f"Unsafe release member: {name}")
                info = ZipInfo(str(member), (2026, 12, 18, 0, 0, 0))
                info.compress_type = ZIP_DEFLATED
                info.external_attr = 0o100644 << 16
                z.writestr(info, data, compresslevel=9)
        with ZipFile(temp) as z:
            if z.testzip():
                raise ValueError("Release CRC verification failed")
            for name, original in entries.items():
                if sha(z.read(f"{prefix}/{name}")) != sha(original):
                    raise ValueError(f"Release byte verification failed: {name}")
        temp.replace(out)
    finally:
        if temp.exists():
            temp.unlink()

MAP_ICONS = ("chest", "oculus", "investigate", "wingdrop", "button", "blueprint", "mora", "spincrystal", "teleport")
SPRITES = ("itto_hero", "ushi_happy", "ushi_celebrate", "ushi_sleepy", "onikabuto")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin-dir", required=True, type=Path)
    parser.add_argument("--out-dir", required=True, type=Path)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    binaries = {}
    for name, candidates in KNOWN.items():
        choices = [args.bin_dir / c for c in candidates if (args.bin_dir / c).is_file()]
        if len(choices) != 1:
            raise ValueError(f"Exactly one built input is needed for {name}; found {choices}")
        data = choices[0].read_bytes()
        if data[:2] != b"MZ":
            raise ValueError(f"Non-PE input: {choices[0]}")
        binaries[name] = data
    src = payload(files(ROOT))
    required = ("launcher.py", "launcher_tk.py", "DELIVERY_REPORT_R20.md", "docs/R20-UPDATE.md", "快速上手指南.md")
    if not all(x in src for x in required):
        raise ValueError("Missing installer-facing documentation")
    png_signature = b"\x89PNG\r\n\x1a\n"
    sprites = tuple("learner/player_ui/"+x+".png" for x in SPRITES) + tuple(
        "assets/itto/"+x+"_hud.png" for x in SPRITES
    )
    for name in sprites:
        if name not in src or not src[name].startswith(png_signature) or len(src[name]) > 512 * 1024:
            raise ValueError(f"Missing or invalid release sprite: {name}")
    map_icons = tuple(f"assets/map_icons/pin_{key}.png" for key in MAP_ICONS)
    for name in map_icons:
        data = src.get(name, b"")
        if not 33 < len(data) < 65536 or data[:16] != png_signature + b"\x00\x00\x00\x0dIHDR" or (
                struct.unpack(">IIBB", data[16:26]) != (64, 64, 8, 6)):
            raise ValueError(f"Missing or invalid 64x64 RGBA map icon: {name}")
    for key in MAP_ICONS:
        native, web = f"assets/map_icons/pin_{key}.png", f"learner/player_ui/pin_{key}.png"
        if src.get(web) != src[native]:
            raise ValueError(f"Bundled launcher icon must match native bytes: {web}")
    game = {k:v for k,v in src.items() if k in required or k in sprites or k in map_icons or
            k.startswith(("learner/", "data/snezhnaya_7_0/"))}
    # Source includes all tests; update does not need learner test runners.
    game = {k:v for k,v in game.items() if not k.startswith("learner/tests/")}
    sidecars = {"data/snezhnaya_7_0/" + n for n in ("official_collectibles.json", "official_teleports.json", "nav_grid.bin")}
    if {name for name in game if name.startswith("data/")} != sidecars:
        raise ValueError("Do not store game progress or other data in the update ZIP")
    write_archive(args.out_dir/"teyvat_guide_r20.zip","teyvat-guide",src)
    write_archive(args.out_dir/"teyvat_guide_r20_win64_bin.zip","TeyvatGuide_R20_Update",{**game,**binaries})

if __name__ == "__main__":
    main()
