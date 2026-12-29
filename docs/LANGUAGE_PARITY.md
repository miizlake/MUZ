# MUZ 0.8.0 — Language Parity (C++20 vs Self-Hosted `muzc`)

Differential test suite executed via `./build/muz selfhost test --stage stage2` and `--stage stage3`.
Both **C++20** and **self-hosted `muzc`** bytecode outputs are validated with `validateBytecode` before execution.
Both **Stage 2** and **Stage 3** passed **42 / 42 (100%)** matching stdout and exit codes against the C++20 reference compiler.

| # | Test Case | Kind | Result |
| --- | --- | --- | --- |
| 1 | `arith_control` | compile-run | PASS |
| 2 | `variables_constants` | compile-run | PASS |
| 3 | `strings_unicode` | compile-run | PASS |
| 4 | `arrays_ops` | compile-run | PASS |
| 5 | `dicts_ops` | compile-run | PASS |
| 6 | `functions_nested` | compile-run | PASS |
| 7 | `closures_upvalues` | compile-run | PASS |
| 8 | `recursion_fib` | compile-run | PASS |
| 9 | `loops_break_continue` | compile-run | PASS |
| 10 | `short_circuit_logic` | compile-run | PASS |
| 11 | `null_coalesce_optchain` | compile-run | PASS |
| 12 | `collections_hof` | compile-run | PASS |
| 13 | `exceptions_try_catch` | compile-run | PASS |
| 14 | `exceptions_nested_rethrow` | compile-run | PASS |
| 15 | `structs_enums_match` | compile-run | PASS |
| 16 | `struct_methods` | compile-run | PASS |
| 17 | `interfaces_conformance` | compile-run | PASS |
| 18 | `pattern_match_guards` | compile-run | PASS |
| 19 | `destructuring_bindings` | compile-run | PASS |
| 20 | `default_params` | compile-run | PASS |
| 21 | `variadic_params` | compile-run | PASS |
| 22 | `generators_iterators` | compile-run | PASS |
| 23 | `async_await_basic` | compile-run | PASS |
| 24 | `std_modules_math_str_json` | compile-run | PASS |
| 25 | `std_modules_alias_selective` | compile-run | PASS |
| 26 | `type_annotations_check` | compile-run | PASS |
| 27 | `range_iteration` | compile-run | PASS |
| 28 | `compile_error_undef` | compile-reject | PASS |
| 29 | `compile_error_syntax` | compile-reject | PASS |
| 30 | `runtime_error_divzero` | runtime-error | PASS |
| 31 | `closures_three_level_upvalues` | compile-run | PASS |
| 32 | `nested_control_flow_loops` | compile-run | PASS |
| 33 | `exception_propagation_frames` | compile-run | PASS |
| 34 | `enum_equality_dict_keys` | compile-run | PASS |
| 35 | `optional_narrowing_is_as` | compile-run | PASS |
| 36 | `std_collections_json_roundtrip` | compile-run | PASS |
| 37 | `default_and_variadic_combined` | compile-run | PASS |
| 38 | `generator_take_dicts` | compile-run | PASS |
| 39 | `multi_module_imports` | compile-run | PASS |
| 40 | `compile_error_circular_deps` | compile-reject | PASS |
| 41 | `compile_error_const_reassign` | compile-reject | PASS |
| 42 | `compile_error_type_mismatch` | compile-reject | PASS |

## Phase 8.2 Parity Fix

- `selfhost/muzc/semantic.muz`: `types_compatible` previously returned `true` as its final fallback even for incompatible concrete primitive types (`int` vs `string`). Fixed by normalizing `str`/`string` and rejecting mismatches between concrete primitive type names (`int`, `float`, `string`, `bool`, `null`, `array`, `dict`, `tuple`, `range`, `fn`). This closed the `compile_error_type_mismatch` differential case (`41/42 → 42/42`).

## Known Language Boundaries (Both Compilers)

- Return type annotations use `->` (not `:`).
- `try/catch` does not include `finally`.
- String literals accept raw UTF-8 (no `\uXXXX` escape syntax in the C++ lexer).
- `else if` is used (no `elif` keyword).
