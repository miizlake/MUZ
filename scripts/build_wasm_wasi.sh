#!/usr/bin/env bash
# MUZ 0.9.4 — Full C++20 Compiler & VM WebAssembly Build (WASI SDK)
# Usage: WASI_SDK_PATH=/opt/wasi-sdk ./scripts/build_wasm_wasi.sh
# Note: Full C++20 compiler/VM uses exceptions; check your WASI SDK version for
#       C++ exception / wasi-libc++ compatibility flags if linking fails.
set -euo pipefail

BUILD_DIR="${BUILD_DIR:-build-wasm-wasi}"

if [[ -z "${WASI_SDK_PATH:-}" ]]; then
  echo "Error: WASI_SDK_PATH is not set." >&2
  echo "Set WASI_SDK_PATH to your WASI SDK installation directory before running this script." >&2
  exit 1
fi

TOOLCHAIN="$WASI_SDK_PATH/share/cmake/wasi-sdk.cmake"
if [[ ! -f "$TOOLCHAIN" ]]; then
  echo "Error: WASI SDK CMake toolchain not found at '$TOOLCHAIN'." >&2
  exit 1
fi

cmake -S . -B "$BUILD_DIR" \
  -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
  -DCMAKE_BUILD_TYPE=Release \
  -DMUZ_BUILD_SHARED=OFF \
  -DMUZ_BUILD_TESTS=OFF

cmake --build "$BUILD_DIR" -j"$(nproc 2>/dev/null || echo 2)"
echo "WASI SDK WebAssembly build complete in $BUILD_DIR."
