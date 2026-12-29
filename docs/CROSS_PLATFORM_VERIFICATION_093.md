# MUZ 0.9.3 — Cross-Platform Build Verification Report

This report records **actual, observed build and test results** for MUZ `0.9.3` on the verification host and honestly distinguishes between:
- **Natively verified** (built and executed on native host hardware)
- **Cross-compiled & emulated** (built with a real cross-compiler, executed under user-mode QEMU emulation — NOT native hardware)
- **Cross-compiled only** (built & linked into real target binaries/DLLs, NOT executed at runtime)
- **CI-configured / unverified** (toolchain or OS unavailable on this host; GitHub Actions configured but not executed here)

No Phase 10 features were started. Existing compatibility versions remain unchanged:
- C API version: `1.0.0`
- FFI ABI version: `1`
- Bytecode format: `MUZBC001 v1`
- Package format: `MUZAPP01 v1`

---

## 1. Host Environment

- OS / Kernel: `Linux localhost 4.19.0-gvisor #1 SMP x86_64 GNU/Linux` (Debian 12)
- Installed toolchains used for verification:
  - `g++ (Debian 12.2.0-14+deb12u1) 12.2.0` / `gcc`
  - `aarch64-linux-gnu-g++` / `aarch64-linux-gnu-gcc` (GCC 12.3.0, sysroot `/usr/aarch64-linux-gnu`)
  - `x86_64-w64-mingw32-g++` / `x86_64-w64-mingw32-gcc` (GCC 12-posix)
  - `qemu-aarch64-static` (`qemu-user-static`)
  - `cmake` 3.25.1 / `ctest` / `make`
  - `node` `v22.24.0` (native `WebAssembly` + `node:wasi`)
- **Unavailable on this host** (cannot be verified here):
  - `aarch64-w64-mingw32-g++`, `i686-w64-mingw32-g++`
  - `wine` / `wine64` (cannot execute Windows PE binaries on this Linux host)
  - macOS / Xcode Command Line Tools (`arm64` and `x86_64`)
  - Android NDK (`aarch64-linux-android-clang++`)
  - Emscripten SDK (`emcc` / `em++` / `emcmake`)
  - WASI SDK (`WASI_SDK_PATH`)
  - `clang` / `clang++`

---

## 2. Actual Build & Test Results

| Target / Suite | Toolchain / Mode | Status | Observed Output |
|---|---|---|---|
| **Linux x86-64 (Make)** | `g++ 12.2.0`, `make -j2 all native native-examples test` | **Verified (native)** | `138 passed, 0 failed (138 total)` |
| **Linux x86-64 (CMake + CTest)** | `cmake 3.25.1`, Release | **Verified (native)** | `100% tests passed, 0 tests failed out of 1` (`3.32 sec`, includes `muz_tests` 138/138 and `ffi_plugin.so`) |
| **Linux x86-64 (ASan + LSan)** | `make -j2 asan` (`ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:print_stacktrace=1`) | **Verified (native)** | `138 passed, 0 failed (138 total)`, 0 leaks/errors |
| **Linux x86-64 (UBSan)** | `-fsanitize=undefined -fno-omit-frame-pointer` (`UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`) | **Verified (native)** | `138 passed, 0 failed (138 total)`, 0 UB findings |
| **Linux x86-64 (Self-Host Fixpoint)** | `./build/muz selfhost independence/bootstrap/test` | **Verified (native)** | Independence: `PASS (8 files scanned, 0 findings)`. Stage 1: `1295835` bytes (`sha256=2f973a874b1d753304bc9651fa19f9477e8c936382cfea2108e2f9375669503b`). Stage 2 & Stage 3: `1224428` bytes (`sha256=3b3d771701ebbc134f0cf924e5027e0066b70fec43078223473b5b4aaf0aa6de`), **Fixpoint REACHED**. Differential tests: `42/42` on Stage 2 and `42/42` on Stage 3. |
| **Linux x86-64 (Hosted Registry HTTP)** | `node --experimental-strip-types scripts/test_hosted_registry.mjs` | **Verified (native)** | `ALL hosted registry integration & security tests PASSED!` (`health.version === "0.9.3"`) |
| **Built-in `.wasm` / WASI Backend (`wasm32` / `wasm32-wasi`)** | `./build/muz wasm compile/validate/run examples/phase9/wasm_demo.muz --wasi` | **Verified (native)** | `1065 bytes`, `sha256=ff646565686b23e1f3e90049b13d7d36bdf5edd885ce0df2402be290bf6bb944`, 7 sections, validated and executed via Node.js `v22.24.0` `node:wasi` |
| **Linux ARM64** | `aarch64-linux-gnu-g++` 12.3.0 + `qemu-aarch64-static -L /usr/aarch64-linux-gnu` (`./scripts/build_linux_arm64.sh`) | **Cross-compiled & emulated (NOT native ARM64 hardware)** | `138 passed, 0 failed (138 total)`, including ARM64 `dlopen()` of ARM64 `ffi_plugin.so` and CLI subprocess tests via `MUZ_CLI_RUNNER` |
| **Windows x86-64 (MinGW-w64)** | `x86_64-w64-mingw32-g++` 12-posix (`ARCH=x86_64 BUILD_DIR=build-windows-x86_64 ./scripts/build_windows_mingw.sh`) | **Cross-compiled only (NOT executed)** | Built & linked `libmuz_core.a` (12M), `libmuz.dll` (4.1M), `ffi_plugin.dll` (211K), `muz.exe` (4.2M), `muz_tests.exe` (5.3M). PE export table verified via `x86_64-w64-mingw32-objdump -p`: `ffi_plugin.dll` exports exactly 1 symbol `[0] muz_ffi_plugin_init`; `libmuz.dll` exports `muz_runtime_create`, `muz_sandbox_run_bytecode`, `muz_version_string`. No Wine/Windows on host. |
| **Windows x86-64 (MSVC)** | `.github/workflows/ci.yml` (`windows-2022`) | **CI-configured / unverified** | No Windows/MSVC host available here. |
| **Windows ARM64 (MSVC / MinGW)** | `.github/workflows/ci.yml` (`-A ARM64`) / `scripts/build_windows_mingw.sh` | **CI-configured / unverified** | No `aarch64-w64-mingw32-g++` or Windows ARM64 host available here. |
| **macOS Intel (`x86_64`) & Apple Silicon (`arm64`)** | `scripts/build_macos.sh`, `.github/workflows/ci.yml` (`macos-13`, `macos-14`) | **CI-configured / unverified** | No macOS/Xcode toolchain available on Linux host. |
| **Android ARM64 (NDK r26d / Termux)** | `scripts/build_android_arm64.sh`, `.github/workflows/ci.yml` | **CI-configured / unverified** | No Android NDK or ARM64 Android device available on host. |
| **Full C++20 Compiler/VM → WebAssembly (Emscripten)** | `scripts/build_wasm_emscripten.sh`, `.github/workflows/ci.yml` (`continue-on-error: true`) | **CI-configured / unverified** | Source/CMake prepared, but Emscripten SDK (`em++`/`emcmake`) is not installed on this host. |
| **Full C++20 Compiler/VM → WebAssembly (WASI SDK)** | `scripts/build_wasm_wasi.sh`, `.github/workflows/ci.yml` (`continue-on-error: true`) | **CI-configured / unverified** | Source/CMake prepared, but WASI SDK is not installed on this host. |

CLI version output: `./build/muz --version` -> `MUZ 0.9.3`.

---

## 3. Platform-Specific Bugs Found & Fixed

1. **FFI Plugin DLL Export Conflict on Windows**: `examples/phase9/ffi_plugin.c` used `MUZ_API` for `muz_ffi_plugin_init`, which conflicted with importing `libmuz.dll` symbols (`MUZ_USE_SHARED` vs `MUZ_BUILDING_SHARED`). Added `MUZ_PLUGIN_EXPORT` in `include/muz/muz_c_api.h`, switched `ffi_plugin.c` to `MUZ_PLUGIN_EXPORT`, and linked `muz_ffi_plugin` against `muz_shared` with `MUZ_USE_SHARED` on Windows. Verified via MinGW `objdump -p` export table.
2. **Windows Test Harness Compile Error**: `tests/test_phase9.cpp` referenced POSIX `WIFEXITED` / `WEXITSTATUS` unconditionally inside `runCommandCapture()`. Added a `_WIN32` `_popen` / `_pclose` implementation.
3. **CMake Missing `muz_ffi_plugin` Target & ARM64 Hardcoded Plugin Path**: `tests/test_phase9.cpp` hardcoded `build/examples/phase9/ffi_plugin.so` (which was x86-64 ELF during ARM64 tests). Added a cross-platform `muz_ffi_plugin` `SHARED` target in `CMakeLists.txt` and `findFfiPluginPath()` checking `MUZ_FFI_PLUGIN_PATH` and the test executable directory.
4. **ARM64 QEMU CLI Subprocess Failure**: `tests/test_diagnostics.cpp` executed the sibling ARM64 `muz` binary directly via `std::system()`, failing under user-mode QEMU without an interpreter prefix. Added optional `MUZ_CLI_RUNNER` prefix and wired it in `scripts/build_linux_arm64.sh`.
5. **Windows Runtime Portability Fixes**:
   - `src/muz/platform.cpp`: `findExecutableInPath()` now probes `.exe`, `.cmd`, `.bat` suffixes on Windows.
   - `src/muz/wasm_backend.cpp`: Implemented a Windows `CreateProcessA` subprocess runner with pipes, `PeekNamedPipe` drain loop, timeout `TerminateProcess`, and exit code handling; checks `exeDir/../../scripts/run_wasm.mjs`.
   - `src/muz/pkg.cpp`: Added `LOCALAPPDATA` / `USERPROFILE` fallbacks in `defaultCacheDir()` on Windows.
   - `src/muz/deploy.cpp`: Checked `muz_core.lib` and multi-config `Release`/`Debug` output directories; guarded POSIX `runCompilerDirect()` and `fs::permissions` for non-POSIX/WASI targets.
   - `tests/test_diagnostics.cpp`: Updated `findCliBinary()` for sibling `.exe` and `shellQuote()` for Windows double-quoting.
6. **Darwin `Makefile` RPATH / Plugin Flags**: Fixed macOS `RPATH_FLAG` (`@loader_path/../..`) and `PLUGIN_LDFLAGS` (`-dynamiclib -L$(BUILD_DIR) -Wl,-rpath,@loader_path/../.. -lmuz`); added `$(SHARED_LIB)` dependency to `$(EX_FFI_PLUGIN)`.
7. **Script Permissions**: Added executable bit (`chmod +x scripts/*.sh`).
8. **Compiler Warning Cleanup**: Removed unused `valTypeName()` and `t0` in `src/muz/wasm_backend.cpp`; handled ignored `::write()` return value in `src/muz/main.cpp`. (Pre-existing GCC 12 `-Wrestrict` false-positive warnings inside `std::string` in `src/muz/compat.cpp` remain harmless.)
9. **CI Workflow Fixes**: Added Linux x86-64/ARM64 CMake+CTest, MinGW-w64 cross-compile, and experimental Emscripten/WASI SDK jobs to `.github/workflows/ci.yml`, and fixed the `Smoke testEmscripten binary` spacing typo.

---

## 4. Full C++20 Compiler/VM → WebAssembly Investigation

- Codebase audit confirmed **zero** uses of `std::thread`, `std::mutex`, `std::condition_variable`, `std::async`, or `std::future` across `src/muz/` and `include/muz/` — the entire C++20 compiler and VM are single-threaded.
- Guarded POSIX headers and host-only features (`<fcntl.h>`, `<poll.h>`, `<sys/wait.h>`, `<unistd.h>`, `<csignal>`, `DynamicLibrary`, `runCompilerDirect()`, registry `serve`/curl client) for `__wasi__` and `__EMSCRIPTEN__`.
- Added WASI/Emscripten platform detection in `platform.cpp`, `env_manager.cpp`, and `stdlib_ext.cpp`.
- Updated `CMakeLists.txt` with `MUZ_STATIC_ONLY`, guarded `Threads`/`CMAKE_DL_LIBS`/`-rdynamic`/shared targets, and configured Emscripten link flags (`-fexceptions`, `ALLOW_MEMORY_GROWTH=1`, `FORCE_FILESYSTEM=1`, `STACK_SIZE=4194304`, `EXPORTED_RUNTIME_METHODS=FS,callMain`).
- Added wrapper scripts `scripts/build_wasm_emscripten.sh` and `scripts/build_wasm_wasi.sh`.
- **Status**: **Unverified** — neither Emscripten nor WASI SDK is installed on this host, so actual `.wasm` compilation/linking of the full C++20 VM has not been executed yet. C++ exceptions are used throughout the compiler/VM, so WASI SDK builds will need verification against the chosen SDK version's exception handling support.

---

## 5. Remaining Limitations

- No native ARM64 Linux hardware verification was possible (QEMU user-mode emulation only).
- Windows x86-64 MinGW binaries were cross-compiled and export-inspected, **not executed** (no Windows or Wine).
- macOS (`arm64` / `x86_64`), Windows MSVC (`x86_64` / `ARM64`), Android ARM64 NDK, Emscripten, and WASI SDK remain **unverified** on this host and require running `.github/workflows/ci.yml` on GitHub Actions or native toolchains.
- Pre-existing GCC 12 `-Wrestrict` false-positive warnings in `src/muz/compat.cpp` (`std::string` `operator+` inlining) remain.
- `examples/phase9/wasm_demo.muz` still prints `"MUZ 0.9.2 genuine WebAssembly (.wasm) WASI demo"` (historical example text left intact).
