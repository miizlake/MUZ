#!/usr/bin/env bash
# MUZ 0.9.4 — Full C++20 Compiler & VM WebAssembly Build (Emscripten)
# Usage: ./scripts/build_wasm_emscripten.sh
# Requires Emscripten SDK (emcmake / em++) activated in PATH.
set -euo pipefail

BUILD_DIR="${BUILD_DIR:-build-wasm-emscripten}"

if ! command -v emcmake >/dev/null 2>&1 || ! command -v em++ >/dev/null 2>&1; then
  echo "Error: Emscripten SDK (emcmake / em++) not found in PATH." >&2
  echo "Install emsdk and source emsdk_env.sh before running this script." >&2
  exit 1
fi

emcmake cmake -S . -B "$BUILD_DIR" \
  -DCMAKE_BUILD_TYPE=Release \
  -DMUZ_BUILD_SHARED=OFF \
  -DMUZ_BUILD_TESTS=OFF

cmake --build "$BUILD_DIR" -j"$(nproc 2>/dev/null || echo 2)"
echo "Emscripten WebAssembly build complete in $BUILD_DIR."
