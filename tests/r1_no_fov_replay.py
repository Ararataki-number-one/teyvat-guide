#!/usr/bin/env python3
"""Check the R0-origin FFmpeg fixture known to contain no camera cone."""
import argparse
import json
from pathlib import Path


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("telemetry",type=Path,nargs="+",
                   help="telemetry.ndjson from tests/e2e/run.py (lossless and/or H.264)")
    a=p.parse_args()
    false=0
    for file in a.telemetry:
        all_rows=[json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()]
        measured=[r for r in all_rows if r["status"] in ("local","global")]
        if len(measured)!=58 or any("view_yaw" not in row for row in measured):
            raise ValueError("not an R1 e2e telemetry with all 58 expected positions")
        failures=[r for r in measured if r["view_yaw"] is not None or r["view_yaw_confidence"]!=0]
        false+=len(failures)
        print(json.dumps({"fixture":file.parent.name,"negative_frames":len(measured),
                          "wrong_yaw_outputs":len(failures),
                          "wrong_t":[r.get("t") for r in failures]}))
    return int(bool(false))


if __name__=="__main__":
    raise SystemExit(main())
