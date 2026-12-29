#!/usr/bin/env bash
# MUZ 0.9.4 — Linux ARM64 Cross-Build & Optional QEMU User-Mode Test Script
# Usage: ./scripts/build_linux_arm64.sh
# Note: On an x86-64 host, running tests via qemu-aarch64-static is user-mode emulation,
#       NOT native ARM64 hardware verification.
set -euo pipefail

CXX_BIN="${CXX_BIN:-aarch64-linux-gnu-g++}"
CC_BIN="${CC_BIN:-aarch64-linux-gnu-gcc}"
SYSROOT="${SYSROOT:-/usr/aarch64-linux-gnu}"
BUILD_DIR="${BUILD_DIR:-build-linux-arm64}"

if ! command -v "$CXX_BIN" >/dev/null 2>&1; then
  echo "Error: ARM64 cross-compiler '$CXX_BIN' not found in PATH." >&2
  exit 1
fi

cmake -S . -B "$BUILD_DIR" \
  -DCMAKE_SYSTEM_NAME=Linux \
  -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
  -DCMAKE_C_COMPILER="$CC_BIN" \
  -DCMAKE_CXX_COMPILER="$CXX_BIN" \
  -DCMAKE_BUILD_TYPE=Release

cmake --build "$BUILD_DIR" -j"$(nproc 2>/dev/null || echo 2)"

echo "Linux ARM64 cross-build complete in $BUILD_DIR."

if command -v qemu-aarch64-static >/dev/null 2>&1 && [[ -d "$SYSROOT" ]]; then
  echo "Running ARM64 test suite under qemu-aarch64-static (user-mode emulation, NOT native hardware)..."
  MUZ_FFI_PLUGIN_PATH="$(pwd)/$BUILD_DIR/examples/phase9/ffi_plugin.so" \
  MUZ_CLI_RUNNER="qemu-aarch64-static -L $SYSROOT" \
    qemu-aarch64-static -L "$SYSROOT" "./$BUILD_DIR/muz_tests"
else
  echo "qemu-aarch64-static or sysroot '$SYSROOT' not found; skipping test execution."
fi
