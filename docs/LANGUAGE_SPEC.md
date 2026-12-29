# MUZ 0.5.0 Language Specification

MUZ is an independent, general-purpose programming language implemented in C++20 with its own lexer, recursive-descent parser, AST, semantic analyzer, module loader/linker, bytecode compiler, stack-based virtual machine, cycle-collecting garbage collector, standard library, and Phase 7 developer ecosystem.

> **Status note**: Multi-file modules, 14 built-in `std/*` modules (including `std/test`), gradual typing, structs/enums/interfaces, pattern matching, generators, cooperative single-threaded `async`/`await`/`Task`, package manager, local test registry, debugger, REPL, doc generator, formatter, linter, and JSON-RPC LSP server are implemented. See [docs/PACKAGE_MANAGER.md](PACKAGE_MANAGER.md), [docs/TOOLING.md](TOOLING.md), and [docs/LSP_AND_EDITORS.md](LSP_AND_EDITORS.md).

## 1. Source Files & Comments

- File extension: `.muz` (source files are UTF-8 text; directory paths are rejected by the CLI)
- Line comments: `// comment to end of line`
- Block comments: `/* multi-line comment */`
- Semicolons `;` are optional between statements and required only inside C-style `for (init; cond; step)` headers.

## 2. Types & Literals

| Type | Examples | Notes |
| --- | --- | --- |
| `int` | `0`, `42`, `-7`, `-9223372036854775808` | 64-bit signed integer (`int64_t`); checked overflow/div/mod/negation |
| `float` | `3.14`, `0.5`, `1e5`, `1.5e-3`, `2E+10` | IEEE 754 double-precision float with scientific notation; subnormals allowed, overflow to `inf` rejected |
| `string` | `"Hello"`, `"Line\n"`, `"café🚀"` | UTF-8-aware string; escapes `\n`, `\t`, `\r`, `\"`, `\\`, `\0` |
| `bool` | `true`, `false` | Boolean truth values |
| `null` | `null` | Empty/unit value |
| `array` | `[1, "two", true,]` | Mutable, dynamically sized, 0-indexed; trailing commas allowed |
| `dict` | `{}`, `{ name: "Muiz", "score": 10, }` | Mutable insertion-ordered hash map/object; trailing commas allowed |
| `function` | `fn add(a, b) { ... }`, `fn(x) { return x + 1 }` | First-class user-defined functions, closures, and built-in callables |

### Integer & Float Literals

- The minimum 64-bit signed integer literal `-9223372036854775808` is folded directly by the parser. An unnegated `9223372036854775808` or any larger integer literal is rejected as out of 64-bit range.
- Scientific notation supports `e`/`E` with an optional `+`/`-` sign and requires at least one exponent digit (e.g., `1e5`, `3.14E-10`, `0e0`). Invalid exponents such as `1e`, `1e+`, or `1e2abc` are lexical errors.

### Truthiness

- Falsy values: `false`, `null`, `0`, `0.0`, `""`, `[]` (empty array), and `{}` (empty dictionary).
- All other values are truthy.

### Container Inspection & String Escaping

- Printing or converting a bare `string` via `say(s)` or `to_str(s)` outputs the raw string without quotes or escaping.
- When strings appear inside arrays or dictionaries (including dictionary keys) or via `Value::inspect()`, they are wrapped in double quotes with `"`, `\`, `\n`, `\t`, `\r`, `\0`, and ASCII control bytes (`< 0x20` or `0x7F`, formatted as `\xHH`) escaped. Valid UTF-8 multibyte sequences are preserved verbatim.
- Cyclic arrays and dictionaries format safely using `[...]` / `{...}` without infinite recursion.

## 3. Variables & Constants

```muz
let count = 0       // mutable variable
let uninitialized   // defaults to null
const PI = 3.14159  // immutable constant (must be initialized)
count = count + 1
count += 4
```

Variables follow lexical block scoping. Top-level declarations live in global scope; variables declared inside `{ ... }`, `for`, `catch`, or `fn` live in local scope.

## 4. Operators & Precedence

From lowest to highest precedence:
1. Assignment: `=`, `+=`, `-=`, `*=`, `/=` (also valid on array elements `arr[i]`, dict entries `dict[k]`, and properties `obj.key`)
2. Logical OR (short-circuit): `||`
3. Logical AND (short-circuit): `&&`
4. Equality: `==`, `!=`
5. Comparison: `<`, `<=`, `>`, `>=`
6. Additive / String concatenation: `+`, `-` (`+` converts non-strings via `to_str` if either operand is a `string`)
7. Multiplicative: `*`, `/`, `%`
8. Unary: `-`, `!`
9. Postfix: `callee(args...)`, `target[index]`, `target.property` (`(` and `[` must start on the same line as the target expression)
10. Primary: literals, identifiers, `(expr)`, `[elem, ...]`, `{ key: val, ... }`, `fn(params...) { ... }`

### Numeric Semantics

- Integer `+`, `-`, `*`, division `INT64_MIN / -1`, modulo `INT64_MIN % -1`, and negation `-INT64_MIN` are checked and raise catchable runtime errors on overflow.
- Equality (`==`, `!=`) and ordering (`<`, `<=`, `>`, `>=`) between `int` and `float` are mathematically exact across the full `int64_t` range (for example, `9007199254740993 != 9007199254740992.0` and `0 == -0.0`).
- `NaN` is unordered: `NaN == NaN` is `false`, `NaN != NaN` is `true`, and all `<`, `<=`, `>`, `>=` comparisons with `NaN` return `false`.
- Array and dictionary equality are structural and cycle-safe; dictionary equality is order-independent.

## 5. Control Flow

### Conditionals
```muz
if score >= 90 {
    say("A")
} else if score >= 80 {
    say("B")
} else {
    say("C")
}
```

### Loops
```muz
while x < 10 {
    x += 1
}

for (let i = 0; i < 5; i += 1) {
    if i == 2 { continue }
    if i == 4 { break }
    say(i)
}

for item in ["alpha", "beta", "gamma"] {
    say(item)
}

for ch in "café" {
    say(ch)
}

for key in { a: 1, b: 2 } {
    say(key)
}
```

`for ... in` iterates over array elements, UTF-8 codepoints of a string, or insertion-ordered keys of a dictionary.

## 6. Functions & Closures

```muz
fn factorial(n) {
    if n <= 1 {
        return 1
    }
    return n * factorial(n - 1)
}

fn make_counter(start) {
    let count = start
    return {
        inc: fn() { count += 1; return count },
        get: fn() { return count }
    }
}
```

- Top-level functions may be mutually recursive and called before their declaration line.
- Nested named functions (`fn inner() { ... }`) and anonymous function expressions (`fn(a, b) { ... }`) capture enclosing local variables as shared mutable upvalues.
- Loop iteration variables declared by `for x in ...` and `for (let i = 0; ...)` receive a fresh binding per iteration when captured by closures; reusing an outer variable in `for (i = 0; ...)` continues to share that outer binding.
- Reassigning a captured `const` variable is rejected during semantic analysis.
- `return`, `break`, and `continue` contexts are scoped per function body.
- Omitting an expression after `return` (or falling off the end of a function) returns `null`.

## 7. Dictionaries & Objects

```muz
let user = { name: "Muiz", age: 18, 1: "one", true: "yes" }
user.age += 2
user.city = "Kano"
say(user.name, user["age"], user[1.0])
```

- Identifier keys in object literals (`{ name: "Muiz" }`) are stored as string keys; string, numeric, boolean, and `null` expressions may be used as keys.
- Allowed runtime key types: `string`, `int`, `float` (excluding `NaN`), `bool`, and `null`. `NaN`, arrays, dictionaries, and functions are rejected as keys.
- Numeric keys are canonicalized to match `==` semantics (`1` and `1.0` refer to the same key, `0` and `-0.0` refer to the same key, while `9007199254740993` and `9007199254740992.0` remain distinct).
- Iteration via `for k in dict`, `keys(dict)`, `values(dict)`, and `entries(dict)` preserves insertion order.

## 8. Exception Handling

```muz
try {
    throw { code: 404, msg: "not found" }
} catch err {
    say(err.code, err.msg)
}

try {
    let x = 10 / 0
} catch (e) {
    say(e)
}

try {
    assert(false, "failed")
} catch {
    say("caught without binding")
}
```

- `catch` accepts an optional binding name with or without parentheses (`catch err`, `catch (err)`, or bare `catch`). The binding is scoped to the `catch` block.
- Any runtime value may be thrown with `throw expr`.
- Ordinary runtime errors (division/modulo by zero, integer overflow, missing dict key, out-of-bounds index, type errors, failed `assert`, etc.) are catchable as string messages.
- Safety limits (step limit, VM call depth limit, higher-order callback depth limit, memory allocation limit, bytecode validation failure, and `std::bad_alloc`) are **fatal** and cannot be intercepted by `try`/`catch`.
- `break`, `continue`, and `return` inside `try` unwind active exception handlers cleanly.

## 9. UTF-8 Strings

- Strings store UTF-8 bytes and expose codepoint-aware behavior in `len(s)`, indexing `s[i]`, `for ch in s`, `slice(s, start, end?)`, `reverse(s)`, and `split(s, "")`.
- Byte/codepoint inspection helpers: `byte_len(s)`, `ord(s)`, `chr(codepoint)`, `is_valid_utf8(s)`.

## 10. Built-in & Standard Library Functions (44)

- **I/O**: `say(...)`, `print(...)`, `ask(prompt?)`
- **Types**: `type(v)`, `to_int(v)`, `to_float(v)`, `to_str(v)`, `to_bool(v)`
- **Collections & Strings**: `len(x)`, `push(arr, val)`, `pop(arr)`, `slice(x, start, end?)`, `contains(x, item)`, `join(arr, sep?)`, `split(str, sep?)`, `reverse(x)`, `range(start, end?, step?)`, `upper(s)`, `lower(s)`, `trim(s)`, `replace(s, old, new)`
- **UTF-8**: `byte_len(s)`, `ord(s)`, `chr(codepoint)`, `is_valid_utf8(s)`
- **Dictionaries**: `has(dict, key)`, `get(dict, key, default?)`, `remove(dict, key)`, `keys(dict)`, `values(dict)`, `entries(dict)`
- **Higher-Order**: `map(arr, fn)`, `filter(arr, fn)`, `reduce(arr, fn, initial?)`
  - For user-defined functions/closures, an optional index argument is passed when the callback arity accepts it (`fn(val, idx)` for `map`/`filter`, `fn(acc, val, idx)` for `reduce`).
  - For native built-in callbacks, only the element (or accumulator and element) arguments are passed—no extra index argument is injected.
- **Math**: `abs(x)`, `min(a, ...)`, `max(a, ...)`, `floor(x)`, `ceil(x)`, `round(x)`, `sqrt(x)`, `pow(a, b)`
- **System & Diagnostics**: `clock()`, `assert(cond, msg?)`

## 11. Runtime Safety, Diagnostics & CLI

### Compiler & VM Safety Limits

- **Parser recursion limit**: 128 nested constructs (blocks, parentheses, unary chains, `else if` chains, chained assignments).
- **AST inspection (`dump`) limit**: 256 (`kDefaultMaxAstDumpDepth`, configurable via `maxDepth` parameter on `Program::dump` / `Stmt::dump` / `Expr::dump`); emits a truncation indicator line when exceeded.
- **Semantic analyzer recursion limit**: 256.
- **Bytecode compiler recursion limit**: 256.
- **VM function call depth limit**: 256 (configurable via `--max-call-depth <N>` or `VirtualMachine::setMaxCallDepth`).
- **VM generator recursion depth limit**: 64 (configurable via `--max-generator-depth <N>` or `RuntimePolicy::maxGeneratorDepth`).
- **VM cooperative task limit**: 1024 (configurable via `--max-tasks <N>` or `RuntimePolicy::maxTasks`).
- **Higher-order callback depth limit**: 64 nested native-to-MUZ callback invocations (protects the native C++ stack from recursive `map`/`filter`/`reduce`).
- **VM memory limit**: 64 MiB (`67108864` bytes; configurable via `--max-memory <N>` or `VirtualMachine::setMaxMemoryBytes`; `0` = unlimited). Accounts for stack, globals, call frames/locals, tracked arrays/dicts/closures/tuples/structs/bound methods/generators/tasks, dictionary keys, open upvalues, and pinned higher-order snapshots.
- **VM step limit**: unlimited by default (configurable via `--max-steps <N>` or `VirtualMachine::setMaxSteps`).
- **Garbage collection**: automatic mark-and-sweep cycle collector reclaiming unreachable arrays, dictionaries, closures, tuples, structs, bound methods, generators, and tasks while preserving shared upvalues referenced by live closures and suspended generators.
- **Bytecode validation**: `execute()` validates opcodes, operand lengths, constant/local/global/builtin/upvalue slot bounds, closure metadata, and instruction-aligned jump/`PushTry` targets before execution.
- **Out-of-memory handling**: `std::bad_alloc` during compilation, VM execution, or CLI execution is caught cleanly without crashing (CLI exit code `3`).

### Runtime Stack Traces

- Uncaught runtime errors and exceptions include a formatted stack trace (top-to-bottom frames with function name and `file:line:col`).
- Traces deeper than 64 frames are truncated to the top 32 and bottom 16 frames with `... (N frame(s) omitted) ...`.
- When source snippets are enabled, the snippet appears before the stack trace.

### CLI Usage & Options

```text
muz <file.muz>              Compile and run a MUZ program
muz run [options] <file>    Compile and run a MUZ program
muz check [options] <file>  Check syntax and semantics without running
muz --version               Print version information
muz --help                  Print this help message
```

Options:
- `--tokens`: Print lexer tokens
- `--ast`: Print abstract syntax tree
- `--bytecode`: Print compiled bytecode disassembly
- `--max-steps <N>`: Limit VM instruction steps (`0` = unlimited)
- `--max-call-depth <N>`: Limit nested function call depth (default: `256`)
- `--max-tasks <N>`: Limit live cooperative async tasks (default: `1024`)
- `--max-generator-depth <N>`: Limit nested generator recursion depth (default: `64`)
- `--max-memory <N>`: Limit VM heap/stack bytes (`0` = unlimited, default: `67108864`)
- `--no-snippets`: Omit source snippets in error diagnostics

