# MUZ 0.8.0 — Execution Environments

Execution environments are managed by `include/muz/env_manager.hpp` / `src/muz/env_manager.cpp` and exposed via `muz env [list|inspect|create|select|delete|run]` and Workbench `/api/envs*` + `/api/execute` routes.

## Preset Profiles

| Preset | Purpose |
| --- | --- |
| `development` | Interactive development with project-scoped filesystem roots and explicit env allowlist |
| `testing` | Reproducible test execution with `MUZ_TEST_FILTER` allowlist |
| `debugging` | Debugging session profile with module tracing and unlimited step headroom (`maxSteps: 0`) |
| `production` | Strict release policy (`sandboxStrict: true`, `allowEnv: false`, no host env inheritance) |
| `sandboxed` | Restricted resource limits (`16 MB` RAM, `2M` steps, `128` call depth, `1 MB` file cap, no `fsRoots`, `allowEnv: false`, `sandboxStrict: true`) |
| `selfhost-dev` | Extended limits (`256 MB` RAM, `512` call depth, `maxSteps: 0`) for compiling and bootstrapping `selfhost/muzc` |

## Enforced Policies

- `maxSteps`: VM instruction step cap
- `maxMemoryBytes`: VM heap and buffer allocation accounting limit
- `maxCallDepth`: Call stack recursion cap
- `maxFileBytes`: `std/fs` read/write cap
- `fsRoots`: Canonicalized authorized root prefixes (traversal outside root rejected)
- `allowEnv` / `allowedEnvKeys`: Host environment filtering and secret isolation
- `allowChdir` / `sandboxStrict`: Strict mode controls
- **Preset deletion protection (Phase 8.2)**: `deleteEnvironment` rejects deletion of built-in preset profiles (`isPreset == true`).
- **Workbench full-policy execution (Phase 8.2)**: `POST /api/execute` runs named environments through `muz env run` so all policy fields above are enforced end-to-end.
- **Process cancellation**: Workbench `POST /api/cancel` terminates active `build/muz` child processes with `SIGKILL` (`exitCode: 130`, `cancelled: true`).

## Security Boundary (Honest Disclosure)

MUZ execution environments enforce **application-level** policies inside the VM, standard library, and Node.js backend runner. They do **not** provide OS-level containerization, seccomp filters, Linux namespaces, or hypervisor isolation.
