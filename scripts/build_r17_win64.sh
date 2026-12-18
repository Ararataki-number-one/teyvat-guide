#!/usr/bin/env bash
# Offline MinGW-w64 cross-build. Set MINGW_PREFIX or put posix tools on PATH.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${1:-$ROOT/build-r17-win64}"
[[ "$BUILD" == /* ]] || BUILD="$PWD/$BUILD"
P="${MINGW_PREFIX:-x86_64-w64-mingw32}"
CC_BIN="${MINGW_CC:-$P-gcc-posix}"
CXX_BIN="${MINGW_CXX:-$P-g++-posix}"
for bin in "$CC_BIN" "$CXX_BIN" "$P-windres" "$P-strip" "$P-objdump"; do command -v "$bin" >/dev/null; done
cmake -S "$ROOT" -B "$BUILD" -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="$(command -v "$CC_BIN")" \
  -DCMAKE_CXX_COMPILER="$(command -v "$CXX_BIN")" -DCMAKE_RC_COMPILER="$(command -v "$P-windres")" \
  -DBUILD_TESTING=OFF
cmake --build "$BUILD" --parallel "${JOBS:-3}"
mkdir -p "$BUILD/release"
for p in TeyvatGuide.exe gtrack_core.dll gmap-build.exe groute-check.exe tg-series-check.exe; do
  cp "$BUILD/bin/$p" "$BUILD/release/$p"
  "$P-strip" --strip-unneeded "$BUILD/release/$p"
done
(
  cd "$ROOT/scripts/windows"
  "$P-windres" --preprocessor "$CC_BIN" --preprocessor-arg=-E --preprocessor-arg=-xc-header \
    --preprocessor-arg=-DRC_INVOKED -i player_start.rc -o "$BUILD/player_start.o" -O coff
  "$CXX_BIN" -std=c++20 -O2 -municode -mwindows -static -s -Wall -Wextra player_start.cpp \
    "$BUILD/player_start.o" -o "$BUILD/release/打开荒泷派宝箱助手.exe"
)
python3 "$ROOT/scripts/verify_r16_pe.py" --bin "$BUILD/release" --objdump "$P-objdump" --out "$BUILD/import-audit.json"
