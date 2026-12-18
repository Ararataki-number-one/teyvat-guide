#!/usr/bin/env python3
"""Check exact packed BGRA/C++ integer parity and strict model parsing."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import zlib


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--probe",type=Path,required=True)
    p.add_argument("--model",type=Path,required=True)
    p.add_argument("--golden",type=Path,required=True)
    p.add_argument("--external-only",action="store_true",help="test a candidate different from the native built-in")
    a=p.parse_args()
    records=json.loads(a.golden.read_text(encoding="utf-8"))
    assert records
    modes=[str(a.model.resolve())]+([] if a.external_only else ["-"])
    for mode in modes:
        for row in records:
            raw=zlib.decompress(base64.b64decode(row["bgra_zlib_base64"],validate=True))
            assert hashlib.sha256(raw).hexdigest()==row["sha256"]
            assert len(raw)==row["width"]*row["height"]*4
            expected=[row["score"],row["threshold"],int(row["accepted"]),*row["features"]]
            cli=subprocess.run([str(a.probe.resolve()),mode,row["head"],
                                str(row["width"]),str(row["height"])],
                               input=raw,capture_output=True,timeout=10,check=True)
            assert list(map(int,cli.stdout.split()))==expected,(mode,row["name"],cli.stdout)
    data=a.model.read_bytes()
    bad=[b"",data+b" EXTRA",data.replace(b"TGINT8 1",b"TGINT8 9",1),data+b" "*(4097-len(data))]
    with tempfile.TemporaryDirectory() as tmp:
        for v in bad:
            file=Path(tmp)/"wrong.tgint8"
            file.write_bytes(v)
            cli=subprocess.run([str(a.probe.resolve()),str(file),"interaction","1","1"],
                               input=bytes(4),capture_output=True,timeout=10)
            assert cli.returncode != 0 and not cli.stdout, cli
    print(json.dumps({"golden_per_mode":len(records),"tested_model_modes":len(modes),
                      "malformed_models_rejected":len(bad)}))


if __name__=="__main__":
    main()
