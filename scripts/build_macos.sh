#!/usr/bin/env bash
# MUZ 0.9.4 — macOS (arm64 / x86_64) Build Script
# Usage: ARCH=arm64 ./scripts/build_macos.sh   (or ARCH=x86_64)
set -euo pipefail

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "Error: This script must run on a macOS host with Xcode Command Line Tools." >&2
  exit 1
fi

ARCH="${ARCH:-$(uname -m)}"
BUILD_DIR="${BUILD_DIR:-build-macos-${ARCH}}"

cmake -S . -B "$BUILD_DIR" \
  -DCMAKE_OSX_ARCHITECTURES="$ARCH" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-12.0}" \
  -DCMAKE_BUILD_TYPE=Release

cmake --build "$BUILD_DIR" -j"$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
ctest --test-dir "$BUILD_DIR" --output-on-failure
echo "macOS ($ARCH) build & tests complete in $BUILD_DIR."
