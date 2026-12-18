#!/usr/bin/env bash
# Linux Release verification. Both scalar and AVX2 flags are compiled from source.
set -euo pipefail
repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"
root="${1:-$repo/build-r1}"
if [[ "$root" != /* ]]; then root="$PWD/$root"; fi
cmake_bin="${CMAKE:-cmake}"
ctest_bin="${CTEST:-ctest}"
py="${PYTHON:-python3}"
mkdir -p "$root"
"$cmake_bin" -S "$repo" -B "$root/scalar" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DGT_ENABLE_AVX2=OFF
"$cmake_bin" --build "$root/scalar" --parallel "${JOBS:-2}"
"$ctest_bin" --test-dir "$root/scalar" --output-on-failure
"$cmake_bin" -S "$repo" -B "$root/avx2" -DGT_ENABLE_AVX2=ON
./scripts/verify_linux.sh "$root/avx2" "$root/e2e"
"$py" tests/r1_no_fov_replay.py "$root/e2e/telemetry.ndjson"
"${CXX:-c++}" -std=c++20 -O3 -I runtime tests/r1_capture_intent.cpp -o "$root/r1-capture-intent"
"$root/r1-capture-intent"
"$py" tests/r1_model_parity.py --probe "$root/avx2/bin/tg-detector-probe" --model learner/models/detector.tgint8 --golden learner/models/golden.json
"$py" tests/r1_yaw_probe.py --bin "$root/avx2/bin" --json "$root/view-yaw.json"
"$py" tests/r1_yaw_probe.py --bin "$root/scalar/bin" --json "$root/view-yaw-scalar.json"
