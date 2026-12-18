#!/usr/bin/env python3
"""Audit the six x64 PEs, forbidden imports and EXACT unchanged 16-symbol C ABI."""
import argparse, json, re, subprocess, sys
from pathlib import Path
from verify_r9_pe import ABI


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--bin",required=True,type=Path);ap.add_argument("--objdump",required=True)
    ap.add_argument("--out",required=True,type=Path);a=ap.parse_args()
    subprocess.run([sys.executable,str(Path(__file__).with_name("verify_r11_pe.py")),
                    "--bin",str(a.bin),"--objdump",a.objdump,"--out",str(a.out)],check=True)
    report=json.loads(a.out.read_bytes())
    text=subprocess.check_output([a.objdump,"-p",str(a.bin/"gtrack_core.dll")],text=True,timeout=30)
    table=text.split("[Ordinal/Name Pointer] Table",1)[1].split("\n\n",1)[0]
    names=set(re.findall(r"^\s*\[\s*\d+\](?:[ \t]+\+base\[\s*\d+\][ \t]+[a-fA-F0-9]+)?[ \t]+(\S+)[ \t]*$",table,re.M))
    exact=names==ABI and len(names)==16
    report["exact_c_abi_exports"]=sorted(names);report["exact_16_exports"]=exact
    report["passed"] &= exact
    a.out.write_text(json.dumps(report,indent=2,ensure_ascii=False)+"\n",encoding="utf8")
    print("R16 native PE audit: 6 x64 images, exact 16 exports:",exact)
    return int(not report["passed"])
if __name__=="__main__": sys.exit(main())
