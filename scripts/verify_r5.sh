#!/usr/bin/env bash
# Optional R5_REAL_DATA=/path/to/verified/data/snezhnaya_7_0 enables full-map certification.
set -euo pipefail
cd "$(dirname "$0")/.."
work="${1:-$PWD/build-r5}"
[[ "$work" = /* ]] || work="$PWD/$work"
py="${PYTHON:-python3}"
args=()
if [[ -n "${R5_REAL_DATA:-}" ]]; then
    data="$(cd "$R5_REAL_DATA" && pwd)"
    args=("-DGT_R5_FULL_MAP=$data/snezhnaya_7_0.gmap")
fi
export PYTHONDONTWRITEBYTECODE=1
for v in avx2 scalar; do
    simd=ON; [[ $v = avx2 ]] || simd=OFF
    "${CMAKE:-cmake}" -S . -B "$work/$v" -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release -DGT_ENABLE_AVX2="$simd" "${args[@]}"
    "${CMAKE:-cmake}" --build "$work/$v" --parallel "${JOBS:-4}"
    "${CTEST:-ctest}" --test-dir "$work/$v" --output-on-failure
done
"$py" -m unittest discover -s learner/tests -v
if [[ -n "${R5_REAL_DATA:-}" ]]; then
    "$py" scripts/audit_r5_routes.py "$data" --native-check "$work/avx2/bin/tg-series-check" \
        --fixture tests/fixtures/genshin7/real_genshin7_calibration.json --out "$work/route-audit"
fi
if [[ -n "${R4_BIN:-}" && -n "${R2_FIXTURES:-}" ]]; then
    "$py" scripts/verify_r5_regression.py --baseline "$R4_BIN" --candidate "$work/avx2/bin" \
        --r2-fixture-tree "$R2_FIXTURES" --output "$work/r5-regression.json"
fi
