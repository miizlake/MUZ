# MUZ 0.9.1 Application Packaging Specification (`MUZAPP01`)

MUZ applications package compiled bytecode, resolved execution environment policies, resources, and optional native launchers into deterministic `.muzapp` archives (`formatVersion = 1`).

## Wire Format & Determinism

- Implemented in `src/muz/deploy.cpp` using pure C++20 serialization (no external `tar`/`unzip` subprocesses).
- Archive entries are canonically sorted by relative path prior to hashing and emission:
  - `app-manifest.json` — validated JSON metadata matching `AppPackageManifest`.
  - `app.mbc` — verified `MUZBC001` bytecode image.
  - `resources/<rel>` — optional asset files listed via `--resource` or `[package].resources` in `muz.toml`.
  - `<launcher>` — included only when `--portable` is passed and a native launcher is built for the host target.
- Creating `.muzapp` twice from identical inputs produces the exact same SHA-256 digest (`8a4563c7146aa3674a1ea2bdfe1c0921c9fc2b29efbabc882c3fef2373b56a66` verified for `portable_package` at `3,582` bytes / 3 files).

## Manifest Fields (`app-manifest.json`)

- `formatVersion`: integer (`1`)
- `name`, `version`, `description`, `entry`: validated package identity (`isValidPackageName`, `parseSemVer`)
- `targetPlatform`, `runtimeRequirement` (default `">=0.9.1"`), `buildProfile` (`"release"` | `"debug"`), `portable` (`bool`)
- `environment`: configured environment profile name
- `bytecodeFile`, `bytecodeSha256`, `launcherFile`, `launcherSha256`
- `permissions`: full `AppPackagePermissions` snapshot (`fsRoots`, `allowEnv`, `allowedEnvKeys`, `allowChdir`, `allowFfi`, `allowedFfiLibraries`, `sandboxStrict`, `maxMemoryBytes`, `maxSteps`, `maxCallDepth`, `maxFileBytes`)
- `fileHashes`: per-entry SHA-256 digests (`relPath -> 64-hex`)

## Security Validation Rules

- **Path Traversal Prevention**: Rejects absolute paths, Windows drive letters, `..` components, backslashes normalized to unsafe prefixes, and control/NUL bytes via `isSafeRelativeArchivePath`.
- **Duplicate Detection**: Rejects duplicate archive entry names during both creation and extraction.
- **Resource & File Caps**: Enforces default extraction bounds (`maxFiles = 512`, `maxTotalBytes = 64 MiB`).
- **SHA-256 Verification**: `muz package verify <file> [--sha256 <hex>]` recomputes every file hash plus the overall archive SHA-256 and fails non-zero on mismatch or corruption (`MUZAPP01` / `MUZPKG01` magic mismatch).
- **Zero Install/Run Scripts**: `.muzapp` never stores or executes package installation hooks.
