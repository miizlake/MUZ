# MUZ Registry Protocol (`muz-registry-v1`)

> **Honest status note**: MUZ 0.5.0 does **not** operate a public hosted registry. `muz publish`, `muz search`, `muz info`, and registry installs require an explicit configured local directory registry (`--registry <dir>` or `[registry].path` in `muz.toml`).

## Directory Layout
```text
<registry>/
  index.json
  packages/
    <name>/
      <version>.json
      <name>-<version>.muzpkg
```

## Archive Format (`muzpkg-v1`)
Pure JSON envelope containing `format`, `name`, `version`, and `files[]` with `{ path, sha256, content_b64 }`. Pure C++20 packing/unpacking — zero external `tar`/`unzip` calls and zero install script execution.

Every archive entry is strictly validated for:
- Safe relative path (no leading `/`, `..`, backslashes, drive letters, null bytes, or duplicates)
- Bounded file count (`<= 1024`) and total unpacked bytes (`<= 32 MiB`)
- Whole-archive and per-file SHA-256 verification

## Authentication Architecture
Credentials are never stored in `muz.toml` or `muz.lock`. Clients read tokens from `MUZ_REGISTRY_TOKEN` in the process environment so a future HTTPS hosted registry can accept `Authorization: Bearer <token>`.
