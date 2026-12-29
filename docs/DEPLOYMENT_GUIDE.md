# MUZ 0.9.1 Deployment Guide

This guide covers building, packaging, configuring runtime environments for, and deploying MUZ `0.9.1` applications using the C++20 compiler/runtime, CLI, and Workbench.

## Build Outputs

MUZ preserves its bytecode VM architecture across all deployment modes (`build/muz` and generated launchers always validate `MUZBC001` bytecode before execution):

| Mode | CLI Flag | Artifact | Notes |
| --- | --- | --- | --- |
| Bytecode bundle | `--bytecode` (default) | `<name>.mbc`, `build-manifest.json` | Requires `muz run-bc` or an embedded runtime host |
| Standalone launcher | `--launcher` / `--executable` | `<name>` (`<name>.exe` on Windows), `<name>.mbc`, `build-manifest.json` | Compiles a C++20 launcher embedding the validated `MUZBC001` bytes + configured `RuntimePolicy` and links `libmuz_core.a` |
| Distributable archive | `--with-pkg` or `muz package` | `<name>-<ver>.muzapp` | Deterministic `MUZAPP01` archive with `app-manifest.json`, `app.mbc`, optional launcher, and resources |

## Build Profiles & Environments

- `--release` (default): builds native launcher with `-O2` optimization.
- `--debug`: builds native launcher with `-O0 -g` debug symbols.
- `--env <name>`: embeds the selected execution environment preset or custom `.muz.envs.json` configuration (`development`, `testing`, `debugging`, `production`, `sandboxed`, `selfhost-dev`). Default is `production` (`maxMemoryBytes=33554432`, `maxSteps=10000000`, `maxCallDepth=256`, `allowFfi=false`).

## Quick Workflow (Verified on `linux-x86_64`)

1. Inspect host capabilities and available targets:
   ```bash
   ./build/muz platform
   ./build/muz targets
   ```
2. Build validated bytecode or a standalone native launcher:
   ```bash
   ./build/muz build --dir examples/phase9/standalone_app --launcher --release --out /tmp/dist
   /tmp/dist/standalone_demo
   ```
   A generated standalone launcher embeds the bytecode buffer and policy at link time, so it runs directly from any working directory without needing external `.mbc` files or `muz` in `PATH` (`1,584,456` bytes in release mode for `standalone_demo`).
3. Create and verify a distributable `.muzapp` archive:
   ```bash
   ./build/muz package --dir examples/phase9/portable_package --out /tmp/portable_demo.muzapp
   ./build/muz package inspect /tmp/portable_demo.muzapp
   ./build/muz package verify /tmp/portable_demo.muzapp
   ./build/muz package extract /tmp/portable_demo.muzapp --out /tmp/extracted
   ```

## Error Handling & Cross-Target Guardrails

- Requesting an unknown `--target` exits non-zero (`Error: Unknown build target '...'`).
- Requesting `--launcher` or `--executable` for a target whose compiler toolchain is unavailable on the host exits non-zero without silently creating a broken binary (for example, `--target windows-x86_64 --launcher` fails because `x86_64-w64-mingw32-g++` is not installed).
- Use the **Deploy & Native** tab in the MUZ Workbench (`src/DeployPanel.tsx`) to run `build`, `.muzapp` packaging/verification, native library builds, and local registry publishing interactively.
