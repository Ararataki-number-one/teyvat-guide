#!/usr/bin/env python3
"""Run the existing six PE checks and verify the R11 native sound import."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--bin", required=True, type=Path)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--objdump", default="x86_64-w64-mingw32-objdump")
    a = ap.parse_args()
    existing = Path(__file__).resolve().with_name("verify_r9_pe.py")
    subprocess.run([sys.executable, str(existing), "--bin", str(a.bin),
                    "--objdump", a.objdump, "--out", str(a.out)], check=True, timeout=90)
    text = subprocess.check_output([a.objdump, "-p", str(a.bin / "TeyvatGuide.exe")],
                                   text=True, timeout=30)
    report = json.loads(a.out.read_text(encoding="utf-8"))
    companion = next(r for r in report["native_pe"] if r["name"] == "TeyvatGuide.exe")
    sound = "winmm.dll" in {str(x).casefold() for x in companion["direct_imports"]} and bool(
        re.search(r"\bPlaySoundW\b", text))
    companion["sound_winmm_PlaySoundW"] = sound
    report["passed"] = report["passed"] and sound
    a.out.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(json.dumps({"passed": report["passed"], "native_pe": len(report["native_pe"]),
                      "sound_winmm_PlaySoundW": sound}))
    return int(not report["passed"])


if __name__ == "__main__":
    raise SystemExit(main())
