#!/usr/bin/env bash
# Optional: R7_ATLAS=/path/snezhnaya_7_0.gmap R7_MIXED_DIR=/path/mixed
# R7_V3_RELEASE may point to the exact previous V3 release (for regression).
set -euo pipefail
cd "$(dirname "$0")/.."
work="${1:-$PWD/build-r7}"
[[ "$work" = /* ]] || work="$PWD/$work"
opts=()
if [[ -n "${R7_ATLAS:-}" ]]; then
    opts+=("-DGT_R5_FULL_MAP=$R7_ATLAS" "-DGT_R7_FULL_MAP=$R7_ATLAS")
fi
if [[ -n "${R7_MIXED_DIR:-}" ]]; then
    opts+=("-DGT_R7_MIXED_DIR=$R7_MIXED_DIR")
fi
if [[ -n "${R7_V3_RELEASE:-}" ]]; then
    opts+=("-DGT_R6_V3_DIR=$R7_V3_RELEASE")
fi
export PYTHONDONTWRITEBYTECODE=1
for mode in avx2 scalar; do
    simd=ON; [[ "$mode" = avx2 ]] || simd=OFF
    "${CMAKE:-cmake}" -S . -B "$work/$mode" -DCMAKE_BUILD_TYPE=Release -DGT_ENABLE_AVX2="$simd" \
        -DBUILD_TESTING=ON "${opts[@]}"
    "${CMAKE:-cmake}" --build "$work/$mode" --parallel "${JOBS:-4}"
    "${CTEST:-ctest}" --test-dir "$work/$mode" --output-on-failure
done
"${PYTHON:-python3}" -m unittest discover -s learner/tests -v
