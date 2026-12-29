# MUZ Module System (0.5.0)

MUZ 0.5.0 builds on the multi-file module system integrated into the existing pipeline (`Lexer → Parser → AST → SemanticAnalyzer → BytecodeCompiler → VirtualMachine`), supporting cross-module export/import of `struct`, `enum`, and `interface` declarations as well as `muz_modules/` package dependencies.

## 1. Syntax

### Importing an entire module (namespace alias)
```muz
import "./math_utils" as mu
import "std/json" as json

say(mu.double(21))
let obj = json.parse("{\"ok\": true}")
```

### Selective imports & aliases
```muz
import { add, sub as minus } from "./math_utils"
import { PI, sin } from "std/math"

say(add(1, 2))
say(minus(5, 3))
say(sin(PI / 2))
```

### Exporting declarations
```muz
export const VERSION = "0.3.0"
export let count = 0
export fn increment() {
    count += 1
    return count
}
```

### Export lists
```muz
let state = 1
const TAG = "demo"
fn get_state() { return state }
export { state, TAG, get_state }
```

### Private declarations
```muz
private const SECRET = "internal"
private fn helper(x) { return x * 2 }
export fn public_api(x) { return helper(x) }
```

## 2. Rules & Semantics

- `import`, `export`, `export { ... }`, and `private` are only valid at module top level.
- Module namespace aliases (`mu`) and selective imports (`add`) are read-only bindings; reassigning an imported symbol or mutating a module namespace (`mu.x = 1`) is a semantic error.
- Attempting to import or access a `private` member produces a compile-time diagnostic.
- Exporting a `private` symbol via `export { ... }` is a compile-time error.
- Arity mismatches on calls to imported functions (both selective and qualified `alias.fn(...)`) are checked at compile time.
- Exported `let` variables remain live and shared across all importers. Writes to an exported `let` inside its owning module automatically synchronize the module's namespace dictionary.
- Closures and exceptions (`try`/`catch`/`throw`) work seamlessly across module boundaries.
- `struct`, `enum`, and `interface` declarations may be exported and imported with consistent cross-module nominal type IDs and compile-time/runtime interface conformance checking.

## 3. Resolution & Security

1. Virtual built-in standard-library modules (`std/fs`, `std/json`, `std/env`, `std/math`, `std/collections`, `std/random`, `std/time`, `std/str`, `std/regex`, `std/data`, `std/types`, `std/iter`, `std/task`) are checked first.
2. Relative imports (`./foo`, `../bar/baz`) resolve relative to the importing module's directory.
3. Non-relative imports search authorized project roots and configured `--module-path` / `-I` directories in order.
4. For paths without `.muz`, resolution checks `<path>.muz` and then `<path>/index.muz`.
5. Canonical filesystem path containment ensures imports cannot escape authorized project roots. Absolute import paths, null bytes, control characters, directory targets, and parent traversal outside authorized roots are rejected.
6. Resource limits apply to module loading: `maxModuleBytes` (default 4 MiB), `maxModules` (default 256), `maxImportDepth` (default 64).

## 4. Caching, Ordering, and Cycles

- Module identity is the canonical absolute path (or virtual `std/*` name).
- Dependencies are discovered into a DAG, compiled in topological post-order, and linked into a single `BytecodeProgram` with disjoint global slots and function indices.
- Each module is wrapped with an initialization state guard (`0 = uninitialized`, `1 = initializing`, `2 = initialized`, `3 = failed`), guaranteeing exactly-once initialization and safe failure propagation (failed modules clear their namespace to `null` and rethrow).
- Circular dependencies are rejected at compile time with the full cycle chain (e.g., `a.muz -> b.muz -> a.muz`).
- Diagnostics and stack traces preserve the originating module's filename, line, and column.
