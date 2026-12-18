#!/usr/bin/env python3
"""Check Windows x64 native PE imports, subsystems and C ABI export entries."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import subprocess

from verify_r3_pe_suite import OBJECTS, verify_one
from package_r5 import START

DISALLOWED = {
    "ReadProcessMemory", "WriteProcessMemory", "CreateRemoteThread",
    "CreateRemoteThreadEx", "SetWindowsHookExA", "SetWindowsHookExW",
    "SendInput", "mouse_event", "keybd_event",
}
ABI={
    "gt_abi_version","gt_last_error","gt_open","gt_close","gt_info","gt_reset",
    "gt_configure","gt_set_scale_search","gt_seed","gt_track","gt_view_yaw",
    "gt_seed_pose","gt_cancel","gt_predict","gt_bigmap_reset","gt_bigmap_track",
}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin",type=Path,required=True)
    p.add_argument("--objdump",default="x86_64-w64-mingw32-objdump")
    p.add_argument("--out",type=Path,required=True)
    a=p.parse_args()
    rows=[]
    for name,(kind,aliases) in {**OBJECTS,START:("GUI",(START,))}.items():
        binary=next((a.bin/n for n in aliases if (a.bin/n).is_file()),None)
        if binary is None:
            raise FileNotFoundError(name)
        result=verify_one(name,kind,binary,a.objdump)
        output=subprocess.check_output([a.objdump,"-p",str(binary)],text=True,timeout=30)
        blocked=sorted(symbol for symbol in DISALLOWED if re.search(r"\b"+symbol+r"\b",output))
        result["disallowed_imports"]=blocked
        result["passed"] &= not blocked
        if name=="gtrack_core.dll":
            table=output.split("[Ordinal/Name Pointer] Table",1)[1].split("\n\n",1)[0]
            names=set(re.findall(r"^[ \t]*\[\s*\d+\](?:[ \t]+\+base\[\s*\d+\][ \t]+[0-9a-fA-F]+)?[ \t]+(\S+)[ \t]*$",table,re.M))
            result["required_exports"]=sorted(ABI)
            result["missing_exports"]=sorted(ABI-names)
            result["passed"] &= ABI<=names
        rows.append(result)
    report={"passed":all(x["passed"] for x in rows),"scope":"Static Windows PE imports/exports; not Windows runtime execution","native_pe":rows}
    a.out.write_text(json.dumps(report,indent=2,ensure_ascii=False)+"\n",encoding="utf-8")
    print(json.dumps({"passed":report["passed"],"native_pe":len(rows)},ensure_ascii=False))
    return int(not report["passed"])


if __name__=="__main__":
    raise SystemExit(main())
