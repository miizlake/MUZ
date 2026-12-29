# MUZ 0.9.1 FFI Security Model & Trust Boundaries

MUZ enforces strict policy controls at both the VM and application layers (`include/muz/runtime_env.hpp`, `include/muz/ffi.hpp`, `src/muz/ffi.cpp`).

## Security Controls Implemented

1. **Default-Deny FFI**:
   - `RuntimePolicy::allowFfi` defaults to `false` across all preset execution environments (`development`, `testing`, `debugging`, `production`, `sandboxed`, `selfhost-dev`) and `.muzapp` archives.
   - `std/ffi` functions (`ffi.version()`, `ffi.is_allowed()`, `ffi.has(name)`, `ffi.list()`, `ffi.call(name, ...)`, `ffi.load(path)`) always enforce runtime policy before touching native callbacks or libraries.
   - If `allowFfi == false` or `sandboxStrict == true`, `ffi.call` and `ffi.load` fail immediately with an explicit policy error (`MUZ_ERR_POLICY`).
2. **Canonical Allowlist for Dynamic Plugins**:
   - `muz_runtime_load_ffi_library` and `ffi.load` refuse loading any shared library unless its canonicalized path matches an entry configured via `muz_runtime_allow_ffi_library` / `policy.allowedFfiLibraries`.
   - Non-existent paths, empty paths, and non-allowlisted paths are rejected before `dlopen` / `LoadLibraryA`.
3. **Versioned Plugin Handshake**:
   - Every dynamic plugin must export `int muz_ffi_plugin_init(muz_runtime_t* runtime, uint32_t expected_ffi_version)`.
   - `loadPluginLibrary` verifies `expected_ffi_version` (`1`) and rejects non-zero init return values.
4. **Argument & Return Type Validation**:
   - `FfiRegistry::invoke` enforces declared arity (`paramTypes`, `variadicAllowed`) and `FfiType` checks (`Any`, `Null`, `Bool`, `Int`, `Float`, `Number`, `String`) on both arguments and the native callback return value.
5. **Per-Runtime Isolation**:
   - Each `muz_runtime_t` owns an isolated `FfiRegistry` and `RuntimePolicy`. Registering a native function or loading a plugin on `rt1` never exposes it to `rt2`.

## Trust Boundary Distinction (Honest Scope)

| Boundary Layer | What MUZ Enforces | What MUZ Does **Not** Provide |
| --- | --- | --- |
| **VM Level** | `maxSteps`, `maxMemoryBytes`, `maxCallDepth`, validated `MUZBC001` opcodes, external cancellation flag | Preemptive hardware interrupts inside long native C callbacks |
| **Application Level** | Default-deny FS roots (`fsRoots`), canonical path-traversal checks, `allowEnv` / `allowedEnvKeys`, `allowFfi` + library allowlist, SHA-256 package verification | Protection against already-loaded arbitrary native code |
| **OS-Kernel Level** | Not automatically applied by MUZ | Loaded native FFI plugins run **in-process** with the host process's OS privileges; MUZ does **not** apply `seccomp`, Linux namespaces, or containers unless configured externally |

Always apply OS-level confinement (containers, unprivileged users, `seccomp` profiles) when running untrusted native FFI libraries in production.
