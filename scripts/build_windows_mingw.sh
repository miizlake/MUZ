#!/usr/bin/env bash
# MUZ 0.9.4
# Windows x86_64 / ARM64 MinGW-w64 Cross-Build & Optional Wine Test
# Usage:
# ARCH=x86_64 ./scripts/build_windows_mingw.sh
# ARCH=arm64 ./scripts/build_windows_mingw.sh

set -euo pipefail

ARCH="${ARCH:-x86_64}"

case "$ARCH" in
  x86_64)
    TRIPLE="x86_64-w64-mingw32"
    ;;
  arm64)
    TRIPLE="aarch64-w64-mingw32"
    ;;
  *)
    echo "Error: Unsupported architecture '$ARCH'. Use x86_64 or arm64." >&2
    exit 1
    ;;
esac

CXX_BIN="${TRIPLE}-g++"
CC_BIN="${TRIPLE}-gcc"
BUILD_DIR="${BUILD_DIR:-build-windows-${ARCH}}"

echo "=========================================="
echo "MUZ Windows MinGW-w64 Cross-Build"
echo "Architecture: $ARCH"
echo "Compiler: $CXX_BIN"
echo "Build directory: $BUILD_DIR"
echo "=========================================="

if ! command -v "$CXX_BIN" >/dev/null 2>&1; then
  echo "Error: MinGW-w64 C++ compiler '$CXX_BIN' not found." >&2
  exit 1
fi

if ! command -v "$CC_BIN" >/dev/null 2>&1; then
  echo "Error: MinGW-w64 C compiler '$CC_BIN' not found." >&2
  exit 1
fi

# Remove stale CMake cache and generated files from previous environments.
if [[ -d "$BUILD_DIR" ]]; then
  echo "Removing existing build directory: $BUILD_DIR"
  rm -rf "$BUILD_DIR"
fi

mkdir -p "$BUILD_DIR"

# Configure a fresh Windows cross-compilation build.
cmake -S . -B "$BUILD_DIR" \
  -DCMAKE_SYSTEM_NAME=Windows \
  -DCMAKE_C_COMPILER="$CC_BIN" \
  -DCMAKE_CXX_COMPILER="$CXX_BIN" \
  -DCMAKE_BUILD_TYPE=Release

# Compile MUZ.
cmake --build "$BUILD_DIR" \
  --parallel "$(nproc 2>/dev/null || echo 4)"

echo "Windows ($ARCH) cross-build complete."

# Optional x86_64 runtime verification using Wine.
if [[ "$ARCH" == "x86_64" && "${RUN_WINE_TESTS:-0}" == "1" ]]; then
  WINE_BIN=""

  if command -v wine64 >/dev/null 2>&1; then
    WINE_BIN="$(command -v wine64)"
  elif command -v wine >/dev/null 2>&1; then
    WINE_BIN="$(command -v wine)"
  elif [[ -x /usr/lib/wine/wine64 ]]; then
    WINE_BIN="/usr/lib/wine/wine64"
  fi

  if [[ -z "$WINE_BIN" ]]; then
    echo "Error: Wine was requested but no Wine executable was found." >&2
    exit 1
  fi

  if [[ ! -f "$BUILD_DIR/muz.exe" ]]; then
    echo "Error: Expected executable not found: $BUILD_DIR/muz.exe" >&2
    exit 1
  fi

  echo "Running MUZ version smoke test under Wine..."
  WINEARCH=win64 WINEDEBUG=-all "$WINE_BIN" \
    "$BUILD_DIR/muz.exe" --version

  if [[ -f "$BUILD_DIR/muz_tests.exe" ]]; then
    echo "Running MUZ test executable under Wine..."
    WINEARCH=win64 WINEDEBUG=-all "$WINE_BIN" \
      "$BUILD_DIR/muz_tests.exe"
  else
    echo "Warning: muz_tests.exe was not generated; skipping runtime tests."
  fi
fi

echo "MUZ Windows MinGW-w64 build script finished."
