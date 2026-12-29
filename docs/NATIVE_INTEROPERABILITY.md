# MUZ 0.9.1 Native Interoperability Architecture

MUZ `0.9.1` establishes native interoperability through three layers without replacing MUZ's C++20 VM or adding mandatory external runtime dependencies:

1. **Public C ABI (`include/muz/muz_c_api.h`, `src/muz/muz_c_api.cpp`)**:
   - Versioned at `1.0.0`, exposing opaque handles (`muz_runtime_t*`, `muz_bytecode_t*`, `muz_value_t*`) compiled into `build/libmuz.so` (`SONAME libmuz.so.1`) and `build/libmuz_core.a`.
   - Zero internal C++ types (`Value`, `VirtualMachine`, `std::string`) cross the ABI boundary.
2. **Controlled Foreign Function Interface (`include/muz/ffi.hpp`, `src/muz/ffi.cpp`, `std/ffi`)**:
   - Host applications register native callbacks directly via `muz_runtime_register_native_fn` / `FfiRegistry::registerFunction`, or load allowlisted dynamic plugins (`.so` / `.dylib` / `.dll`) exporting:
     ```c
     int muz_ffi_plugin_init(muz_runtime_t* runtime, uint32_t expected_ffi_version);
     ```
   - Plugin shared libraries are loaded dynamically using `DynamicLibrary` (`dlopen` on POSIX) and resolve MUZ C API symbols from the host process (compiled with `-rdynamic` on executables, and **without** linking a duplicate copy of `libmuz` into the plugin to prevent duplicate runtime/ASan state).
3. **Ecosystem Integration Paths**:
   - **C / C++ (Priority Foundation)**: Direct linkage against `libmuz.so` + `include/muz/muz_c_api.h`, verified by `examples/phase9/embed_c.c` and `examples/phase9/embed_cpp.cpp`.
   - **Python / Node.js / Rust**: Consume `build/libmuz.so` directly via `ctypes`/`cffi` (Python), `ffi-napi`/`koffi` or subprocess JSON CLI (`--format json`) (JavaScript/Node.js), or `extern "C"` FFI crates (Rust), without adding Python, Node, or Rust dependencies to MUZ itself. The MUZ Workbench (`server.ts`) uses the `--format json` CLI subprocess interface.

## CLI Inspection & Build Commands

```bash
./build/muz native info [--format text|json]
./build/muz native build [--format text|json]
./build/muz native inspect <library-path> [--format text|json]
./build/muz embed example --lang c|cpp
```

## Example Verification Status

- `build/libmuz.so` (`3,365,552` bytes) and `build/libmuz_core.a` (`9,175,996` bytes): **VERIFIED** on `linux-x86_64`.
- `build/examples/phase9/ffi_plugin.so`: loaded and invoked (`plugin_mul(6, 7) == 42`) in `test_phase9.cpp` under standard, ASan+LSan, and UBSan builds: **VERIFIED**.
- Windows `.dll` and macOS `.dylib` plugin loading: **IMPLEMENTED, NOT TESTED** (host is Linux x86_64).
