#!/usr/bin/env bash
# Rebuild, not just launch existing binaries. Nothing contacts Bilibili.
set -euo pipefail
repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"
root="${1:-$repo/build-r2}"
[[ "$root" = /* ]] || root="$PWD/$root"
cmake_bin="${CMAKE:-cmake}"; ctest_bin="${CTEST:-ctest}"; py="${PYTHON:-python3}"
export PYTHONDONTWRITEBYTECODE=1
mkdir -p "$root"
for variant in scalar avx2; do
    simd=OFF; [[ "$variant" != avx2 ]] || simd=ON
    "$cmake_bin" -S "$repo" -B "$root/$variant" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DGT_ENABLE_AVX2="$simd"
    "$cmake_bin" --build "$root/$variant" --parallel "${JOBS:-2}"
    "$ctest_bin" --test-dir "$root/$variant" --output-on-failure
done
a="$root/avx2/bin"
"$py" -m unittest discover -s learner/tests -v
"$py" tests/e2e/run.py --bin "$a" --output "$root/e2e-r1-compatible"
"$py" tests/r1_no_fov_replay.py "$root/e2e-r1-compatible/telemetry.ndjson"
"$py" tests/r2_series_e2e.py --bin "$a" --output "$root/e2e-r2-series"
"$py" -m learner series-catalog BV1BMgj6MEz4 -o "$root/real-title-only.json"
"$py" tests/r2_catalog_probe.py learner/groute_learner/catalog/BV1BMgj6MEz4.json "$root/real-title-only.json"
"$py" tests/r2_series_contract.py "$a/tg-series-check" "$root/e2e-r2-series/output/series.json" \
    "$root/e2e-r2-series/series-demo.gmap" --metadata-only "$root/real-title-only.json"
"$py" tests/r1_model_parity.py --probe "$a/tg-detector-probe" --model learner/models/r2/detector.tgint8 \
    --golden learner/models/r2/golden.json
