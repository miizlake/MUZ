// MUZ 0.9.2 — C++20 Embedding Example (links against build/libmuz.so)
#include "muz/muz_c_api.h"

#include <iostream>
#include <string>

int main() {
    std::cout << "C++ Host embedding MUZ " << muz_version_string()
              << " (C ABI " << muz_c_api_version_string() << ")\n";

    // Repeated runtime init/cleanup cycle
    for (int i = 1; i <= 3; ++i) {
        muz_runtime_t* rt = muz_runtime_create();
        if (!rt) return 1;
        muz_runtime_set_sandbox_strict(rt, 1);
        muz_runtime_set_limits(rt, 16 * 1024 * 1024, 500000, 128);

        std::string src = "fn square(x: int) -> int { return x * x }\n"
                          "say(\"cycle\", " + std::to_string(i) + ", \"square(7)=\", square(7))\n";
        muz_bytecode_t* bc = nullptr;
        if (muz_runtime_compile_source(rt, src.c_str(), "cpp_embed.muz", &bc) != MUZ_OK) {
            std::cerr << "Compile error: " << muz_runtime_last_error(rt) << "\n";
            muz_runtime_destroy(rt);
            return 2;
        }
        if (i == 1) {
            std::cout << "compiled bytecode size: " << muz_bytecode_size(bc) << " bytes\n";
        }
        if (muz_runtime_exec_bytecode(rt, bc) != MUZ_OK) {
            std::cerr << "Exec error: " << muz_runtime_last_error(rt) << "\n";
            muz_bytecode_destroy(bc);
            muz_runtime_destroy(rt);
            return 3;
        }
        std::cout << muz_runtime_last_stdout(rt);
        muz_bytecode_destroy(bc);
        muz_runtime_destroy(rt);
    }

    return 0;
}
