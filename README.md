# MUZ 0.9.4

An independent general-purpose programming language implemented in C++20 with its own lexer, parser, AST, gradual type system, semantic analyzer, module system, bytecode compiler, stack VM, garbage collector, standard library, developer ecosystem, pure-MUZ self-hosted compiler, genuine WebAssembly MVP v1 (`.wasm`/WASI) backend, cross-platform build matrix, and self-hostable HTTP package registry (`muz-registry-http-v1`).

See:
- `docs/WINDOWS_X86_64_VERIFICATION_094.md` — MUZ 0.9.4 Windows x86-64 Wine 8.0 runtime verification report
- `docs/CROSS_PLATFORM_VERIFICATION_093.md` — MUZ 0.9.3 cross-platform, sanitizer, self-host & WASM verification report
- `docs/WEBASSEMBLY.md` — Genuine `.wasm` compilation, validation, isolated `node:wasi` execution & full-VM WASM investigation
- `docs/HOSTED_REGISTRY.md` — Self-hostable HTTP package registry (`registry-server/`)
- `docs/CROSS_PLATFORM_SUPPORT.md` — Honest cross-platform support & verification matrix

MUZ is an independent, general-purpose programming language implemented in portable C++20. It includes its own lexer, recursive-descent parser, AST, semantic analyzer, multi-file module loader/linker, bytecode compiler, stack-based virtual machine, standard library, CLI, C ABI embedding library (`libmuz.so` / `libmuz_core.a`), controlled FFI, `.muzapp` application packaging, pure-MUZ self-hosting compiler, and automated C++20 test suite.

## Building on Linux & Android Termux

### Using CMake (Recommended for Linux / Termux)

```bash
# Termux prerequisites (if not installed):
# pkg install clang cmake make

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

### Using Make

```bash
make -j4 all native
make test
```

The compiled executable is `build/muz`, and the C ABI libraries are `build/libmuz.so` and `build/libmuz_core.a`.

## CLI Usage

```bash
./build/muz --version
./build/muz --help
./build/muz examples/hello.muz
./build/muz run examples/fibonacci.muz
./build/muz check examples/errors_demo.muz
./build/muz run --bytecode examples/hello.muz
./build/muz run examples/modules_demo/main.muz
./build/muz run --fs-root examples/modules_demo examples/modules_demo/main.muz
./build/muz run --module-path lib --trace-modules app.muz -- arg1 arg2
./build/muz run --max-tasks 1024 --max-generator-depth 64 examples/phase6_async_tasks.muz
./build/muz new my_app --template multi
./build/muz test examples/phase7_testing_demo.muz
./build/muz fmt --check src/
./build/muz lint src/
./build/muz doc src/ --format md
./build/muz repl
./build/muz lsp
./build/muz platform
./build/muz targets
./build/muz build --dir examples/phase9/standalone_app --launcher --release
./build/muz package create --dir examples/phase9/portable_package --resource assets/greeting.txt
./build/muz native info
./build/muz embed example --lang c
```

### Exit Codes

- `0`: Success
- `1`: CLI usage or file I/O error
- `2`: Compile or module error (Lexical, Syntax, Semantic)
- `3`: Runtime error (VM)
- Or custom exit code passed to `env.exit(code)`

## Documentation

- [Language Specification](docs/LANGUAGE_SPEC.md)
- [Gradual Type System](docs/TYPES.md)
- [Pattern Matching & Parameters](docs/PATTERNS.md)
- [Ranges, Generators & Cooperative Async](docs/GENERATORS_ASYNC.md)
- [Module System](docs/MODULES.md)
- [Standard Library Reference](docs/STDLIB.md)
- [Compiler & VM Architecture](docs/ARCHITECTURE.md)
- [Package Manager & Scaffolding](docs/PACKAGE_MANAGER.md)
- [Registry Protocol](docs/REGISTRY_PROTOCOL.md)
- [Developer Tooling (Test/Debug/REPL/Doc/Fmt/Lint)](docs/TOOLING.md)
- [Language Server & Editors](docs/LSP_AND_EDITORS.md)
- [Self-Hosting Roadmap](docs/SELF_HOSTING.md)
- [Security Model](docs/SECURITY.md)

## Interactive Web Workbench (Optional)

This repository also includes a browser-based workbench (`server.ts` + `src/`) that compiles and executes `.muz` programs directly through the native `build/muz` C++20 binary.

```bash
npm install
npm run dev
```
