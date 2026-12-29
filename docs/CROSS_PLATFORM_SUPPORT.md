# MUZ 0.9.4 — Cross-Platform Support Matrix

See:
- [`WINDOWS_X86_64_VERIFICATION_094.md`](WINDOWS_X86_64_VERIFICATION_094.md) — MUZ 0.9.4 Windows x86-64 Wine 8.0 runtime verification, bugs fixed, DLL/embedding tests & limitations
- [`CROSS_PLATFORM_VERIFICATION_093.md`](CROSS_PLATFORM_VERIFICATION_093.md) — MUZ 0.9.3 cross-platform, sanitizer & self-host verification

| Target ID | Backend | Build Script / Config | Host Status | Verification Honesty |
|---|---|---|---|---|
| `linux-x86_64` | Bytecode + Native Launcher + `libmuz.so` | `Makefile`, `CMakeLists.txt`, CI | Available (native) | **Built & tested on host** (0.9.4 Make 138/138, hosted registry PASS; 0.9.3 also verified CMake+CTest, ASan+LSan, UBSan, self-host fixpoint 42/42) |
| `linux-arm64` | Bytecode + Native Launcher + `libmuz.so` | `Makefile`, `CMakeLists.txt`, `scripts/build_linux_arm64.sh`, CI (`ubuntu-24.04-arm`) | Cross-compiler + QEMU installed (0.9.3 verified) | **Cross-compiled & executed under `qemu-aarch64-static` user-mode emulation (138/138 in 0.9.3)**. NOT native ARM64 hardware. |
| `windows-x86_64` (MinGW-w64) | Bytecode + Native Launcher + `libmuz.dll` | `CMakeLists.txt`, `scripts/build_windows_mingw.sh`, CI (`windows-x86_64-mingw`) | MinGW-w64 + Wine 8.0 installed | **Built (standalone, only `KERNEL32.dll`/`msvcrt.dll`) & executed under Wine 8.0** (`135/138` pass; 3 WASM execution tests require Windows `node.exe`; `libmuz.dll` 50 exports, `ffi_plugin.dll` `LoadLibraryA`, C & C++20 embedding, CLI, packaging, extract, standalone launcher runtime PASS). **NOT native Windows hardware.** |
| `windows-x86_64` (MSVC) | Bytecode + Native Launcher + `muz.dll` | `CMakeLists.txt`, CI (`windows-2022`) | Unavailable on Linux host | **CI-configured / unverified**; NOT executed on native Windows/MSVC runner |
| `windows-arm64` | Bytecode + Native Launcher + `muz.dll` | `CMakeLists.txt`, `scripts/build_windows_mingw.sh`, CI (`-A ARM64`) | Cross-compiler missing on host | **CI-configured / unverified**; NOT built or executed on this Linux host |
| `macos-x86_64` | Bytecode + Native Launcher + `libmuz.dylib` | `Makefile` (Darwin), `CMakeLists.txt`, `scripts/build_macos.sh`, CI (`macos-13`) | Unavailable on Linux host | **CI-configured / unverified**; NOT built or executed on this Linux host |
| `macos-arm64` | Bytecode + Native Launcher + `libmuz.dylib` | `Makefile` (Darwin), `CMakeLists.txt`, `scripts/build_macos.sh`, CI (`macos-14`) | Unavailable on Linux host | **CI-configured / unverified**; NOT built or executed on this Linux host |
| `android-arm64` | Bytecode + Native Launcher + `libmuz.so` (Termux / NDK) | `CMakeLists.txt`, `scripts/build_android_arm64.sh`, CI (NDK r26d) | NDK missing on host | **CI-configured / unverified**; NOT built or executed on this x86-64 host |
| `wasm32` | Genuine pure-C++20 MUZ -> `.wasm` MVP v1 (subset) | Built-in (`src/muz/wasm_backend.cpp`) | **Available (native)** | **Compiled, validated & executed on Linux host** (Node.js v22.24.0 `WebAssembly`); compiled & validated bit-for-bit on Windows `muz.exe` (Wine) |
| `wasm32-wasi` | Genuine pure-C++20 MUZ -> `.wasm` WASI (subset) | Built-in + `scripts/run_wasm.mjs` | **Available (native)** | **Compiled, validated & executed on Linux host** (Node.js v22.24.0 `node:wasi`); compiled & validated bit-for-bit on Windows `muz.exe` (Wine) |
| Full C++20 VM (`emscripten`) | Complete compiler & VM via Emscripten | `CMakeLists.txt`, `scripts/build_wasm_emscripten.sh`, CI (`continue-on-error: true`) | Emscripten SDK missing on host | **Source/CMake prepared & CI-configured; unverified** (not compiled on this host) |
| Full C++20 VM (`wasi-sdk`) | Complete compiler & VM via WASI SDK | `CMakeLists.txt`, `scripts/build_wasm_wasi.sh`, CI (`continue-on-error: true`) | WASI SDK missing on host | **Source/CMake prepared & CI-configured; unverified** (not compiled on this host) |
