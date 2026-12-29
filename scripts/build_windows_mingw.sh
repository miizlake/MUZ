#!/usr/bin/env bash
# MUZ 0.9.4 — Windows x86_64 / ARM64 MinGW-w64 Cross-Build & Optional Wine Test Script
# Usage: ARCH=x86_64 ./scripts/build_windows_mingw.sh   (or ARCH=arm64)
set -euo pipefail

ARCH="${ARCH:-x86_64}"
if [[ "$ARCH" == "arm64" ]]; then
  TRIPLE="aarch64-w64-mingw32"
else
  TRIPLE="x86_64-w64-mingw32"
fi

CXX_BIN="${TRIPLE}-g++"
CC_BIN="${TRIPLE}-gcc"
BUILD_DIR="${BUILD_DIR:-build-windows-${ARCH}}"

if ! command -v "$CXX_BIN" >/dev/null 2>&1; then
  echo "Error: MinGW-w64 cross-compiler '$CXX_BIN' not found in PATH." >&2
  exit 1
fi

cmake -S . -B "$BUILD_DIR" \
  -DCMAKE_SYSTEM_NAME=Windows \
  -DCMAKE_C_COMPILER="$CC_BIN" \
  -DCMAKE_CXX_COMPILER="$CXX_BIN" \
  -DCMAKE_BUILD_TYPE=Release

cmake --build "$BUILD_DIR" -j"$(nproc 2>/dev/null || echo 4)"
echo "Windows ($ARCH) cross-build complete in $BUILD_DIR (runtime execution requires Windows or Wine)."

if [[ "$ARCH" == "x86_64" ]]; then
  WINE_BIN=""
  if command -v wine64 >/dev/null 2>&1; then
    WINE_BIN="wine64"
  elif [[ -x /usr/lib/wine/wine64 ]]; then
    WINE_BIN="/usr/lib/wine/wine64"
  fi
  if [[ -n "$WINE_BIN" && "${RUN_WINE_TESTS:-0}" == "1" ]]; then
    echo "Running Windows x86-64 smoke tests under $WINE_BIN..."
    WINEARCH=win64 WINEDEBUG=-all "$WINE_BIN" "$BUILD_DIR/muz.exe" --version
    WINEARCH=win64 WINEDEBUG=-all "$WINE_BIN" "$BUILD_DIR/muz_tests.exe"
  fi
fi
