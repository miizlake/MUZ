#ifndef MUZ_C_API_H
#define MUZ_C_API_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) || defined(__CYGWIN__)
#  ifdef MUZ_BUILDING_SHARED
#    define MUZ_API __declspec(dllexport)
#  elif defined(MUZ_USE_SHARED)
#    define MUZ_API __declspec(dllimport)
#  else
#    define MUZ_API
#  endif
#  define MUZ_PLUGIN_EXPORT __declspec(dllexport)
#elif defined(__GNUC__) && __GNUC__ >= 4
#  define MUZ_API __attribute__((visibility("default")))
#  define MUZ_PLUGIN_EXPORT __attribute__((visibility("default")))
#else
#  define MUZ_API
#  define MUZ_PLUGIN_EXPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * MUZ Public C ABI (v1.0.0) — Stable Embedding & Native Interoperability Header
 *
 * ABI & Ownership Rules:
 *   - Only opaque handles and C scalar/buffer types cross the ABI boundary.
 *   - Returned `const char*` pointers owned by a `muz_runtime_t*` remain valid
 *     until the next call on that runtime or `muz_runtime_destroy()`.
 *   - Returned `muz_value_t*` and `muz_bytecode_t*` handles MUST be freed with
 *     `muz_value_destroy()` and `muz_bytecode_destroy()` respectively.
 *   - Strings passed into `muz_value_string()` and source/bytecode buffers are
 *     copied internally; callers retain ownership of input buffers.
 *
 * Thread-Safety Rules:
 *   - Independent `muz_runtime_t*` instances share no mutable execution state
 *     and may execute concurrently on separate threads.
 *   - A single `muz_runtime_t*` instance MUST NOT be accessed concurrently
 *     from multiple threads without external synchronization.
 * ============================================================================ */

#define MUZ_C_API_VERSION_MAJOR_NUM 1u
#define MUZ_C_API_VERSION_MINOR_NUM 0u
#define MUZ_C_API_VERSION_PATCH_NUM 0u
#define MUZ_FFI_ABI_VERSION_NUM     1u

typedef struct muz_runtime muz_runtime_t;
typedef struct muz_bytecode muz_bytecode_t;
typedef struct muz_value muz_value_t;

typedef enum muz_error_code {
    MUZ_OK = 0,
    MUZ_ERR_INVALID_ARG = 1,
    MUZ_ERR_COMPILE = 2,
    MUZ_ERR_RUNTIME = 3,
    MUZ_ERR_BYTECODE = 4,
    MUZ_ERR_POLICY = 5,
    MUZ_ERR_FFI = 6,
    MUZ_ERR_IO = 7,
    MUZ_ERR_VERSION = 8,
    MUZ_ERR_OOM = 9,
    MUZ_ERR_INTERNAL = 10
} muz_error_code_t;

typedef enum muz_value_kind {
    MUZ_VAL_NULL = 0,
    MUZ_VAL_BOOL = 1,
    MUZ_VAL_INT = 2,
    MUZ_VAL_FLOAT = 3,
    MUZ_VAL_STRING = 4,
    MUZ_VAL_OTHER = 5
} muz_value_kind_t;

/* Native callback signature for host-registered FFI functions.
 * Return MUZ_OK on success and write a newly created muz_value_t* into *out_result
 * (or leave NULL to return MUZ language null). On failure, return a non-zero error
 * code and optionally write a NUL-terminated error message into err_buf. */
typedef muz_error_code_t (*muz_native_fn_t)(
    muz_runtime_t* runtime,
    size_t argc,
    const muz_value_t* const* argv,
    muz_value_t** out_result,
    char* err_buf,
    size_t err_buf_size,
    void* user_data
);

/* Plugin entry symbol expected when loading a dynamic FFI plugin library. */
typedef int (*muz_ffi_plugin_init_fn_t)(muz_runtime_t* runtime, uint32_t expected_ffi_version);

/* ---------- Version & ABI inspection ---------- */
MUZ_API uint32_t muz_c_api_version_major(void);
MUZ_API uint32_t muz_c_api_version_minor(void);
MUZ_API uint32_t muz_c_api_version_patch(void);
MUZ_API const char* muz_c_api_version_string(void);
MUZ_API const char* muz_version_string(void);
MUZ_API uint32_t muz_bytecode_format_version(void);
MUZ_API uint32_t muz_ffi_version(void);

/* ---------- Runtime lifecycle ---------- */
MUZ_API muz_runtime_t* muz_runtime_create(void);
MUZ_API void muz_runtime_destroy(muz_runtime_t* rt);
MUZ_API void muz_runtime_reset(muz_runtime_t* rt);

/* ---------- Per-instance runtime policies ---------- */
MUZ_API muz_error_code_t muz_runtime_set_limits(
    muz_runtime_t* rt,
    size_t max_memory_bytes,
    size_t max_steps,
    size_t max_call_depth
);
MUZ_API muz_error_code_t muz_runtime_set_max_file_bytes(muz_runtime_t* rt, size_t max_file_bytes);
MUZ_API muz_error_code_t muz_runtime_add_fs_root(muz_runtime_t* rt, const char* root_path);
MUZ_API muz_error_code_t muz_runtime_add_module_path(muz_runtime_t* rt, const char* dir_path);
MUZ_API muz_error_code_t muz_runtime_set_allow_env(muz_runtime_t* rt, int allow_env);
MUZ_API muz_error_code_t muz_runtime_allow_env_key(muz_runtime_t* rt, const char* key);
MUZ_API muz_error_code_t muz_runtime_set_env_override(muz_runtime_t* rt, const char* key, const char* value);
MUZ_API muz_error_code_t muz_runtime_set_sandbox_strict(muz_runtime_t* rt, int strict);
MUZ_API muz_error_code_t muz_runtime_set_allow_ffi(muz_runtime_t* rt, int allow_ffi);
MUZ_API muz_error_code_t muz_runtime_allow_ffi_library(muz_runtime_t* rt, const char* library_path);

/* ---------- Output & error reporting ---------- */
MUZ_API const char* muz_runtime_last_stdout(const muz_runtime_t* rt);
MUZ_API const char* muz_runtime_last_error(const muz_runtime_t* rt);
MUZ_API muz_error_code_t muz_runtime_last_error_code(const muz_runtime_t* rt);
MUZ_API void muz_runtime_clear_error(muz_runtime_t* rt);

/* ---------- Runtime memory statistics ---------- */
MUZ_API size_t muz_runtime_memory_bytes(const muz_runtime_t* rt);
MUZ_API size_t muz_runtime_peak_memory_bytes(const muz_runtime_t* rt);

/* ---------- Source & bytecode execution ---------- */
MUZ_API muz_error_code_t muz_runtime_eval_source(
    muz_runtime_t* rt,
    const char* source,
    const char* filename
);
MUZ_API muz_error_code_t muz_runtime_compile_source(
    muz_runtime_t* rt,
    const char* source,
    const char* filename,
    muz_bytecode_t** out_bc
);
MUZ_API muz_error_code_t muz_runtime_load_bytecode(
    muz_runtime_t* rt,
    const uint8_t* data,
    size_t size,
    muz_bytecode_t** out_bc
);
MUZ_API muz_error_code_t muz_runtime_load_bytecode_file(
    muz_runtime_t* rt,
    const char* path,
    muz_bytecode_t** out_bc
);
MUZ_API muz_error_code_t muz_runtime_exec_bytecode(
    muz_runtime_t* rt,
    const muz_bytecode_t* bc
);
MUZ_API muz_error_code_t muz_bytecode_save_file(
    const muz_bytecode_t* bc,
    const char* path,
    char* err_buf,
    size_t err_buf_size
);
MUZ_API size_t muz_bytecode_size(const muz_bytecode_t* bc);
MUZ_API void muz_bytecode_destroy(muz_bytecode_t* bc);

/* ---------- Global function invocation ---------- */
/* Calls a global function defined by the most recently executed bytecode/source
 * on this runtime instance. Caller owns *out_result and must destroy it. */
MUZ_API muz_error_code_t muz_runtime_call_function(
    muz_runtime_t* rt,
    const char* func_name,
    size_t argc,
    const muz_value_t* const* argv,
    muz_value_t** out_result
);

/* ---------- Value constructors, inspection & cleanup ---------- */
MUZ_API muz_value_t* muz_value_null(void);
MUZ_API muz_value_t* muz_value_bool(int val);
MUZ_API muz_value_t* muz_value_int(int64_t val);
MUZ_API muz_value_t* muz_value_float(double val);
MUZ_API muz_value_t* muz_value_string(const char* utf8, size_t len);
MUZ_API muz_value_kind_t muz_value_kind(const muz_value_t* val);
MUZ_API int muz_value_as_bool(const muz_value_t* val);
MUZ_API int64_t muz_value_as_int(const muz_value_t* val);
MUZ_API double muz_value_as_float(const muz_value_t* val);
MUZ_API const char* muz_value_as_string(const muz_value_t* val, size_t* out_len);
MUZ_API void muz_value_destroy(muz_value_t* val);

/* ---------- Controlled FFI registration & plugin loading ---------- */
MUZ_API muz_error_code_t muz_runtime_register_native_fn(
    muz_runtime_t* rt,
    const char* name,
    size_t min_args,
    size_t max_args,
    muz_native_fn_t callback,
    void* user_data
);
MUZ_API muz_error_code_t muz_runtime_load_ffi_library(
    muz_runtime_t* rt,
    const char* library_path
);

/* ---------- Sandboxed host-side MUZBC001 bytecode helper ---------- */
/* Executes validated MUZBC001 bytecode on the native C++20 VM with zero filesystem,
 * zero env, zero FFI, and explicit memory/step caps.
 * NOTE: This does NOT execute WebAssembly (.wasm). For genuine WebAssembly MVP v1
 * compilation, validation, and WASI execution, use `muz wasm` / `muz/wasm_backend.hpp`. */
MUZ_API muz_error_code_t muz_sandbox_run_bytecode(
    const uint8_t* data,
    size_t size,
    size_t max_memory_bytes,
    size_t max_steps,
    char* stdout_buf,
    size_t stdout_buf_size,
    char* err_buf,
    size_t err_buf_size
);

/* DEPRECATED compatibility alias for muz_sandbox_run_bytecode().
 * Retained strictly for v1.0 C ABI backwards compatibility; NOT a WebAssembly runtime. */
MUZ_API muz_error_code_t muz_wasm_run_bytecode(
    const uint8_t* data,
    size_t size,
    size_t max_memory_bytes,
    size_t max_steps,
    char* stdout_buf,
    size_t stdout_buf_size,
    char* err_buf,
    size_t err_buf_size
);

#ifdef __cplusplus
}
#endif

#endif /* MUZ_C_API_H */
