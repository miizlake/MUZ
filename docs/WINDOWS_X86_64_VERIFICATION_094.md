# MUZ 0.9.4 — Windows x86-64 Runtime Verification Report

This report records **actual, observed Windows x86-64 build and execution results** for MUZ `0.9.4`.
All Windows execution results below were genuinely executed via **Wine 8.0 (`wine64`, Debian `8.0~repack-4`)** on an x86-64 Linux host — **NOT** on native Windows 10/11 / Windows Server hardware. Native MSVC (`windows-2022`) verification is configured in GitHub Actions (`.github/workflows/ci.yml`) and has NOT yet been executed on a GitHub runner.

No Phase 10 features were started. Existing compatibility versions remain unchanged:
- C API version: `1.0.0`
- FFI ABI version: `1`
- Bytecode format: `MUZBC001 v1`
- Package format: `MUZAPP01 v1`

---

## 1. Execution Environment & Toolchains

- Host: `Linux localhost 4.19.0-gvisor #1 SMP x86_64 GNU/Linux` (Debian 12)
- Windows execution layer: **`wine-8.0 (Debian 8.0~repack-4)`** (`/usr/lib/wine/wine64`, `WINEARCH=win64`)
- Cross-compiler: `x86_64-w64-mingw32-g++` / `x86_64-w64-mingw32-gcc` (GCC `12-posix`), `cmake` `3.25.1`
- Linux regression compiler: `g++ (Debian 12.2.0-14+deb12u1) 12.2.0`
- **Not available in this environment**:
  - Native Windows 10/11 / Windows Server hardware & MSVC (`cl.exe`)
  - Windows `node.exe` inside Wine (Linux `/usr/local/bin/node` is an ELF binary, not callable by Windows `CreateProcessA`)
  - A Windows-native C++ compiler (`g++.exe` / `cl.exe`) inside Wine's `PATH`
  - GitHub CLI (`gh`) / git remote (cannot trigger GitHub Actions from this workspace)

---

## 2. Baseline MUZ 0.9.3 Execution Under Wine 8.0 (Before Fixes)

Running the pre-existing `build-windows-x86_64/` MUZ `0.9.3` binaries under Wine 8.0 immediately exposed real Windows defects that cross-compilation alone could not catch:

1. **Missing MinGW Runtime DLLs (`EXIT=53` / `ERROR_MOD_NOT_FOUND`)**: `muz.exe`, `libmuz.dll`, and `muz_tests.exe` dynamically imported `libgcc_s_seh-1.dll`, `libstdc++-6.dll`, and `libwinpthread-1.dll`, causing failure to launch on any Windows environment without MinGW in `PATH`.
2. **With `WINEPATH` pointing at MinGW runtime DLLs**: `muz_tests.exe` reported **`130 passed, 8 failed (138 total)`**:
   - `phase92_version_and_cross_platform_targets` — **`Sharing violation`** in `fs::remove_all()` because `std::ifstream` on `sb.mbc` was still open.
   - `modules_missing_and_traversal_rejected` — `import "/etc/passwd"` reported `"Module not found"` instead of `"Absolute module import paths are not allowed"` because `std::filesystem::path("/etc/passwd").is_absolute()` is `false` on Windows (no drive letter).
   - `cli_numeric_validation_and_directory_rejection` — **`EXIT=9009`** (`Can't recognize 'Z:/app/applet/build-windows-x86_64\muz.exe" run ...'`) because Windows `cmd.exe /c` strips the first and last quote when a command begins with `"`.
   - `phase9_platform_detection_and_targets` — asserted `hostSpec.available` unconditionally even though no Windows C++ compiler existed in `PATH`.
   - `phase9_app_build_bytecode_and_launcher_from_clean_dir` — asserted `lnRes.ok` unconditionally (no Windows compiler in `PATH`), and hardcoded `sh -c 'cd "..." && "..."'`.
   - `phase92_wasm_compile_validate_and_wasi_execute`, `phase92_wasm_standalone_export_and_security_limits`, `phase92_wasm_wasi_exit_code_and_build_target` — no Windows `node.exe` in Wine `PATH`.

---

## 3. Windows-Specific Fixes Applied in MUZ 0.9.4

1. **Standalone MinGW-w64 Runtime Linking (`CMakeLists.txt`)**: Added `MUZ_MINGW_STATIC_RUNTIME` (default `ON` for `MINGW`), passing `-static` to `muz_shared` (`libmuz.dll`), `muz` (`muz.exe`), and `muz_tests` (`muz_tests.exe`) without affecting `ffi_plugin.dll`'s dynamic import of `libmuz.dll`. Result:
   - `muz.exe`: imports **only** `KERNEL32.dll`, `msvcrt.dll`
   - `libmuz.dll`: imports **only** `KERNEL32.dll`, `msvcrt.dll`
   - `muz_tests.exe`: imports **only** `KERNEL32.dll`, `msvcrt.dll`
   - `ffi_plugin.dll`: imports **only** `KERNEL32.dll`, `msvcrt.dll`, `libmuz.dll`
2. **Windows File Handle Sharing Violation (`tests/test_phase92.cpp`)**: Scoped `std::ifstream` so `sb.mbc` is closed before `fs::remove_all(tmpDir)`.
3. **Cross-Platform Absolute/Rooted Module Import Blocking (`src/muz/module.cpp`)**: Explicitly rejects `req.is_absolute()`, `req.has_root_directory()`, leading `/` or `\`, and Windows drive prefixes (`C:...`) on all platforms.
4. **Windows `cmd.exe` Quoting & CRLF Handling (`tests/test_diagnostics.cpp`)**: Uses `make_preferred()` separators, wraps the full `cmd.exe` command string in outer quotes (`"..."`), and strips `\r` in `readTextFile()` on `_WIN32`.
5. **Windows Direct Compiler Invocation & MSVC Support (`src/muz/deploy.cpp`, `src/muz/platform.cpp`)**:
   - Replaced `_popen` shell invocation on Windows with direct `CreateProcessA` (`runCompilerDirect()`), eliminating `cmd.exe` quote-stripping bugs and capturing combined stdout/stderr cleanly.
   - Added MSVC `cl.exe` detection in `platform.cpp` (`detectAvailableToolchains()` and `listSupportedTargets()`) and MSVC flag generation (`/nologo /std:c++20 /EHsc /utf-8 /O2 /I... /Fe:...`) in `deploy.cpp`.
   - Passed `-static` for non-MSVC MinGW launcher builds so generated `.exe` launchers also have zero MinGW DLL dependencies.
   - Stripped surrounding quotes from Windows `PATH` segments in `findExecutableInPath()`.
6. **Host-Compiler-Aware Launcher & Target Assertions (`tests/test_phase9.cpp`)**:
   - Checks whether a host C++ compiler (`g++`, `clang++`, or `cl`) is in `PATH` before asserting `hostSpec.available` or `lnRes.ok`; on compiler-less machines, verifies honest rejection.
   - Replaced hardcoded `sh -c` with native Windows `cmd.exe` `cd /d` invocation when executing built launchers on `_WIN32`.
7. **Version Bump to `0.9.4`**: Updated headers, CMake, tests, self-host compiler, scripts, registry server, and workbench defaults (keeping C API `1.0.0`, FFI ABI `1`, `MUZBC001 v1`, and `MUZAPP01 v1`).
8. **CI Workflow Expansion (`.github/workflows/ci.yml`)**: Expanded both `windows-x86_64` (native `windows-2022` MSVC) and `windows-x86_64-mingw` (`ubuntu-24.04` MinGW-w64 + Wine64) jobs to run `muz_tests.exe`, CLI checks, bytecode execution, packaging, verification, WASM tests, and C embedding against `libmuz.dll`.

---

## 4. Actual MUZ 0.9.4 Execution Evidence

### A. Windows x86-64 Test Suite (`muz_tests.exe` under Wine 8.0, ZERO `WINEPATH`)
- Command:
  ```bash
  WINEARCH=win64 WINEPREFIX=/tmp/muz-wine64 WINEDEBUG=-all \
    MUZ_FFI_PLUGIN_PATH='Z:\app\applet\build-windows-x86_64\examples\phase9\ffi_plugin.dll' \
    /usr/lib/wine/wine64 build-windows-x86_64/muz_tests.exe
  ```
- Result: **`MUZ Test Summary: 135 passed, 3 failed (138 total)`**
- Passing Windows-critical suites include:
  - `phase92_version_and_cross_platform_targets` (PASS — previously Sharing Violation)
  - `modules_missing_and_traversal_rejected` (PASS — previously bypassed `/etc/passwd`)
  - `cli_numeric_validation_and_directory_rejection` (PASS — previously exit 9009)
  - `phase9_platform_detection_and_targets` (PASS)
  - `phase9_app_build_bytecode_and_launcher_from_clean_dir` (PASS — bytecode build OK, honest rejection without host compiler)
  - `phase9_c_api_lifecycle_values_functions_and_isolation` (PASS)
  - `phase9_ffi_policy_validation_errors_and_plugin` (PASS — real Windows `LoadLibraryA` of `ffi_plugin.dll`!)
  - `phase91_ffi_sandbox_and_registry_hardening` (PASS)
  - `phase9_package_deterministic_verify_extract_and_security` (PASS)
  - `phase91_muzapp_security_and_muzpkg_extraction` (PASS)
- Remaining 3 failures (all solely due to missing Windows `node.exe` in Wine `PATH`):
  - `phase92_wasm_compile_validate_and_wasi_execute` (`tests/test_phase92.cpp:129: muz::isWasmRuntimeAvailable(rtName)`)
  - `phase92_wasm_standalone_export_and_security_limits` (`tests/test_phase92.cpp:159: rres.ok`)
  - `phase92_wasm_wasi_exit_code_and_build_target` (`tests/test_phase92.cpp:200: rres.ok`)

### B. `libmuz.dll` Exports, FFI Plugin & C/C++20 Embedding (Wine 8.0)
- `libmuz.dll`: **`50` exported `muz_*` C API symbols** (verified via `x86_64-w64-mingw32-objdump -p`). Imports only `KERNEL32.dll` and `msvcrt.dll`.
- `ffi_plugin.dll`: exports exactly 1 symbol `[0] muz_ffi_plugin_init`; imports `KERNEL32.dll`, `msvcrt.dll`, `libmuz.dll`.
- `examples/phase9/embed_c.c` compiled with `x86_64-w64-mingw32-gcc` linking `-lmuz` (`libmuz.dll`), run under Wine 8.0 **without** `WINEPATH`:
  ```
  MUZ 0.9.4 | C ABI 1.0.0 | FFI ABI 1 | Bytecode v1
  init: runtime-A
  init: runtime-B
  rt1.add(19, 23) = 42
  isolated: runtime-A vs runtime-B
  rt1 peak mem: 361 bytes
  ```
- `examples/phase9/embed_cpp.cpp` compiled with `x86_64-w64-mingw32-g++` linking `-lmuz` (`libmuz.dll`), run under Wine 8.0 (with `WINEPATH` for `embed_cpp.exe`'s own libstdc++):
  ```
  C++ Host embedding MUZ 0.9.4 (C ABI 1.0.0)
  compiled bytecode size: 1171 bytes
  cycle 1 square(7)= 49
  cycle 2 square(7)= 49
  cycle 3 square(7)= 49
  ```

### C. CLI, Bytecode, Packaging, Extraction, WASM & Standalone Launcher (Wine 8.0, ZERO `WINEPATH`)
- `muz.exe --version` -> `MUZ 0.9.4`
- `muz.exe run examples/hello.muz` -> PASS
- `muz.exe run --bytecode examples/hello.muz` -> PASS (full disassembly + execution)
- `muz.exe check examples/errors_demo.muz` -> exact diagnostics, exit code **`2`**
- `muz.exe build --dir examples/phase9/portable_package --out Z:\tmp\muz_win094\dist --bytecode --release` -> `2377 bytes, sha256=52c7f249550e56c446f761117b57e22a5b7d800009349f70ddc56bca3379efa4`
- `muz.exe package create` -> `3584 bytes, 3 files, sha256=145ad6c8808951afc20160ff0d8134ec9bf5430cc4f656053a68fc032daba4d4`
- `muz.exe package verify` -> `VERIFIED`
- `muz.exe package inspect` -> 3 files listed (`app-manifest.json`, `app.mbc`, `resources/assets/greeting.txt`)
- `muz.exe package extract` -> extracted cleanly including `resources/assets/greeting.txt` (34 bytes)
- `muz.exe wasm compile examples/phase9/wasm_demo.muz --wasi` -> `1065 bytes, sha256=ff646565686b23e1f3e90049b13d7d36bdf5edd885ce0df2402be290bf6bb944` (**bit-for-bit identical** to Linux x86-64!)
- `muz.exe wasm validate` -> `Valid WebAssembly v1` (7 sections, 8 types, 10 functions, 1 data segment)
- `muz.exe build --dir examples/phase9/standalone_app --launcher --release` -> honest exit code `1`: `Toolchain 'x86_64-w64-mingw32-g++' (or Windows MSVC host) not available.`
- **Standalone launcher runtime test**: Compiled `standalone_demo.mbc` (`5776 bytes, sha256=fca1388f737e04e424b0e6ef2f895315120f99f580ee877f8d4949707890b07f`, built by Windows `muz.exe`) embedded into a standalone C++20 launcher linked statically with `build-windows-x86_64/libmuz_core.a` (`standalone_demo.exe`, 4.7M, imports only `KERNEL32.dll` and `msvcrt.dll`), executed from a clean directory under Wine 8.0:
  ```
  Hello, alpha from standalone MUZ 0.9.2!
  fib(10): 55
  ```

### D. Linux x86-64 Regression Verification (Post-Fix)
- `make -j2 all native native-examples test`: **`MUZ Test Summary: 138 passed, 0 failed (138 total)`**
- `node --experimental-strip-types scripts/test_hosted_registry.mjs`: **`ALL hosted registry integration & security tests PASSED!`**

---

## 5. Honest Remaining Limitations

- **Not native Windows hardware**: All runtime results above were executed under **Wine 8.0 on Linux x86-64**. Native Windows 10/11 / Server (`windows-2022`) MSVC builds and runs are configured in `.github/workflows/ci.yml` but **unverified** until executed on a GitHub runner.
- **3 WASM execution tests unexecuted on Wine**: `phase92_wasm_compile_validate_and_wasi_execute`, `phase92_wasm_standalone_export_and_security_limits`, and `phase92_wasm_wasi_exit_code_and_build_target` require a Windows `node.exe` binary in `PATH` to test the Windows `CreateProcessA` subprocess runner in `src/muz/wasm_backend.cpp`.
- **In-process Windows launcher compiler invocation unexecuted**: `deploy.cpp`'s `runCompilerDirect()` (`CreateProcessA` + MSVC/MinGW flag dispatch) was compiled cleanly but could not be triggered from `muz.exe` inside Wine because no Windows-native `g++.exe` or `cl.exe` is installed in Wine.
- **Post-edit rebuild confirmed**: After switching MinGW launcher flags from `-static-libgcc -static-libstdc++` to `-static` in `src/muz/deploy.cpp:941`, both `build-windows-x86_64` and Linux `build/` were rebuilt cleanly and re-verified (`135/138` under Wine 8.0, `138/138` on Linux x86-64). The web workbench also built and passed TypeScript type-checking (`tsc --noEmit`).
