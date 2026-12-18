#!/usr/bin/env bash
# Offline regression; R16_FIXTURES points to the unpacked R8 assets PLUS
# the previous real-live beach/snow images and P02 V4 sample. No downloads.
set -euo pipefail
cd "$(dirname "$0")/.."
export PYTHONDONTWRITEBYTECODE=1
root="$PWD"
work="${1:-$root/build-r16}"
[[ "$work" == /* ]] || work="$root/$work"
opts=()
if [[ -n "${R16_FIXTURES:-}" ]]; then
    fixture="$(cd "$R16_FIXTURES" && pwd)"
    opts+=("-DGT_R8_FIXTURES=$fixture")
    if [[ -f "$fixture/P02_v4_tp.groute" ]]; then
        opts+=("-DGT_R7_LIVE_DIR=$fixture")
        export GT_R7_LIVE_DIR="$fixture"
    fi
fi
if [[ -n "${R16_ATLAS:-}" ]]; then
    export GT_R7_FULL_MAP="$R16_ATLAS"
    opts+=("-DGT_R5_FULL_MAP=$R16_ATLAS" "-DGT_R8_FULL_MAP=$R16_ATLAS")
fi
if [[ -n "${R16_V3_DIR:-}" ]]; then opts+=("-DGT_R6_V3_DIR=$R16_V3_DIR"); fi
if [[ -n "${R16_MIXED_DIR:-}" ]]; then opts+=("-DGT_R7_MIXED_DIR=$R16_MIXED_DIR"); fi
if [[ -n "${R16_V4_DIR:-}" ]]; then opts+=("-DGT_R16_V4_EVIDENCE=$R16_V4_DIR"); fi
for mode in avx2 scalar; do
    simd=ON; [[ "$mode" == avx2 ]] || simd=OFF
    "${CMAKE:-cmake}" -S . -B "$work/$mode" -DCMAKE_BUILD_TYPE=Release -DGT_ENABLE_AVX2="$simd" \
        -DBUILD_TESTING=ON "${opts[@]}"
    "${CMAKE:-cmake}" --build "$work/$mode" --parallel "${JOBS:-4}"
    "${CTEST:-ctest}" --test-dir "$work/$mode" --output-on-failure
done
"${PYTHON:-python3}" -m unittest discover -s learner/tests -v
if command -v node >/dev/null; then
    for script in learner/player_ui/*.js; do node --check "$script"; done
    node tests/r11_player_js.cjs
    node tests/r14_player_js.cjs
    node scripts/test_r15_display_js.cjs
fi
if [[ -n "${R16_MIXED_DIR:-}" && -n "${R16_FIXTURES:-}" ]]; then
    "${PYTHON:-python3}" scripts/verify_r11_catalog.py \
        --probe "$work/avx2/bin/tg-r4-probe" \
        --series "$R16_MIXED_DIR/series.json" \
        --pins "$R16_FIXTURES/official_collectibles.json"
    "${PYTHON:-python3}" scripts/verify_r15_launcher.py --probe "$work/avx2/bin/tg-r4-probe" \
        --series "$R16_MIXED_DIR/series.json" --fixtures "$R16_FIXTURES" --report "$work/r16-loopback.json"
fi
if [[ -n "${R16_V4_DIR:-}" && -n "${R16_FIXTURES:-}" ]]; then
    "${PYTHON:-python3}" scripts/verify_r16_launcher.py --probe "$work/avx2/bin/tg-r4-probe" \
        --series "$R16_V4_DIR/series.json" --fixtures "$R16_FIXTURES" --report "$work/r16-scoped-auto.json"
fi
