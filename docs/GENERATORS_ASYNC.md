# MUZ Ranges, Generators, and Cooperative Async/Await (0.5.0)

## Lazy Ranges (`a..b`)

`a..b` creates a half-open `[a, b)` integer range value using O(1) memory (no array allocation):

```muz
for i in 1..5 {
    say(i) // 1, 2, 3, 4
}
```

Ranges can be iterated repeatedly and passed to `std/iter` helpers such as `iter.take(0..1000000, 5)`.

## Generators (`yield`)

Any function whose body contains `yield` is automatically compiled as a generator function returning a `generator` object:

```muz
import "std/iter" as iter

fn count_up(n: int) {
    for (let i = 0; i < n; i = i + 1) {
        yield i * 10
    }
}

for v in count_up(4) {
    say(v)
}

let g = count_up(2)
let step = iter.next(g) // { "value": 0, "done": false }
```

- Generator frames save/restore their stack, locals, try handlers, and open upvalues across suspensions.
- Upvalues captured by escaping closures remain valid while the generator is suspended and are reclaimed properly by the GC.
- Nested generator stepping is bounded by `maxGeneratorDepth` (default `64`, configurable via `--max-generator-depth <N>`).
- Note: `for-in` syntax in MUZ has no parentheses (`for v in iterable { ... }`).

## Cooperative Single-Threaded `async` / `await` / `Task`

> **Concurrency model**: MUZ `async`/`await` uses a **cooperative, single-threaded FIFO task scheduler**. It is **not** parallel OS multithreading. Tasks suspend only at `await` points and resume deterministically in FIFO order.

```muz
import "std/task" as task

async fn work(val: int) -> int {
    return val * 2
}

async fn main_task() -> int {
    let t1 = work(10)
    let t2 = work(20)
    return (await t1) + (await t2)
}

say(await main_task())
let results = task.await_all([work(3), work(4)])
```

- Errors thrown inside an `async fn` fail the returned `Task` and propagate cleanly when awaited (catchable with `try`/`catch`).
- `task.cancel(t)` cancels a pending task; awaiting a cancelled task throws a catchable `"Task was cancelled."` error.
- Live task count is bounded by `maxTasks` (default `1024`, configurable via `--max-tasks <N>`).
- `std/task` provides `state`, `is_done`, `cancel`, and `await_all`.
