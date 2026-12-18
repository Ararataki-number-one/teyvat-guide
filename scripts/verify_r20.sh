#!/usr/bin/env bash
# Offline Linux regression. Optional fixtures are externally supplied; no downloads.
set -euo pipefail
cd "$(dirname "$0")/.."
export PYTHONDONTWRITEBYTECODE=1
work="${1:-$PWD/build-r20}"
opts=()
if [[ -n "${R20_FIXTURES:-}" ]]; then
  opts+=("-DGT_R7_LIVE_DIR=$R20_FIXTURES" "-DGT_R8_FIXTURES=$R20_FIXTURES")
fi
if [[ -n "${R20_ATLAS:-}" ]]; then
  for rel in R5 R7 R8; do opts+=("-DGT_${rel}_FULL_MAP=$R20_ATLAS"); done
fi
if [[ -n "${R20_V3_DIR:-}" ]]; then opts+=("-DGT_R6_V3_DIR=$R20_V3_DIR"); fi
if [[ -n "${R20_MIXED_DIR:-}" ]]; then opts+=("-DGT_R7_MIXED_DIR=$R20_MIXED_DIR"); fi
if [[ -n "${R20_V4_EVIDENCE:-}" ]]; then opts+=("-DGT_R16_V4_EVIDENCE=$R20_V4_EVIDENCE"); fi
for mode in avx2 scalar; do
  simd=ON; [[ "$mode" == avx2 ]] || simd=OFF
  cmake -S . -B "$work/$mode" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON "-DGT_ENABLE_AVX2=$simd" "${opts[@]}"
  cmake --build "$work/$mode" --parallel "${JOBS:-3}"
  ctest --test-dir "$work/$mode" --output-on-failure
done
python3 -m unittest discover -s learner/tests -v
node --check learner/player_ui/player.js
node tests/r11_player_js.cjs
node tests/r14_player_js.cjs
node scripts/test_r15_display_js.cjs
node learner/tests/r19_ui.cjs
if [[ -n "${R20_FIXTURES:-}" && -n "${R20_V3_DIR:-}" ]]; then
  python3 scripts/verify_r19_launcher.py --probe "$work/avx2/bin/tg-r4-probe" \
    --fixtures "$R20_FIXTURES" --series "$R20_V3_DIR/series.json" --report "$work/r20-loopback.json"
fi
