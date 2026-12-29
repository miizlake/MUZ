# MUZ 0.5.0 Developer Tooling

## Native Testing Framework (`muz test` + `std/test`)
Write tests in `.muz` files under `tests/` or named `test_*.muz` / `*_test.muz`:
```muz
import { suite, test, before_each, after_each, assert_eq, assert_throws, skip } from "std/test"

suite("math", fn() {
    test("adds numbers", fn() { assert_eq(2 + 2, 4) })
    test("catches errors", fn() { assert_throws(fn() { throw "oops" }, "oops") })
})
```
Run with `muz test [path] [--filter <pattern>] [--format text|json]`.

## Native Debugger (`muz debug`)
Integrated into `VirtualMachine` with zero overhead when detached:
- `muz debug <file.muz> [--break <line>] [--stop-on-exception]`
- Commands: `continue(c)`, `step(s)`, `next(n)`, `out(o)`, `break(b) [file:]line [if cond]`, `delete(del) id`, `stack(bt)`, `locals(l)`, `globals(g)`, `generators(gens)`, `tasks`, `exception(exc)`, `quit(q)`.

## Interactive REPL (`muz repl`)
Runs inputs through the **real** MUZ compiler and VM (not a separate evaluator). Supports multiline input, variable/function persistence, error rollback, `:vars`, `:type <expr>`, `:ast <code>`, `:bytecode <code>`, `:history`, `:reset`, and `:quit`.

## Documentation Generator (`muz doc`)
Reads `//!` module docs and `///` symbol docs (`@param`, `@return`, `@example`) alongside AST signatures:
```bash
muz doc src --format md --out API.md
muz doc src --format html --out api.html
```
HTML output escapes all untrusted text safely.

## Formatter (`muz fmt`)
Formats indentation, spacing, braces, commas, and blank lines while preserving comments and verifying the non-comment token sequence is unchanged:
```bash
muz fmt --check .
muz fmt --stdout src/main.muz
muz fmt src/
```

## Linter (`muz lint`)
Reuses the lexer, parser, and gradual type semantic analyzer. Built-in rules:
`unused-variable`, `unused-import`, `unreachable-code`, `suspicious-expr`, `unsafe-cast`, `suspicious-null`, `duplicate-decl`, `unused-fn`, `empty-catch`.
- Suppress inline: `// muz-lint: ignore <rule-id>`
- Machine-readable output: `muz lint --format json .`
- Strict CI mode: `muz lint --deny-warnings .`
