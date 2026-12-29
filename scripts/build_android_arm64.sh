#!/usr/bin/env bash
# MUZ 0.9.4 — Android ARM64 (NDK) Cross-Build Script
# Usage: ANDROID_NDK_HOME=/path/to/ndk ./scripts/build_android_arm64.sh
# Also supports native Termux ARM64 builds (run `make -j4 all test` directly in Termux).
set -euo pipefail

ANDROID_ABI="${ANDROID_ABI:-arm64-v8a}"
ANDROID_PLATFORM="${ANDROID_PLATFORM:-26}"
BUILD_DIR="${BUILD_DIR:-build-android-arm64}"

if [[ -z "${ANDROID_NDK_HOME:-}" ]]; then
  echo "Error: ANDROID_NDK_HOME is not set." >&2
  echo "Set ANDROID_NDK_HOME to your Android NDK installation directory, or on Termux ARM64 run: make -j4 all native test" >&2
  exit 1
fi

TOOLCHAIN="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake"
if [[ ! -f "$TOOLCHAIN" ]]; then
  echo "Error: Android CMake toolchain not found at '$TOOLCHAIN'." >&2
  exit 1
fi

cmake -S . -B "$BUILD_DIR" \
  -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
  -DANDROID_ABI="$ANDROID_ABI" \
  -DANDROID_PLATFORM="android-$ANDROID_PLATFORM" \
  -DCMAKE_BUILD_TYPE=Release

cmake --build "$BUILD_DIR" -j"$(nproc 2>/dev/null || echo 4)"
echo "Android ARM64 build complete in $BUILD_DIR (on-device execution must be tested on ARM64 hardware/emulator)."
