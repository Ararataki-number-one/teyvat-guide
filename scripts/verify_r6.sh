#!/usr/bin/env bash
# Independent Linux validation of final release binaries and optional data/UI.
set -euo pipefail
cd "$(dirname "$0")/.."
work="${1:-$PWD/build-r6}"
[[ "$work" = /* ]] || work="$PWD/$work"
py="${PYTHON:-python3}"
args=()
if [[ -n "${R6_REAL_DATA:-}" ]]; then
    data="$(cd "$R6_REAL_DATA" && pwd)"
    args=("-DGT_R5_FULL_MAP=$data/snezhnaya_7_0.gmap" "-DGT_R6_V3_DIR=$data")
fi
export PYTHONDONTWRITEBYTECODE=1
for v in avx2 scalar; do
    simd=ON; [[ $v = avx2 ]] || simd=OFF
    "${CMAKE:-cmake}" -S . -B "$work/$v" -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release -DGT_ENABLE_AVX2="$simd" "${args[@]}"
    "${CMAKE:-cmake}" --build "$work/$v" --parallel "${JOBS:-4}"
    "${CTEST:-ctest}" --test-dir "$work/$v" --output-on-failure
done
"$py" -m unittest discover -s learner/tests -v
"$py" tests/r2_series_e2e.py --bin "$work/avx2/bin" --output "$(mktemp -d "$work/series-e2e.XXXXXXXX")"
if [[ -n "${R6_REAL_DATA:-}" ]]; then
    if [[ -n "${R6_ORIGINAL_ROUTES:-}" && -n "${R6_LUMA_PNG:-}" ]]; then
        "$py" scripts/audit_r6_routes.py --data "$data" --checker "$work/avx2/bin/tg-series-check" \
            --original "$R6_ORIGINAL_ROUTES" --png "$R6_LUMA_PNG" --out "$work/route-audit"
    else
        "$work/avx2/bin/tg-series-check" "$data/series.json" "$data/snezhnaya_7_0.gmap"
    fi
    if [[ -n "${R6_CHROMIUM:-}" ]]; then
        mkdir -p "$work/avx2/bin/demo"
        for asset in series.json series-demo.gmap P01.groute P02.groute P03.groute; do
            [[ -e "$work/avx2/bin/demo/$asset" ]] || cp "examples/synthetic_three_p/$asset" "$work/avx2/bin/demo/$asset"
        done
        "${BROWSER_PYTHON:-$py}" tests/r6_player_browser.py --data "$data" --bin "$work/avx2/bin" \
            --chromium "$R6_CHROMIUM" --screenshots "$work/chromium"
    fi
fi
if [[ -n "${R5_BIN:-}" && -n "${BENCH_CPU:-}" ]]; then
    "$py" scripts/compare_l1_r6.py --r5 "$R5_BIN" --r6 "$work/avx2/bin" --cpu "$BENCH_CPU" --out "$work/r6-l1.json"
fi
