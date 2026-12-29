/* MUZ 0.9.4 — Controlled FFI Dynamic Plugin Example (.so / .dylib / .dll) */
#include "muz/muz_c_api.h"
#include <stdio.h>

static muz_error_code_t plugin_mul(
    muz_runtime_t* rt,
    size_t argc,
    const muz_value_t* const* argv,
    muz_value_t** out_result,
    char* err_buf,
    size_t err_buf_size,
    void* user_data
) {
    (void)rt;
    (void)user_data;
    if (argc != 2) {
        snprintf(err_buf, err_buf_size, "plugin_mul expects exactly 2 arguments");
        return MUZ_ERR_INVALID_ARG;
    }
    if (muz_value_kind(argv[0]) != MUZ_VAL_INT || muz_value_kind(argv[1]) != MUZ_VAL_INT) {
        snprintf(err_buf, err_buf_size, "plugin_mul expects two integer arguments");
        return MUZ_ERR_INVALID_ARG;
    }
    int64_t a = muz_value_as_int(argv[0]);
    int64_t b = muz_value_as_int(argv[1]);
    *out_result = muz_value_int(a * b);
    return MUZ_OK;
}

static muz_error_code_t plugin_greet(
    muz_runtime_t* rt,
    size_t argc,
    const muz_value_t* const* argv,
    muz_value_t** out_result,
    char* err_buf,
    size_t err_buf_size,
    void* user_data
) {
    (void)rt;
    (void)user_data;
    if (argc != 1 || muz_value_kind(argv[0]) != MUZ_VAL_STRING) {
        snprintf(err_buf, err_buf_size, "plugin_greet expects one string argument");
        return MUZ_ERR_INVALID_ARG;
    }
    size_t len = 0;
    const char* s = muz_value_as_string(argv[0], &len);
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "Hello from native plugin, %.*s!", (int)len, s);
    if (n < 0) {
        snprintf(err_buf, err_buf_size, "formatting failed");
        return MUZ_ERR_INTERNAL;
    }
    if ((size_t)n >= sizeof(buf)) n = (int)(sizeof(buf) - 1);
    *out_result = muz_value_string(buf, (size_t)n);
    return MUZ_OK;
}

MUZ_PLUGIN_EXPORT int muz_ffi_plugin_init(muz_runtime_t* runtime, uint32_t expected_ffi_version) {
    if (!runtime) return 1;
    if (expected_ffi_version != MUZ_FFI_ABI_VERSION_NUM) {
        return 2; /* ABI version mismatch */
    }
    if (muz_runtime_register_native_fn(runtime, "plugin_mul", 2, 2, plugin_mul, NULL) != MUZ_OK) {
        return 3;
    }
    if (muz_runtime_register_native_fn(runtime, "plugin_greet", 1, 1, plugin_greet, NULL) != MUZ_OK) {
        return 4;
    }
    return 0;
}
