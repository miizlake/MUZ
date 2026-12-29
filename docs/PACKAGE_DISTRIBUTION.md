# MUZ 0.9.1 Package Distribution & Local Registry (`v1`)

MUZ preserves the deterministic `muz.toml` / `muz.lock` dependency workflow and extends local directory registry distribution (`MUZ_REGISTRY_PROTOCOL_VERSION = 1`).

## Commands

| Command | Purpose |
| --- | --- |
| `muz publish [--dry-run] [--registry <dir>] [--dir <proj>] [--format text\|json]` | Validates manifest, version, safe paths, and dependencies; packs `.muzpkg` SHA-256 archive and writes to `<registry>/packages/` + `<registry>/index.json` (unless `--dry-run`). |
| `muz registry info [--registry <dir>] [--format text\|json]` | Reports registry protocol version (`1`), mode (`local-directory`), path, and published package count. |
| `muz registry search [query] [--registry <dir>] [--format text\|json]` | Searches local `index.json` entries by name/description and outputs package versions + SHA-256 digests. |
| `muz install [--offline] [--registry <d>]` | Resolves transitive dependencies deterministically from local cache / local registry without executing package code. |

## Integrity, Policy & Protocol Design

- **No Fake Hosted Registry**: MUZ `0.9.1` implements real file-based local registry distribution (`local-directory` mode, protocol version `1`). No public hosted registry service is claimed or simulated; the JSON index schema is structured identically so an HTTP backend can adopt it directly later.
- **Duplicate Version Rejection**: Publishing `<name>@<version>` when that exact SemVer entry already exists in `index.json` is rejected (`test_phase9.cpp`: `phase9_local_registry_publish_search_and_duplicate_reject`).
- **Offline Integrity Verification**: Every cached/installed `.muzpkg` or `.muzapp` archive checks SHA-256 checksums before unpacking.
- **Workbench Integration**: `.muz-workbench/registry` stores workbench-published test packages via `/api/registry/info`, `/api/registry/search`, and `/api/registry/publish`.
