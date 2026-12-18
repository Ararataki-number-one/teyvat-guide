#!/usr/bin/env bash
# Compare released R20 against the SAME build forced through the broad branch.
# Usage: bash scripts/bench_r20_broad_linux.sh RELEASE_BUILD ATLAS LUMA OUT_JSON
# Linux, Release Makefiles build using the current sources (gtrack_core target).
set -euo pipefail
[ "$#" = 4 ] || { echo "usage: $0 RELEASE_BUILD ATLAS LUMA OUT_JSON" >&2; exit 2; }
src="$(cd "$(dirname "$0")/.." && pwd)"; build="$(cd "$1" && pwd)"
tmp="$(mktemp -d)"; trap 'rm -rf -- "$tmp"' EXIT
python3 - "$src/core/tracker/bigmap.cpp" "$tmp/broad.cpp" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
old='auto [f,p]=locked(fast_optimize(prediction),true);'
assert s.count(old)==1
Path(sys.argv[2]).write_text(s.replace(old,'Fit f{};Proof p{};'))
PY
"${CXX:-c++}" -std=c++20 -O3 -DNDEBUG -fPIC -fvisibility=hidden -I"$src/core/tracker" -c "$tmp/broad.cpp" -o "$tmp/broad.o"
"${CXX:-c++}" -shared -o "$tmp/broad.so" "$build/CMakeFiles/gtrack_core.dir/core/api/gtrack_c_api.cpp.o" "$tmp/broad.o" "$build/libgt_engine.a"
OPENBLAS_NUM_THREADS=1 python3 "$src/scripts/compare_r20_bigmap.py" --r19 "$tmp/broad.so" --r20 "$build/bin/libgtrack_core.so" --atlas "$2" --luma "$3" --report "$tmp/report.json" --repeats 3
python3 - "$tmp/report.json" "$4" <<'PY'
import json,sys
from pathlib import Path
r=json.loads(Path(sys.argv[1]).read_text())
r['r20_forced_broad']=r.pop('r19')
Path(sys.argv[2]).write_text(json.dumps(r,indent=2)+'\n')
PY
