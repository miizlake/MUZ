/* MUZ 0.9.2 — C Embedding Example (links against build/libmuz.so) */
#include "muz/muz_c_api.h"
#include <stdio.h>

int main(void) {
    printf("MUZ %s | C ABI %s | FFI ABI %u | Bytecode v%u\n",
           muz_version_string(),
           muz_c_api_version_string(),
           muz_ffi_version(),
           muz_bytecode_format_version());

    muz_runtime_t* rt1 = muz_runtime_create();
    muz_runtime_t* rt2 = muz_runtime_create();
    if (!rt1 || !rt2) {
        fprintf(stderr, "Failed to create MUZ runtimes\n");
        muz_runtime_destroy(rt1);
        muz_runtime_destroy(rt2);
        return 1;
    }

    muz_runtime_set_sandbox_strict(rt1, 1);
    muz_runtime_set_limits(rt1, 16 * 1024 * 1024, 1000000, 128);
    muz_runtime_set_sandbox_strict(rt2, 1);
    muz_runtime_set_limits(rt2, 16 * 1024 * 1024, 1000000, 128);

    const char* prog1 =
        "let label = \"runtime-A\"\n"
        "fn add(a: int, b: int) -> int { return a + b }\n"
        "fn get_label() -> string { return label }\n"
        "say(\"init:\", label)\n";

    const char* prog2 =
        "let label = \"runtime-B\"\n"
        "fn get_label() -> string { return label }\n"
        "say(\"init:\", label)\n";

    if (muz_runtime_eval_source(rt1, prog1, "rt1.muz") != MUZ_OK) {
        fprintf(stderr, "rt1 error: %s\n", muz_runtime_last_error(rt1));
        muz_runtime_destroy(rt1);
        muz_runtime_destroy(rt2);
        return 2;
    }
    if (muz_runtime_eval_source(rt2, prog2, "rt2.muz") != MUZ_OK) {
        fprintf(stderr, "rt2 error: %s\n", muz_runtime_last_error(rt2));
        muz_runtime_destroy(rt1);
        muz_runtime_destroy(rt2);
        return 2;
    }

    printf("%s%s", muz_runtime_last_stdout(rt1), muz_runtime_last_stdout(rt2));

    muz_value_t* a = muz_value_int(19);
    muz_value_t* b = muz_value_int(23);
    const muz_value_t* args[2] = { a, b };
    muz_value_t* sum = NULL;
    if (muz_runtime_call_function(rt1, "add", 2, args, &sum) == MUZ_OK && sum) {
        printf("rt1.add(19, 23) = %lld\n", (long long)muz_value_as_int(sum));
        muz_value_destroy(sum);
    }
    muz_value_destroy(a);
    muz_value_destroy(b);

    muz_value_t* l1 = NULL;
    muz_value_t* l2 = NULL;
    if (muz_runtime_call_function(rt1, "get_label", 0, NULL, &l1) == MUZ_OK &&
        muz_runtime_call_function(rt2, "get_label", 0, NULL, &l2) == MUZ_OK) {
        size_t n1 = 0, n2 = 0;
        const char* s1 = muz_value_as_string(l1, &n1);
        const char* s2 = muz_value_as_string(l2, &n2);
        printf("isolated: %.*s vs %.*s\n", (int)n1, s1, (int)n2, s2);
    }
    muz_value_destroy(l1);
    muz_value_destroy(l2);

    printf("rt1 peak mem: %zu bytes\n", muz_runtime_peak_memory_bytes(rt1));

    muz_runtime_destroy(rt1);
    muz_runtime_destroy(rt2);
    return 0;
}
