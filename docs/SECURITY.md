# MUZ 0.5.0 Security Model

- **Filesystem sandboxing**: `std/fs` denies all access by default (`fsRoots` empty). `allowChdir` is `false` by default.
- **Package manager safeguards**: Strict package name validation, archive entry path confinement (blocks `..`, absolute paths, backslashes, symlinks, duplicates), bounded archive file counts (`1024`) and unpacked bytes (`32 MiB`), SHA-256 integrity checks, and **zero** arbitrary install script execution.
- **Registry credential handling**: Tokens are read only from `MUZ_REGISTRY_TOKEN` environment variables; inline credentials in `muz.toml` are rejected.
- **Static tooling isolation**: `muz lsp`, `muz lint`, `muz fmt`, and `muz doc` never execute user programs.
- **HTML escaping**: `muz doc --format html` escapes all source-derived text before emitting HTML.
- **Workbench isolation**: Express routes invoke `build/muz` with argument arrays (no shell interpolation), bounded timeouts, output caps, validated names, and ephemeral temp directories cleaned up after each request.
