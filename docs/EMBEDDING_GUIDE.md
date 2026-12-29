# MUZ 0.9.1 Embedding Guide (C11 & C++20)

Host applications can embed isolated MUZ runtime instances via `include/muz/muz_c_api.h` linked against `build/libmuz.so` (shared, `SONAME libmuz.so.1`) or `build/libmuz_core.a` (static).

## Building the Libraries and Runnable Examples

```bash
make -j4 all native native-examples
./build/examples/phase9/embed_c
./build/examples/phase9/embed_cpp
```

You can also print minimal starter snippets directly from the CLI:
```bash
./build/muz embed example --lang c
./build/muz embed example --lang cpp
```

## Minimal C11 Host (`examples/phase9/embed_c.c`)

1. Call `muz_runtime_create()` to allocate an isolated runtime.
2. Configure policy (`muz_runtime_set_limits`, `muz_runtime_set_allow_ffi`, `muz_runtime_allow_ffi_library`, `muz_runtime_add_fs_root`, `muz_runtime_set_sandbox_strict`).
3. Evaluate source (`muz_runtime_eval_source`) or precompile (`muz_runtime_compile_source`) / load (`muz_runtime_load_bytecode`) validated bytecode and run (`muz_runtime_exec_bytecode`).
4. Marshal primitives via `muz_value_int`, `muz_value_float`, `muz_value_bool`, `muz_value_string` and call MUZ functions via `muz_runtime_call_function`.
5. Destroy every created `muz_value_t*`, `muz_bytecode_t*`, and `muz_runtime_t*`.

Linking manually on Linux (`linux-x86_64`):
```bash
gcc -std=c11 -O2 -Iinclude my_host.c -Lbuild -Wl,-rpath,'$ORIGIN/build' -lmuz -o my_host
```

## Multiple Isolated Instances & Repeated Reset/Cleanup

- `examples/phase9/embed_c.c` verifies two concurrent/independent `muz_runtime_t*` instances (`rt1`, `rt2`) holding different global `tag` values (`"runtime-A"` vs `"runtime-B"`), ensuring zero shared VM state, plus `muz_runtime_call_function(rt1, "add", ...)` returning `42` and peak memory tracking (`361` bytes).
- `examples/phase9/embed_cpp.cpp` compiles source once (`1,171` bytes), runs three repeated `muz_runtime_create` / `exec` / `call_function` / `muz_runtime_destroy` cycles (`square(7) == 49`), and checks zero leaked state between cycles.
- Verified runtime latency on host: median `3.90 ms` (`embed_c`), `4.19 ms` (`embed_cpp`), verified leak-free under ASan+LSan (`detect_leaks=1`).
