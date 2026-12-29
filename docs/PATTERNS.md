# MUZ Pattern Matching, Destructuring, and Parameters (0.5.0)

## Pattern Matching (`match`)

`match` is an expression that tests a subject value against ordered arms using `=>`:

```muz
enum Op { Add, Sub, Mul }

fn label(op: Op) -> string {
    return match op {
        Op.Add => "add",
        Op.Sub => "sub",
        Op.Mul => "mul"
    }
}

fn classify(v: any) -> string {
    return match v {
        -1 => "neg-one",
        0 | 1 | 2 => "small",
        (a, b) if a == b => "eq-pair",
        (a, b) => "pair:" + to_str(a) + "," + to_str(b),
        [x, y] => "arr2:" + to_str(x + y),
        Point { x: 0, y } => "y-axis:" + to_str(y),
        Point { x, y } => "point:" + to_str(x) + "," + to_str(y),
        { kind: k, n } => k + "=" + to_str(n),
        _ => "other"
    }
}
```

Supported patterns:
- Wildcard `_` and binding identifiers
- Literals (including negative integers, floats, strings, `bool`, `null`)
- Enum variants (`Color.Red`)
- Tuples `(a, b)`, arrays `[x, y]`, structs `Vec { x: 0, y }`, dicts `{ kind: k, n }`
- Nested patterns, OR-patterns (`p1 | p2`), and guard clauses (`if cond`)

Compile-time diagnostics:
- **Non-exhaustive** `match` on enums or missing wildcard fallback
- **Unreachable** arm after an unconditional wildcard/binding arm
- **Duplicate** enum variant or literal arm

## Destructuring

```muz
let (a, b) = (10, 20)
let [x, y, z] = [1, 2, 3]
let { name, age: years } = {"name": "Muz", "age": 4}
let Pair { first, second } = Pair { first: 8, second: 9 }
```

## Tuples

- Empty tuple: `()`
- Single-element tuple: `(99,)` (trailing comma required)
- Multi-element tuple: `(1, "two", true)`
- Element access: `pair.0`, `pair.1`

## Default & Variadic Parameters

```muz
fn greet(who: string, prefix: string = "Hello", ...tags: string) -> string {
    let out = prefix + ", " + who
    for t in tags {
        out = out + " [" + t + "]"
    }
    return out
}
```

Default expressions are evaluated when an argument is omitted. Variadic `...rest` collects extra arguments into an array.
