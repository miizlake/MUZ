# MUZ 0.8.0 — Self-Hosting Compiler (`muzc`)

MUZ includes a genuine pure-MUZ self-hosted compiler located under `selfhost/muzc/` (8 files, 165,271 bytes total source).

## Architecture

| Module | Role |
| --- | --- |
| `selfhost/muzc/main.muz` | CLI driver (`muzc <input> [-o out.mbc] [-I dir] [--check] [--version] [--info] [--tokens] [--ast] [--bytecode]`) |
| `selfhost/muzc/lexer.muz` | Tokenizer (UTF-8 preservation, hex/bin/octal/scientific numbers, nested block comments, `private`, `...`) |
| `selfhost/muzc/parser.muz` | Recursive-descent parser (gradual types, structs, enums, interfaces, `match`, `try/catch`, `for..in`, array/tuple/dict destructuring, default & variadic params, default import aliases) |
| `selfhost/muzc/semantic.muz` | Semantic analyzer (hoisting, imports/exports, interface conformance, loop/fn/async checks, const reassignment, gradual & primitive type mismatch rejection, `std/*` module tracking) |
| `selfhost/muzc/modules.muz` | Module resolver (canonical paths, relative imports, `-I` search paths, `std/*` validation, cycle detection, topological ordering) |
| `selfhost/muzc/bytecode.muz` | Canonical `MUZBC001` v1 encoder (68 opcodes, builtins `0..43`, 14 `std/*` modules `44..182`, IEEE-754 double encoder, packed source locations, O(1) constant deduplication) |
| `selfhost/muzc/compiler.muz` | Multi-module bytecode compiler emitting validated `MUZBC001` instructions matching VM stack discipline |
| `selfhost/muzc/diagnostics.muz` | Diagnostic formatting engine |

## Independence Audit (Source + Compiled Bytecode)

`./build/muz selfhost independence` audits both:
1. All **8 `.muz` source files** under `selfhost/muzc/` (0 findings for `std/process`, `process.run`, `os.exec`, `build/muz`, `compileFile`, `BytecodeCompiler`, `MuzEngine`, `popen`).
2. The **compiled `MUZBC001` bytecode** (`build/selfhost/stage2.mbc`: **107 functions**, **41 unique `OpCode::LoadBuiltin` indices** resolved via `StdLib::builtins()`, 0 process/exec/spawn/system builtins).

Unique builtins referenced in `build/selfhost/stage2.mbc`:
`chr, contains, floor, has, join, keys, len, ord, pop, print, push, replace, slice, split, std/env.args, std/env.chdir, std/env.cwd, std/env.exe, std/env.exit, std/env.get, std/env.has, std/env.platform, std/fs.append_text, std/fs.copy, std/fs.exists, std/fs.info, std/fs.list_dir, std/fs.mkdir, std/fs.move, std/fs.read_bytes, std/fs.read_text, std/fs.remove, std/fs.resolve, std/fs.rmdir, std/fs.write_bytes, std/fs.write_text, to_float, to_int, to_str, trim, type`.

*(Note: `import "std/fs" as fs` and `import "std/env" as env` emit `LoadBuiltin` instructions to populate the virtual module namespace dictionaries at module initialization; `muzc` itself only calls `std/fs` read/write/exists/resolve and `std/env` args/exit.)*

### Remaining Native Dependencies

- **MUZ Bytecode VM** (`src/muz/vm.cpp`) executes compiled `MUZBC001` bytecode.
- **`std/fs`**: `read_text`, `write_bytes`, `exists`, `resolve`.
- **`std/env`**: `args`, `exit`.
- **Global builtins**: `len`, `push`, `pop`, `slice`, `floor`, `to_int`, `to_str`, `type`, `has`, `keys`, `contains`, `print`, etc.

## CLI Commands

```bash
./build/muz selfhost info
./build/muz selfhost independence
./build/muz selfhost build
./build/muz selfhost bootstrap
./build/muz selfhost test --stage stage2
./build/muz selfhost test --stage stage3
./build/muz selfhost compile input.muz -o output.mbc --stage stage2
```
