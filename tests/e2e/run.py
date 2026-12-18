#!/usr/bin/env python3
"""Exercise actual gmap-build, FFmpeg, gtrack C ABI, groute learner CLI and reviewer.

Ground truth is used only after extraction; no positions or labels are passed to
the learner. Run from any directory. Requires a fresh output directory.
"""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import time

from PIL import Image
import PIL
import numpy as np

from fixture import FPS, N, REGIONS, generate, truth

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from learner.groute_learner.groute_io import read_archive, sha256  # noqa: E402


def run(cmd):
    result = subprocess.run([str(x) for x in cmd], cwd=ROOT, capture_output=True, encoding="utf-8",
                            errors="replace", timeout=240)
    if result.returncode:
        raise RuntimeError(f"{cmd[0]} exited {result.returncode}\n{result.stdout}\n{result.stderr}")
    return result.stdout.strip()


def require(condition, detail):
    if not condition:
        raise AssertionError(detail)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin", type=Path, required=True, help="Directory with gmap-build and gtrack_core")
    p.add_argument("--output", type=Path, required=True, help="New or empty output directory")
    p.add_argument("--lossy", action="store_true", help="Use lossy H.264 4:2:0 instead of FFV1")
    p.add_argument("--hwaccel", default="auto", help="Requested FFmpeg decoder; CPU fallback permitted")
    args = p.parse_args()
    bins, out = args.bin.resolve(), args.output.resolve()
    if out.exists() and any(out.iterdir()):
        raise SystemExit("Please use an empty output directory")
    exe = bins / ("gmap-build.exe" if sys.platform == "win32" else "gmap-build")
    library = bins / {"win32": "gtrack_core.dll", "darwin": "libgtrack_core.dylib"}.get(
        sys.platform, "libgtrack_core.so"
    )
    if not exe.is_file() or not library.is_file():
        raise SystemExit(f"Expected {exe.name} and {library.name} in --bin")
    start = time.monotonic()
    generate(out, args.lossy)
    m, v, r = [out / f"synthetic.{ext}" for ext in ("gmap", "mkv", "groute")]
    build = run([exe, "--output", m, "--pixels-per-meter", 1, out / "surface.png", out / "underground.png"])
    base = [sys.executable, "-B", "-X", "utf8", "-m", "learner"]
    boxes = [v for name, rect in REGIONS.items() for v in ("--" + name, ",".join(str(i) for i in rect))]
    run([*base, "calibrate", v, "--at", "2.5", *boxes, "-o", out / "calibration.png"])
    telemetry = out / "telemetry.ndjson"
    # SRT is discovered from the source stem, as for a user's local recording.
    learned = json.loads(run([
        *base, "learn", v, "--core", library, "--map", m, "--hwaccel", args.hwaccel, "--fps", FPS,
        *boxes, "--chapters", out / "chapters.json", "--telemetry", telemetry,
        "--review", out / "review.html", "-o", r
    ]))
    checked = json.loads(run([*base, "validate", r, "--map", m]))
    require(checked["valid"] and checked["map_verified"], "Validation or map binding failed")
    with Image.open(out / "calibration.png") as image:
        require(image.size == (960, 540), "Unexpected calibration size")
    require((out / "review.html").stat().st_size > r.stat().st_size, "Reviewer was not generated")
    route, thumbs = read_archive(r)
    samples = [json.loads(line) for line in telemetry.read_text(encoding="utf-8").splitlines()]
    require(len(samples) == N, "Duplicated or missing decoded frames")
    errors = []
    for i, row in enumerate(samples):
        expected = truth(i)
        require(abs(i / FPS - row["t"]) < 1e-5, f"Wrong timestamp at sample {i}")
        if isinstance(expected, str):
            require(row["status"] == expected and "x" not in row, f"Bad cut at sample {i}")
        else:
            x, y, layer = expected
            require(row["status"] in ("local", "global"), f"Missing position {i}")
            require(row["layer"] == layer, f"Wrong layer {i}")
            errors.append(math.hypot(row["x"] - x, row["y"] - y))
    require(max(errors) < 1.2, f"Position error {max(errors)} px exceeds tolerance")
    require([c["reason"] for c in route["cuts"]] == ["black", "white"], "Unexpected cuts")
    waypoints, points = route["waypoints"], route["points"]
    require({(w["segment"], w["layer"]) for w in waypoints} == {(0, 0), (1, 1), (2, 0)}, "Segment leak")
    require(6 <= len(waypoints) <= len(errors) / 2, "No effective simplification")
    require(len(route["chapters"]) == 3, "Chapter import failed")
    require(len(points) == 2 == len(thumbs), "False positive or missed event")
    for idx, (t, kind, word) in enumerate(((3.25, "chest", "火把"), (9.25, "oculus", "神瞳"))):
        pt = points[idx]
        require(pt["kind"] == kind and word in pt["hint"], f"Bad caption {idx}")
        require(pt["label"] == 22 + idx, "Counter OCR missing")
        require(pt["t"] == t and pt["thumbnail_t"] == t - 2, "Wrong event or preview time")
        require({"counter:+1", "prompt:gone", "loot:row", "caption"} <= set(pt["evidence"]),
                "Signal fusion failed")
        require(any(all(w[k] == pt[k] for k in ("t", "x", "y", "segment", "layer")) for w in waypoints),
                "An event waypoint was simplified away")
    report = {
        "fixture": "synthetic only; not footage from a game or video creator",
        "python": platform.python_version(), "Pillow": PIL.__version__, "numpy": np.__version__,
        "ffmpeg": run(["ffmpeg", "-version"]).splitlines()[0],
        "encoding": "H264 CRF 22 4:2:0" if args.lossy else "FFV1 lossless",
        "builder": build, "sha256": {"map": sha256(m), "route": sha256(r), "native": sha256(library)},
        "position_error_px": {
            "n": len(errors), "median": round(statistics.median(errors), 6),
            "p95": round(float(np.percentile(errors, 95)), 6), "max": round(max(errors), 6)
        },
        "events": [{"t": p["t"], "label": p["label"], "thumbnail_t": p["thumbnail_t"],
                    "kind": p["kind"], "evidence": p["evidence"]} for p in points],
        "learn": {k: v for k, v in learned.items() if k != "output"}, "validate": checked,
        "elapsed_seconds": round(time.monotonic() - start, 3)
    }
    (out / "metrics.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
