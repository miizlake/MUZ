# MUZ 0.9.1 Phase 9 Completion Summary

**Status**: Complete (Phase 9 Final Gap Closure on `linux-x86_64` host; cross-compilation toolchains honestly flagged unavailable/untested).

## Delivered Phase 9 Components
1. **Platform & Compatibility Layer** (`platform.hpp/cpp`, `compat.hpp/cpp`): Host OS/arch detection, POSIX `fork()`/`execv()` toolchain probing (no shell invocation), `x86_64-linux-gnu-g++` detection, cross-platform paths, `DynamicLibrary` (`dlopen` / `LoadLibraryA`), SemVer & ABI compatibility checks (`0.9.1` synced across build, CLI, Workbench, docs, and tests).
2. **Application Build & Standalone Launchers** (`deploy.hpp/cpp`): `muz build --bytecode` and `muz build --launcher` / `--executable` using direct POSIX `fork()`/`execv()` invocation of `g++` (zero shell parsing), safe relative entry validation, honest cross-target bytecode warnings, and `runtimeRequirement` in `build-manifest.json`.
3. **Deterministic Application Packaging** (`deploy.hpp/cpp`): Pure C++20 `MUZAPP01` `.muzapp` archives with automatic `[package].resources` bundling (deduplicated from `muz.toml`), symlink-safe resource collection and extraction, full `fileHashes` coverage (rejecting unhashed injected files and self-referential manifest entries), `bytecodeSha256` & `launcherSha256` verification, full `deserializeBytecode()` payload validation, `checkRuntimeRequirement()` enforcement, and fixed `muzpkg-v1` JSON archive inspection/extraction.
4. **C ABI & Controlled FFI** (`muz_c_api.h/cpp`, `ffi.hpp/cpp`): Stable C API `v1.0.0`, FFI ABI `v1`, `libmuz.so` & `libmuz_core.a`, `sandboxStrict` rejection (`MUZ_ERR_POLICY`) on fs/env/ffi grants in the C API and `fsRoots` clearing in `toRuntimePolicy()`, 64 MiB bytecode file cap, binary magic validation (ELF/PE/Mach-O) before `dlopen`, canonical path allowlisting with duplicate-load idempotency, and per-invoke policy re-checking.
5. **Local Distribution Registry** (`pkg.hpp/cpp`): Protocol `muz-registry-v1` local directory registry with path-traversal rejection on version metadata, `protocol` validation in search/publish, pre-write validation preventing orphan files on failed publishes, and `muz publish --dry-run`.
6. **CLI & Workbench Integration** (`main.cpp`, `server.ts`, `src/DeployPanel.tsx`): Strict unknown-flag rejection across Phase 9 CLI subcommands, JSON-escaped CLI outputs, `--with-pkg` forwarding fix in `POST /api/deploy/build`, rendered host toolchains in `DeployPanel`, **Inspect** button wired to `POST /api/package/inspect` displaying `runtimeRequirement`/environment/permissions, and proper `<code>` formatting.

## Verification Results (`MUZ 0.9.1`)
- **C++20 Unit & Integration Tests (`make test`)**: **134 / 134 passed** (includes `phase91_muzapp_security_and_muzpkg_extraction` and `phase91_ffi_sandbox_and_registry_hardening`).
- **Sanitizers**:
  - ASan + LSan (`make -j4 asan`, `detect_leaks=1:abort_on_error=1`): **134 / 134 passed**.
  - UBSan (`make -j1 ubsan`, `halt_on_error=1`): **134 / 134 passed**.
- **Self-Hosting Bootstrap (`v0.9.1`)**:
  - Stage 1: `1,295,835` bytes (`sha256=c19c8b0b0d22c2fbb8964e68d592aba258e826ca487f80f30923752c6f06bc32`, `68.86 ms`).
  - Stage 2: `1,224,428` bytes (`sha256=c8647a73765e1410f7175df2a79ec9c923b29d3861351e1dd2eba47a606754b4`, `57,127 ms`).
  - Stage 3: `1,224,428` bytes (`sha256=c8647a73765e1410f7175df2a79ec9c923b29d3861351e1dd2eba47a606754b4`, `190,327 ms`).
  - Fixpoint `Stage 2 == Stage 3`: **REACHED**.
  - Independence Check: **PASS** (8 files scanned, 0 findings; bytecode audited: 107 functions, 41 unique builtins).
  - Differential Test Suite: **42 / 42 passed** on both Stage 2 and Stage 3.
- **Examples & Embedding**:
  - `build/examples/phase9/embed_c` & `embed_cpp`: PASS.
  - Standalone native launcher built via POSIX `fork()`/`execv()` and executed from `/tmp`: PASS.
  - `examples/*.muz`, `examples/modules_demo/main.muz`, `examples/phase9/policy_app`, `examples/phase9/portable_package`, and `examples/phase9/verify_workflow.sh`: PASS.
- **Negative CLI & Live HTTP Checks**: All unknown flag rejections, non-ELF `native inspect` rejection, bad target rejection, cross-target `wasm32` bytecode warning, and live `/api/*` checks (including `/api/deploy/build` with `includePackage: true` and `/api/package/inspect`) passed.

## Honest Host Limitations
- **Tested on host**: `linux-x86_64` (`g++ 12.2.0`, `gcc 12.2.0`, `ar`, `node v22.24.0`, `python3 3.11.2`).
- **Unavailable / NOT TESTED on host**: `cmake`, `clang++`, `aarch64-linux-gnu-g++`, `x86_64-w64-mingw32-g++`, `aarch64-w64-mingw32-g++`, `aarch64-linux-android-clang++`, `em++`, `emcc`, `wasi-clang`, `rustc`.
- **WebAssembly**: Genuine `.wasm` compilation is **not implemented** because no Emscripten/WASI toolchain is installed in this environment; `muz_wasm_run_bytecode()` remains a host-side sandboxed execution shim only.
- **Package Registry**: Local directory registry (`muz-registry-v1`) only; no hosted public registry exists.
