# MUZ 0.9.2 — Genuine WebAssembly & WASI Backend

MUZ 0.9.2 replaces the old host-side sandboxed bytecode claim with a **genuine pure-C++20 WebAssembly MVP v1 (`.wasm`) compiler, validator/inspector, and isolated WASI runtime executor**.

## Architecture
- **Compiler** (`include/muz/wasm_backend.hpp`, `src/muz/wasm_backend.cpp`): Reuses MUZ's Lexer & Parser and directly emits valid WebAssembly MVP v1 binaries (`\0asm\x01\x00\x00\x00`) with zero Emscripten or external compiler requirement.
- **Validator & Inspector**: Pure-C++20 binary parser validating magic header, version, ascending section order, LEB128 bounds, function/code counts, imports, exports, and linear memory limits.
- **Runtime Executor** (`scripts/run_wasm.mjs`): Invokes Node.js v22's native `WebAssembly` engine and `node:wasi` (`wasi_snapshot_preview1`) with:
  - Zero filesystem preopens (`preopens: {}`)
  - Zero host environment variables (`env: {}`)
  - Import allowlist restricted to `wasi_snapshot_preview1.fd_write` and `wasi_snapshot_preview1.proc_exit`
  - Linear memory page caps verified before/during/after execution
  - Subprocess timeout kill (`SIGKILL`) via POSIX `poll()` + `waitpid()` (zero shell)

## Supported Subset vs Explicit Diagnostics
Supported natively inside `.wasm`:
- Types: `int` (`i64`), `float` (`f64`), `bool` (`i32`), `null`/`void`, interned string literals (`i64` packed slice into static linear memory)
- Functions, forward calls, recursion, top-level globals (`let`/`const`), local scopes, assignments & compound assignments
- Arithmetic, comparison, short-circuit `&&`/`||`, `int` -> `float` promotion
- Control flow: `if`/`else if`/`else`, `while`, C-style `for` (with proper `continue` increment target), `break`, `continue`, `return`
- Builtins: `say()`, `print()`, `exit()` (WASI), `abs()`, `to_int()`, `to_float()`, `sqrt()`, `floor()`, `ceil()`, `min()`, `max()`
- Pure-WASM runtime helpers emitted inside the module for `i64` (including `INT64_MIN`), `f64` (`nan`, `inf`, negatives, trailing zero trimming), `bool`, and static UTF-8 string output.

Explicitly rejected with `line:col` errors (never falls back to a native shim):
- Arrays, dicts, tuples, structs, enums, interfaces, `match`, closures, exceptions (`try`/`catch`/`throw`), async/generators, variadics, module imports, runtime string concatenation, `for..in`.

## CLI Usage
```bash
# Compile WASI module & execute
./build/muz wasm compile examples/phase9/wasm_demo.muz -o build/wasm_demo.wasm --wasi
./build/muz wasm validate build/wasm_demo.wasm
./build/muz wasm inspect build/wasm_demo.wasm
./build/muz wasm run build/wasm_demo.wasm

# Build target integration
./build/muz build --target wasm32-wasi --dir examples/phase9/wasm_demo_proj
./build/muz build --target wasm32 --dir my_math_proj

# Standalone export call
./build/muz wasm compile math.muz -o math.wasm --standalone
./build/muz wasm run math.wasm --export add_mul --arg 3 --arg 4 --arg 6
```

## Legacy C API Clarification
The v1.0 C API symbol `muz_wasm_run_bytecode()` is **deprecated** and retained solely for ABI compatibility. It delegates to `muz_sandbox_run_bytecode()`, which runs `MUZBC001` bytecode on the native C++20 VM in strict sandbox mode — it is **NOT** WebAssembly.

## Full C++20 Compiler & VM → WebAssembly Investigation (MUZ 0.9.3)
- Audit of `src/muz/` and `include/muz/` confirmed **zero** uses of `std::thread`, `std::mutex`, `std::condition_variable`, `std::async`, or `std::future` (the entire compiler and VM are single-threaded).
- POSIX-only headers and host-only features (`<fcntl.h>`, `<poll.h>`, `<sys/wait.h>`, `<unistd.h>`, `<csignal>`, `DynamicLibrary`, `runCompilerDirect()`, registry `serve`/curl client) are now guarded for `__wasi__` and `__EMSCRIPTEN__`.
- `CMakeLists.txt` supports `MUZ_STATIC_ONLY` (disabling `Threads`, `CMAKE_DL_LIBS`, `-rdynamic`, and shared library targets) and configures Emscripten link flags (`-fexceptions`, `ALLOW_MEMORY_GROWTH=1`, `FORCE_FILESYSTEM=1`, `STACK_SIZE=4194304`, `EXPORTED_RUNTIME_METHODS=FS,callMain`).
- Build scripts are provided at `scripts/build_wasm_emscripten.sh` and `scripts/build_wasm_wasi.sh`, and experimental CI jobs (`continue-on-error: true`) are configured in `.github/workflows/ci.yml`.
- **Unverified on this host**: Neither Emscripten (`em++`) nor WASI SDK (`WASI_SDK_PATH`) is installed in this environment, so compiling/linking the full C++20 compiler and VM to `.wasm` has NOT yet been verified.

## Honest Limitations
- The **built-in** pure-C++20 `.wasm` backend (`wasm32` / `wasm32-wasi`) is verified on this host for its documented subset.
- Compiling the **full C++20 MUZ VM** (closures, GC heap objects, modules, exceptions) to `.wasm` via Emscripten or WASI SDK is prepared in source/CMake/scripts, but remains **unverified** until built with those SDKs. C++ exception handling support under WASI SDK will need confirmation against the chosen SDK version.
- Pure-WASM float formatting currently formats finite values fitting in unsigned 64-bit integer parts with 6 decimal digits (trailing zeros trimmed).
