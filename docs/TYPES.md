# MUZ Gradual Type System (0.5.0)

MUZ 0.5.0 preserves gradual typing with static checking wherever types are declared, while preserving full compatibility with untyped dynamic MUZ code and static lint/LSP analysis.

## Primitive & Structural Types

- Primitives: `int`, `float`, `string`, `bool`, `null`, `void`
- Dynamic top types:
  - `any` — opts out of static assignment/member restrictions; values crossing into typed targets are verified at runtime via `CheckType`.
  - `unknown` — rejects direct assignment to concrete types or member access until narrowed with `is` or explicitly cast with `as`.
- Collections & tuples: `array<T>`, `dict<K, V>`, `(T0, T1, ...)`, `range`
- Functions & concurrency: `fn(T1, T2) -> R`, `generator<T>`, `task<T>`
- Optionals: `T?` (nullable wrapper; unguarded member access is rejected until narrowed or accessed with `?.` / `??`).

## Type Annotations & Local Inference

```muz
let count: int = 42
let ratio: float = 10            // int widens safely to float
let nums: array<int> = [1, 2, 3]
let scores: dict<string, int> = {"ada": 100}
let pair: (string, int) = ("ok", 200)

fn add(a: int, b: int) -> int {
    return a + b
}
```

## Runtime Inspection & Casts (`is` / `as`)

- `expr is Type` returns `bool` at runtime and narrows `unknown` / optional variables inside `if` branches.
- `expr as Type` performs a checked runtime cast and throws a catchable runtime type error on failure (`int` ↔ `float` casts convert numerically).

## Structs, Enums, and Interfaces

```muz
interface Area {
    fn area(self) -> float
}

enum Color { Red, Green, Blue }

// Explicit conformance (`: Area` verified at compile time)
struct Square : Area {
    side: float = 1.0
    fn area(self) -> float {
        return self.side * self.side
    }
}

// Structural conformance (no `: Area` required)
struct Rect {
    w: float = 2.0
    h: float = 3.0
    fn area(self) -> float {
        return self.w * self.h
    }
}
```

- Struct fields support defaults and type annotations.
- Methods declare `self` as the first parameter and support bound method references (`let m = obj.method`).
- Structs participate in cycle-collecting GC and cycle-safe `to_str`/`==` (`StructName { ... }` for cycles).
- Enum variants support equality comparison and can be used as dictionary keys.
- `struct`, `enum`, and `interface` declarations can be exported and imported across modules with full type checking and runtime conformance.
