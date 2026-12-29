# MUZ 0.8.0 — Workbench

The browser-based MUZ Workbench (`src/App.tsx`, `src/EcosystemPanel.tsx`, `src/SelfHostEnvPanel.tsx`) communicates with the real `build/muz` and `build/muz_tests` binaries through Express routes in `server.ts`.

## Tabs

- **Workbench**: Source editor, example loader, stdin input, active environment selector (`env:<name>`), live syntax/type check, execution cancellation (`POST /api/cancel`), and cached compiler inspection (`Tokens`, `AST`, `Bytecode`).
- **Tools**: Formatter (`/api/fmt`), linter (`/api/lint`), doc generator (`/api/doc`), REPL (`/api/repl`), debugger (`/api/debug`), project scaffold (`/api/project/create`) with `Open in Editor`, and LSP symbol query (`/api/lsp/symbols`). Updated header to `MUZ 0.8.0 Developer Ecosystem` with consistent `try/catch` error banners.
- **Self-Hosting**: Live `muzc` status and source+bytecode independence audit (`/api/selfhost/info`, `/api/selfhost/independence`), Stage 1 build (`/api/selfhost/build`), full Stage 1→2→3 bootstrap with real SHA-256 fixpoint verification (`/api/selfhost/bootstrap`), and differential suite runner (`/api/selfhost/test`).
- **Environments**: List/select/inspect/create/delete execution environments (`/api/envs*`) and bytecode build pipeline (`/api/build`).
- **Language Spec**: Version-synced MUZ reference.
- **Test Suite**: Runs `build/muz_tests` (`/api/tests`) and parses live PASS/FAIL results (125/125 passing).

## Phase 8.2 Backend Hardening

- `POST /api/execute` now routes named-environment execution (`mode === 'run'`, `inspect === 'none'`) through `muz env run --dir <tempDir> --env <envName>` with the project's `.muz.envs.json`, enforcing full VM policies (`sandboxStrict`, `allowEnv`, `fsRoots`, `maxMemoryBytes`, `maxSteps`, `maxCallDepth`, `maxFileBytes`) rather than only `maxSteps`.
- `POST /api/cancel` tracks cancelled `runId`s in a `cancelledRuns` `Set` and returns deterministic `cancelled: true` / `exitCode: 130` on `SIGKILL` termination.
- All live API routes were smoke-tested against `http://127.0.0.1:3000/api/*` (25/25 verified including `/api/execute` sandbox denials, `/api/cancel`, `/api/selfhost/*` bytecode audit, `/api/envs/*` preset delete protection, `/api/build`, and `/api/tests`).

## Version Sync

The Workbench header reads the live version from `/api/health` (backed by `build/muz --version`, currently `0.8.0`). `package.json`, `index.html`, `CMakeLists.txt`, `include/muz/common.hpp`, `src/EcosystemPanel.tsx`, and `selfhost/muzc/main.muz` are all aligned to `0.8.0`.
