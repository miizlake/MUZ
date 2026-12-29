#!/usr/bin/env bash
set -euo pipefail

MUZ_BIN="${1:-./build/muz}"
WORKDIR="$(mktemp -d)"
trap 'rm -rf "$WORKDIR"' EXIT

echo "=== MUZ 0.9.2 Phase 9 Packaging & Distribution Verification Workflow ==="
"$MUZ_BIN" platform
"$MUZ_BIN" package create --dir examples/phase9/portable_package --resource assets/greeting.txt --out "$WORKDIR/portable_demo.muzapp"
"$MUZ_BIN" package inspect "$WORKDIR/portable_demo.muzapp"
"$MUZ_BIN" package verify "$WORKDIR/portable_demo.muzapp"
"$MUZ_BIN" package extract "$WORKDIR/portable_demo.muzapp" --out "$WORKDIR/extracted"
ls -la "$WORKDIR/extracted"
"$MUZ_BIN" publish --dir examples/phase9/portable_package --dry-run
echo "=== Workflow OK ==="
