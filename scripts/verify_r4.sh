#!/usr/bin/env bash
set -euo pipefail
current="$(cd "$(dirname "$0")/.." && pwd)"
cd "$current"
out="${1:-$current/build-r4}"
[[ "$out" = /* ]] || out="$PWD/$out"
${CMAKE:-cmake} --version
PY=${PYTHON:-python3}
export PYTHONDONTWRITEBYTECODE=1
for flavor in avx2 scalar; do
    opt=ON; [[ "$flavor" = avx2 ]] || opt=OFF
    "${CMAKE:-cmake}" -S . -B "$out/$flavor" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DGT_ENABLE_AVX2="$opt"
    "${CMAKE:-cmake}" --build "$out/$flavor" --parallel "${JOBS:-4}"
    "${CTEST:-ctest}" --test-dir "$out/$flavor" --output-on-failure
done
bin="$out/avx2/bin"
"$PY" -m unittest discover -s learner/tests -v
"$PY" tests/r4_data_pack_test.py --gmap-build "$bin/gmap-build" --series-check "$bin/tg-series-check"
"$PY" tests/r2_series_e2e.py --bin "$bin" --output "$out/learn-three"
"$PY" scripts/make_demo_assets.py --gmap-build "$bin/gmap-build" --output "$out/demo"
"$bin/tg-demo-probe" "$out/demo"
if [[ -n "${R3_BIN:-}" && -n "${R2_FIXTURES:-}" ]]; then
    "$PY" scripts/verify_r4_regression.py --r3 "$R3_BIN" --r4 "$bin" --r2-fixture-tree "$R2_FIXTURES" --output "$out/r4-regression.json"
fi
"$PY" tests/r4_player_native_roundtrip.py --probe "$bin/tg-r4-probe" --builder "$bin/gmap-build" --demo "$out/demo"
"$PY" tests/r4_pins_e2e.py --fixture "$out/learn-three" --bin "$bin"
"$PY" tests/r4_pin_scale.py
if [[ -n "${CHROMIUM:-}" ]]; then
    mkdir -p "$bin/demo"
    cp -a "$out/demo/." "$bin/demo/"
    "${BROWSER_PYTHON:-$PY}" tests/r4_player_browser.py --bin "$bin" --chromium "$CHROMIUM"
fi
