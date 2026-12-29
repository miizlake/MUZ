# MUZ 0.9.1 Versioning & Bytecode Compatibility Policy

## Central Compatibility Matrix (`include/muz/compat.hpp`)

| Component | Constant / Helper | MUZ `0.9.1` Value | Enforcement Behavior |
| --- | --- | --- | --- |
| Language Spec | `MUZ_LANGUAGE_VERSION` | `"0.9.1"` | Reported by `platform`, `selfhost`, C ABI, and Workbench |
| Compiler | `MUZ_COMPILER_VERSION` | `"0.9.1"` | Embedded in bytecode/build/package metadata |
| Runtime | `MUZ_RUNTIME_VERSION` | `"0.9.1"` | Checked against package `runtimeRequirement` constraints (`>=0.9.1`) |
| Bytecode Format | `BYTECODE_FORMAT_VERSION` | `1` (`MUZBC001`) | Checked during `BytecodeProgram::deserialize` and `checkBytecodeCompatibility` |
| App Package Format | `MUZ_APP_PACKAGE_FORMAT_VERSION` | `1` (`MUZAPP01`) | Checked during `.muzapp` inspection, verification, and extraction |
| Registry Protocol | `MUZ_REGISTRY_PROTOCOL_VERSION` | `1` (`muz-registry-v1`) | Checked when reading local registry indexes |
| C ABI | `MUZ_C_API_VERSION_*` | `"1.0.0"` | Queryable at runtime via `muz_c_api_version_*` |
| FFI Plugin ABI | `MUZ_FFI_INTERFACE_VERSION` | `1` | Passed to and validated by `muz_ffi_plugin_init(rt, expected_ffi_version)` |

## Compatibility Enforcement Rules

1. **No Silent Reinterpretation**: `BytecodeProgram::deserialize` and `checkBytecodeCompatibility` reject invalid magic headers (`!= MUZBC001`), unsupported format versions (`!= 1`), truncated buffers, invalid constant tags, or out-of-range jump targets/opcodes (`MUZ_ERR_BYTECODE` / `MUZ_ERR_VERSION`).
2. **Runtime SemVer Constraints**: `checkRuntimeRequirement()` parses package constraints via `SemVerConstraint` (`>=0.9.1`, `^0.9.1`, etc.) and fails cleanly with expected vs. actual version details if a host runtime is too old.
3. **Bootstrap Fixpoint Across `0.9.1`**: Pure-MUZ `muzc` emits identical canonical `MUZBC001 v1` output in Stage 2 and Stage 3 (`1,224,428` bytes, `sha256=c8647a73765e1410f7175df2a79ec9c923b29d3861351e1dd2eba47a606754b4`).

## Migration Policy for Future Versions

- Additive `1.x` changes (e.g., new optional JSON manifest fields or appended stdlib builtins) increment minor runtime/C-ABI versions while retaining `MUZBC001 v1` compatibility.
- Breaking bytecode opcode, operand layout, or value encoding changes must increment `BYTECODE_FORMAT_VERSION` (`v2`) and ship either an explicit converter or clear `MUZ_ERR_VERSION` rejection diagnostics—never silent misdecoding.
