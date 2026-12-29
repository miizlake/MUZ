# MUZ 0.5.0 Compiler & VM Architecture

## Compilation & Execution Pipeline

```
.muz entry file (+ transitive dependencies)
   │
   ▼
ModuleLoader (include/muz/module.hpp, src/muz/module.cpp)
   │  Virtual std/* lookup, canonical path sandboxing, DAG discovery, cycle detection
   ▼
Lexer (include/muz/lexer.hpp, src/muz/lexer.cpp)
   │  Tokens with SourceLocation (file, line, column)
   ▼
Parser (include/muz/parser.hpp, src/muz/parser.cpp)
   │  AST (Program / Stmt / Expr) with panic-mode recovery & import/export/private
   ▼
SemanticAnalyzer (include/muz/semantic.hpp, src/muz/semantic.cpp)
   │  Lexical scoping, export visibility, cross-module member & arity checks, slot offsets
   ▼
BytecodeCompiler (include/muz/compiler.hpp, src/muz/compiler.cpp)
   │  Topological post-order linking into a single BytecodeProgram + module init guards
   ▼
VirtualMachine (include/muz/vm.hpp, src/muz/vm.cpp)
   │  Stack-based VM, RuntimeState policy, GC, StdLib & std/* native dispatch
   ▼
Output & Exit Code (0 = ok, 1 = CLI/IO error, 2 = compile error, 3 = runtime error, or env.exit code)
```

## Module Map

- `common.hpp/.cpp`: Version metadata (`0.4.0`), `SourceLocation`, `Diagnostic`, `DiagnosticEngine`.
- `runtime_env.hpp`: `RuntimePolicy` (module roots/paths/limits, `fsRoots`, `maxFileBytes`, `maxTasks = 1024`, `maxGeneratorDepth = 64`, JSON/regex limits, `allowEnv`, `allowChdir`, `scriptArgs`) and per-VM `RuntimeState` (`mt19937_64` RNG, clean exit flags).
- `types.hpp/.cpp`: Gradual type representation (`int`, `float`, `string`, `bool`, `null`, `void`, `any`, `unknown`, `array<T>`, `dict<K, V>`, tuples, `fn(...) -> R`, optionals `T?`, `range`, `generator<T>`, `task<T>`, structs, enums, interfaces), compatibility rules, and formatting.
- `token.hpp/.cpp`: `TokenType` enum (including Phase 6 keywords/punctuators) and `Token`.
- `lexer.hpp/.cpp`: Character scanner for literals, keywords, operators, comments, and escapes.
- `ast.hpp/.cpp`: AST nodes (including `ImportStmt`, `ExportListStmt`, `StructDecl`, `EnumDecl`, `InterfaceDecl`, `MatchExpr`, patterns, `YieldExpr`, `AwaitExpr`, `RangeExpr`, `TupleExpr`, destructuring) and depth-bounded AST dumper (`kDefaultMaxAstDumpDepth = 256`).
- `parser.hpp/.cpp`: Recursive-descent parser with operator precedence, recovery, contextual member keywords after `.`/`?.`, module statements, Phase 6 constructs, and recursion limit (`kDefaultMaxRecursionDepth = 128`).
- `semantic.hpp/.cpp`: Lexical `SymbolTable`, 2-pass nominal predeclaration, gradual type checking (`any` vs `unknown`), explicit + structural interfaces, `match` exhaustiveness/unreachable/duplicate diagnostics, generator/async checks, cross-module exports, upvalue resolution, and recursion limit (`kDefaultMaxRecursionDepth = 256`).
- `module.hpp/.cpp`: `ModuleLoader` handling virtual `std/*` resolution, relative/search-path `.muz` and `index.muz` lookup, canonical root containment, caching, cycle detection, cross-module nominal type IDs, and topological linking.
- `utf8.hpp/.cpp`: RFC 3629 UTF-8 codepoint decoding, indexing, slicing, reversal, validation, and encoding helpers.
- `value.hpp/.cpp`: Tagged `Value` variant (including `Tuple`, `Struct`, `EnumValue`, `BoundMethod`, `Range`, `Generator`, `Task`, `Unset`), insertion-ordered `DictData`, `ClosureData`, `UpvalueData`, escaped container inspection, and cycle-safe iterative formatting/equality.
- `json.hpp/.cpp`: Native RFC 8259 JSON parser and serializer with UTF-16 surrogate pairs, cycle detection, and configurable nesting/size limits.
- `bytecode.hpp/.cpp`: Compact bytecode instruction set (opcodes 0..44 preserved + 24 Phase 6 opcodes), `RuntimeTypeDesc`, `StructMeta`/`EnumMeta`/`InterfaceMeta`, `ModuleMeta`, jump patching, bounds-checked disassembler, and `validateBytecode()`.
- `compiler.hpp/.cpp`: Visitor-based bytecode generator supporting `compile()` and `compileLinked()` with module init guards, nominal type registration, pattern compilation, default-arg prologues, and `CheckType`/generator/async emissions.
- `stdlib.hpp/.cpp`: 44 global built-ins and unified `StdLibRegistry` index table with optional generator/task native callbacks.
- `stdlib_ext.cpp`: Implementation of all 13 virtual `std/*` modules (`std/fs`, `std/json`, `std/env`, `std/math`, `std/collections`, `std/random`, `std/time`, `std/str`, `std/regex`, `std/data`, `std/types`, `std/iter`, `std/task`).
- `vm.hpp/.cpp`: Stack-based VM with bytecode validation, call/generator/native depth limits, task limit, unified cycle-collecting GC for all 8 heap object types, cooperative single-threaded FIFO task scheduler, memory limit accounting, runtime stack traces, exception unwinding, `RuntimeState`, and clean `env.exit()`.
- `engine.hpp/.cpp`: High-level `MuzEngine` orchestrating `check`, `compile`, `run`, `checkFile`, `compileFile`, and `runFile` with `RuntimePolicy` and `std::bad_alloc` safety.
- `main.cpp`: Portable CLI (`muz`) with module search paths, filesystem sandbox flags, `--max-tasks`, `--max-generator-depth`, and all Phase 7 ecosystem subcommands (`new`, `init`, `add`, `remove`, `update`, `install`, `publish`, `search`, `list`, `info`, `test`, `debug`, `repl`, `doc`, `fmt`, `lint`, `lsp`).
- `semver.hpp/.cpp`: Portable SemVer 2.0.0 parser/comparator, constraint matcher, and FIPS 180-4 SHA-256 hashing.
- `pkg.hpp/.cpp`: `muz.toml` manifest & `muz.lock` lockfile handling, safe `muzpkg-v1` archive packing/unpacking, local `muz-registry-v1` test registry, backtracking dependency resolver, offline cache installs, and project scaffolding.
- `debugger.hpp/.cpp`: Optional zero-overhead VM debugger with breakpoints, conditional expressions, stepping, stack/locals/globals/generator/task inspection, and interactive CLI.
- `repl.hpp/.cpp`: Real compiler+VM-backed interactive REPL with multiline buffering, persistence, error rollback, and inspection commands.
- `devtools.hpp/.cpp`: AST/token-powered doc generator (Markdown & HTML-escaped HTML), token-verified code formatter, gradual-type-aware linter with suppressions & JSON output, and native `std/test` runner.
- `lsp.hpp/.cpp`: JSON-RPC 2.0 Language Server over stdio (`Content-Length` framed) reusing static compiler tooling without executing user code.
