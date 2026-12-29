# MUZ 0.9.1 C API Reference (`v1.0.0`)

Public header: `include/muz/muz_c_api.h`  
Shared library: `build/libmuz.so` (`SONAME libmuz.so.1`)  
Static library: `build/libmuz_core.a`

## 1. ABI Compatibility & Ownership Rules

- **Version Macros**: `MUZ_C_API_VERSION_MAJOR_NUM` (`1`), `MUZ_C_API_VERSION_MINOR_NUM` (`0`), `MUZ_C_API_VERSION_PATCH_NUM` (`0`), `MUZ_FFI_ABI_VERSION_NUM` (`1`).
- **Opaque Handles**: Callers interact strictly with `muz_runtime_t*`, `muz_bytecode_t*`, and `muz_value_t*`.
- **Ownership**:
  - Callers own every returned `muz_runtime_t*` (`muz_runtime_destroy`), `muz_bytecode_t*` (`muz_bytecode_destroy`), and `muz_value_t*` (`muz_value_destroy`).
  - `const char*` pointers returned by `muz_runtime_last_stdout`, `muz_runtime_last_error`, `muz_value_as_string`, and version helpers remain valid only until the next mutating call on that runtime/value or destruction.
  - `muz_value_string()`, `muz_runtime_eval_source()`, and `muz_runtime_load_bytecode()` copy caller buffers internally.
- **Thread Safety**:
  - Distinct `muz_runtime_t*` instances share zero mutable VM, policy, or FFI state and may run on separate threads concurrently.
  - A single `muz_runtime_t*` must not be used concurrently from multiple threads without external synchronization.

## 2. Error Codes (`muz_error_code_t`)

| Code | Value | Meaning |
| --- | --- | --- |
| `MUZ_OK` | `0` | Success |
| `MUZ_ERR_INVALID_ARG` | `1` | Null pointer, bad count, or invalid parameter |
| `MUZ_ERR_COMPILE` | `2` | Lex/parse/semantic/codegen failure |
| `MUZ_ERR_RUNTIME` | `3` | VM runtime trap, limit exceeded, or unhandled exception |
| `MUZ_ERR_BYTECODE` | `4` | Invalid/corrupted `MUZBC001` bytecode |
| `MUZ_ERR_POLICY` | `5` | Action blocked by runtime security policy |
| `MUZ_ERR_FFI` | `6` | FFI signature, plugin load, or symbol mismatch |
| `MUZ_ERR_IO` | `7` | File open/read/write failure |
| `MUZ_ERR_VERSION` | `8` | Bytecode or FFI ABI version mismatch |
| `MUZ_ERR_OOM` | `9` | Allocation failure |
| `MUZ_ERR_INTERNAL` | `10` | Unexpected internal failure |

## 3. Function Reference

### Version Inspection
- `uint32_t muz_c_api_version_major(void)` / `_minor` / `_patch`
- `const char* muz_c_api_version_string(void)` — returns `"1.0.0"`
- `const char* muz_version_string(void)` — returns `"0.9.1"`
- `uint32_t muz_bytecode_format_version(void)` — returns `1`
- `uint32_t muz_ffi_version(void)` — returns `1`

### Runtime Lifecycle & Policies
- `muz_runtime_t* muz_runtime_create(void)` / `void muz_runtime_destroy(muz_runtime_t* rt)` / `void muz_runtime_reset(muz_runtime_t* rt)`
- `muz_error_code_t muz_runtime_set_limits(muz_runtime_t* rt, size_t max_memory_bytes, size_t max_steps, size_t max_call_depth)`
- `muz_error_code_t muz_runtime_set_max_file_bytes(muz_runtime_t* rt, size_t max_file_bytes)`
- `muz_error_code_t muz_runtime_add_fs_root(muz_runtime_t* rt, const char* root_path)`
- `muz_error_code_t muz_runtime_add_module_path(muz_runtime_t* rt, const char* dir_path)`
- `muz_error_code_t muz_runtime_set_allow_env(muz_runtime_t* rt, int allow_env)`
- `muz_error_code_t muz_runtime_allow_env_key(muz_runtime_t* rt, const char* key)`
- `muz_error_code_t muz_runtime_set_env_override(muz_runtime_t* rt, const char* key, const char* value)`
- `muz_error_code_t muz_runtime_set_sandbox_strict(muz_runtime_t* rt, int strict)`
- `muz_error_code_t muz_runtime_set_allow_ffi(muz_runtime_t* rt, int allow_ffi)`
- `muz_error_code_t muz_runtime_allow_ffi_library(muz_runtime_t* rt, const char* library_path)`

### Diagnostics & Memory Stats
- `const char* muz_runtime_last_stdout(const muz_runtime_t* rt)`
- `const char* muz_runtime_last_error(const muz_runtime_t* rt)`
- `muz_error_code_t muz_runtime_last_error_code(const muz_runtime_t* rt)`
- `void muz_runtime_clear_error(muz_runtime_t* rt)`
- `size_t muz_runtime_memory_bytes(const muz_runtime_t* rt)`
- `size_t muz_runtime_peak_memory_bytes(const muz_runtime_t* rt)`

### Compilation, Bytecode, & Function Invocation
- `muz_error_code_t muz_runtime_eval_source(muz_runtime_t* rt, const char* source, const char* filename)`
- `muz_error_code_t muz_runtime_compile_source(muz_runtime_t* rt, const char* source, const char* filename, muz_bytecode_t** out_bc)`
- `muz_error_code_t muz_runtime_load_bytecode(muz_runtime_t* rt, const uint8_t* data, size_t size, muz_bytecode_t** out_bc)`
- `muz_error_code_t muz_runtime_load_bytecode_file(muz_runtime_t* rt, const char* path, muz_bytecode_t** out_bc)`
- `muz_error_code_t muz_runtime_exec_bytecode(muz_runtime_t* rt, const muz_bytecode_t* bc)`
- `muz_error_code_t muz_bytecode_save_file(const muz_bytecode_t* bc, const char* path, char* err_buf, size_t err_buf_size)`
- `size_t muz_bytecode_size(const muz_bytecode_t* bc)` / `void muz_bytecode_destroy(muz_bytecode_t* bc)`
- `muz_error_code_t muz_runtime_call_function(muz_runtime_t* rt, const char* func_name, size_t argc, const muz_value_t* const* argv, muz_value_t** out_result)`

### Values (`MUZ_VAL_NULL`, `BOOL`, `INT`, `FLOAT`, `STRING`, `OTHER`)
- Constructors: `muz_value_null()`, `muz_value_bool(int)`, `muz_value_int(int64_t)`, `muz_value_float(double)`, `muz_value_string(const char*, size_t)`
- Accessors: `muz_value_kind()`, `muz_value_as_bool()`, `muz_value_as_int()`, `muz_value_as_float()`, `muz_value_as_string(val, &len)`
- Cleanup: `muz_value_destroy(muz_value_t*)`

### FFI & WASM Sandbox Shim
- `muz_error_code_t muz_runtime_register_native_fn(...)`
- `muz_error_code_t muz_runtime_load_ffi_library(muz_runtime_t* rt, const char* library_path)`
- `muz_error_code_t muz_wasm_run_bytecode(data, size, max_memory_bytes, max_steps, stdout_buf, stdout_buf_size, err_buf, err_buf_size)`
