#!/usr/bin/env python3
"""Check PE machine and direct DLL names of the portable Python/Tk subset."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import re
import subprocess
from verify_r3_pe_suite import platform_dll

PY_OS_EXTRA={"comdlg32.dll","imm32.dll","oleacc.dll","propsys.dll","secur32.dll",
             "version.dll","userenv.dll","ws2_32.dll","iphlpapi.dll","uxtheme.dll","psapi.dll",
             "pathcch.dll","shcore.dll","msimg32.dll","netapi32.dll","crypt32.dll",
             "cfgmgr32.dll","authz.dll","ncrypt.dll","normaliz.dll","setupapi.dll"}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("runtime",type=Path)
    p.add_argument("--objdump",default="x86_64-w64-mingw32-objdump")
    p.add_argument("--json",type=Path)
    a=p.parse_args()
    base=a.runtime.resolve()
    dlls=defaultdict(list)
    for path in base.rglob("*"):
        if path.suffix.lower()==".dll" and path.is_file():
            dlls[path.name.casefold()].append(path)
    start=[base/"python.exe",base/"pythonw.exe",base/"DLLs/_tkinter.pyd",base/"DLLs/_ctypes.pyd"]
    for pattern in ("Lib/site-packages/numpy/_core/_multiarray_umath*.pyd","Lib/site-packages/PIL/_imaging.*.pyd"):
        files=list(base.glob(pattern))
        if len(files)!=1: raise ValueError(f"Missing or duplicate executable selector {pattern}")
        start+=files
    seen=set(); result=[]
    while start:
        cur=start.pop()
        if cur in seen: continue
        seen.add(cur)
        res=subprocess.run([a.objdump,"-f","-p",str(cur)],capture_output=True,text=True,check=True)
        text=res.stdout
        names=sorted(set(re.findall(r"DLL Name:\s+(\S+)",text)),key=str.casefold)
        missing=[]; bundled=[]; system=[]
        for n in names:
            small=n.casefold()
            if platform_dll(n) or small in PY_OS_EXTRA: system.append(n)
            elif len(dlls[small])==1:
                start+=dlls[small];bundled.append(dlls[small][0].relative_to(base).as_posix())
            else: missing.append(n)
        result.append({"file":cur.relative_to(base).as_posix(),"x64":("file format pei-x86-64" in text and "PE32+" in text),
                       "system":system,"bundled":bundled,"missing_or_ambiguous":missing})
    init=base/"tcl/tcl8.6/init.tcl"
    tk=base/"tcl/tk8.6/tk.tcl"
    ok=init.is_file() and tk.is_file() and all(x["x64"] and not x["missing_or_ambiguous"] for x in result)
    data={"passed":ok, "scope":"PE machine, direct static imports and Tcl/Tk files; not a Windows execution test",
          "Tcl_Tk_data_present":init.is_file() and tk.is_file(),"runtime_members":result}
    out=json.dumps(data,indent=2)+"\n"
    if a.json: a.json.write_text(out,encoding="utf-8")
    print(out,end="")
    return int(not ok)


if __name__=="__main__":
    raise SystemExit(main())
