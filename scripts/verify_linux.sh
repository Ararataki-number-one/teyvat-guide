#!/usr/bin/env bash
set -euo pipefail
repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"
build="${1:-$repo/build-linux}"
out="${2:-$build/verify}"
cmake_bin="${CMAKE:-cmake}"
ctest_bin="${CTEST:-ctest}"
py="${PYTHON:-python3}"
cc="${CC:-cc}"
cxx="${CXX:-c++}"
"$cmake_bin" -S "$repo" -B "$build" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
"$cmake_bin" --build "$build" --parallel "${JOBS:-2}"
"$ctest_bin" --test-dir "$build" --output-on-failure
"$build/bin/gtrack-bench" "${BENCH_FRAMES:-300}"
"$py" -m unittest discover -s learner/tests -v
mkdir -p "$out"
if [[ -n "$(find "$out" -mindepth 1 -maxdepth 1 -print -quit)" ]]; then
    echo "Provide an empty integration output directory: $out" >&2
    exit 2
fi
"$py" tests/e2e/run.py --bin "$build/bin" --output "$out"
"$py" -m learner validate "$out/synthetic.groute" --map "$out/synthetic.gmap"
"$build/bin/groute-check" "$out/synthetic.groute" "$out/synthetic.gmap"
"$cc" -std=c11 -Wall -Wextra -Werror tests/abi_c_smoke.c -L"$build/bin" \
    -Wl,-rpath,"$build/bin" -lgtrack_core -o "$build/abi_c_smoke"
"$build/abi_c_smoke" "$out/synthetic.gmap"
"$py" tests/check_wire.py "$out/synthetic.groute"
"$cxx" -std=c++20 -O3 -I runtime tests/detector_smoke.cpp runtime/detector/detector.cpp runtime/detector/int8.cpp -o "$build/detector_smoke"
"$build/detector_smoke"
