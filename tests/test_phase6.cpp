#include "test_harness.hpp"

#include "muz/common.hpp"
#include "muz/engine.hpp"

#include <sstream>
#include <string>

namespace {

struct RunResult {
    int code = -1;
    std::string out;
    std::string diag;
};

RunResult runCode(const std::string& source,
                  std::size_t maxMemoryBytes = 64ULL * 1024ULL * 1024ULL,
                  std::size_t maxTasks = 1024,
                  std::size_t maxGenDepth = 64) {
    muz::MuzEngine engine;
    muz::RuntimePolicy policy;
    policy.maxTasks = maxTasks;
    policy.maxGeneratorDepth = maxGenDepth;
    engine.setPolicy(policy);
    muz::DiagnosticEngine diagnostics;
    std::ostringstream oss;
    std::istringstream iss;
    int code = engine.run(source, "<test>", diagnostics, oss, iss, 0, nullptr, 256, maxMemoryBytes);
    std::ostringstream ds;
    diagnostics.printAll(ds);
    return RunResult{code, oss.str(), ds.str()};
}

} // namespace

MUZ_TEST(phase6_structs_methods_bound_refs_and_cycles) {
    auto res = runCode(R"(
struct Point {
    x: int = 0
    y: int = 0

    fn move(self, dx: int, dy: int) -> void {
        self.x = self.x + dx
        self.y = self.y + dy
    }

    fn sum(self) -> int {
        return self.x + self.y
    }
}

let p = Point { x: 3 }
say(p)
p.move(2, 7)
say(p.sum())

let mover = p.move
mover(5, -2)
say(p.x)
say(p.y)

let p2 = Point { x: 10, y: 5 }
say(p == p2)

// Cyclic struct self-reference formats & compares without stack overflow
struct Node {
    val: int = 0
    next: any = null
}
let n = Node { val: 42 }
n.next = n
say(n.next.val)
say(n == n)
say(to_str(n))
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "Point { x: 3, y: 0 }\n12\n10\n5\ntrue\n42\ntrue\nNode { val: 42, next: Node { ... } }\n");
}

MUZ_TEST(phase6_enums_equality_and_dict_keys) {
    auto res = runCode(R"(
enum Status {
    Idle,
    Running,
    Done
}

let a: Status = Status.Idle
let b: Status = Status.Running
say(a == Status.Idle)
say(a == b)
say(to_str(b))

let labels = {}
labels[Status.Idle] = "waiting"
labels[Status.Running] = "working"
labels[Status.Done] = "finished"
say(labels[Status.Running])
say(labels[a])
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "true\nfalse\nStatus.Running\nworking\nwaiting\n");
}

MUZ_TEST(phase6_pattern_matching_full) {
    auto res = runCode(R"(
enum Op {
    Add,
    Sub,
    Mul
}

struct Vec {
    x: int = 0
    y: int = 0
}

fn eval_op(op: Op) -> string {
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
        (a, b) if a == b => "eq-pair:" + to_str(a),
        (a, b) => "pair:" + to_str(a) + "," + to_str(b),
        [x, y] => "arr2:" + to_str(x + y),
        Vec { x: 0, y } => "yaxis:" + to_str(y),
        Vec { x, y } => "vec:" + to_str(x) + "," + to_str(y),
        { kind: k, n } => k + "=" + to_str(n),
        _ => "other"
    }
}

say(eval_op(Op.Mul))
say(classify(-1))
say(classify(2))
say(classify((7, 7)))
say(classify((3, 4)))
say(classify([10, 20]))
say(classify(Vec { x: 0, y: 9 }))
say(classify(Vec { x: 1, y: 2 }))
say(classify({"kind": "ok", "n": 5}))
say(classify("hello"))
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "mul\nneg-one\nsmall\neq-pair:7\npair:3,4\narr2:30\nyaxis:9\nvec:1,2\nok=5\nother\n");
}

MUZ_TEST(phase6_pattern_exhaustiveness_and_unreachable_diagnostics) {
    auto nonExh = runCode(R"(
enum Color { Red, Green, Blue }
let c: Color = Color.Red
let s = match c {
    Color.Red => "r",
    Color.Green => "g"
}
)");
    MUZ_ASSERT(nonExh.code != 0);
    MUZ_ASSERT(nonExh.diag.find("Non-exhaustive") != std::string::npos);

    auto unreach = runCode(R"(
let x = 5
let s = match x {
    _ => "any",
    5 => "five"
}
)");
    MUZ_ASSERT(unreach.code != 0);
    MUZ_ASSERT(unreach.diag.find("Unreachable") != std::string::npos);

    auto dup = runCode(R"(
enum Flag { On, Off }
let f: Flag = Flag.On
let s = match f {
    Flag.On => 1,
    Flag.On => 2,
    Flag.Off => 3
}
)");
    MUZ_ASSERT(dup.code != 0);
    MUZ_ASSERT(dup.diag.find("Duplicate") != std::string::npos);
}

MUZ_TEST(phase6_destructuring_defaults_variadics_and_tuples) {
    auto res = runCode(R"(
struct Pair {
    first: int = 0
    second: int = 0
}

let (a, b) = (10, 20)
let [x, y, z] = [1, 2, 3]
let { name, age: years } = {"name": "Muz", "age": 4}
let Pair { first, second } = Pair { first: 8, second: 9 }
let single = (99,)
let empty = ()

say(a + b)
say(x + y + z)
say(name + ":" + to_str(years))
say(first * second)
say(single.0)
say(empty)

fn greet(who: string, prefix: string = "Hello", ...tags: string) -> string {
    let out = prefix + ", " + who
    for t in tags {
        out = out + " [" + t + "]"
    }
    return out
}

say(greet("Ada"))
say(greet("Ada", "Hi"))
say(greet("Ada", "Hi", "v4", "typed"))

let adder = fn(base: int, ...nums: int) -> int {
    let total = base
    for n in nums {
        total = total + n
    }
    return total
}
say(adder(100, 1, 2, 3, 4))
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "30\n6\nMuz:4\n72\n99\n()\nHello, Ada\nHi, Ada\nHi, Ada [v4] [typed]\n110\n");
}

MUZ_TEST(phase6_generators_ranges_and_gc_upvalues) {
    auto res = runCode(R"(
import "std/iter" as iter

fn count_up(n: int) {
    for (let i = 0; i < n; i = i + 1) {
        yield i * 10
    }
}

let sum = 0
for v in count_up(4) {
    sum = sum + v
}
say(sum)

// Lazy range O(1) iteration and repeated iteration
let r = 1..5
let s1 = 0
for i in r { s1 = s1 + i }
let s2 = 0
for i in r { s2 = s2 + i }
say(s1)
say(s2)

// Manual step via std/iter + GC while generator is suspended with escaping closure
fn gen_with_closure() {
    let count = 1
    let bump = fn() {
        count = count + 1
        return count
    }
    yield bump
    yield count
}

let g = gen_with_closure()
say(iter.gen_state(g))
let r1 = iter.next(g)
let fn_ref = r1["value"]
say(iter.gen_state(g))
say(fn_ref())
say(iter.next(g)["value"])
say(iter.is_done(g))
say(iter.next(g)["done"])
say(iter.is_done(g))

say(iter.take(0..1000000, 5))
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "60\n10\n10\ncreated\nsuspended\n2\n2\nfalse\ntrue\ntrue\n[0, 1, 2, 3, 4]\n");
}

MUZ_TEST(phase6_async_await_fifo_errors_and_cancellation) {
    auto res = runCode(R"(
import "std/task" as task

let order = []

async fn work(id: string, val: int) -> int {
    push(order, id)
    return val * 2
}

async fn chain() -> int {
    let t1 = work("A", 10)
    let t2 = work("B", 20)
    let a = await t1
    let b = await t2
    push(order, "C")
    return a + b
}

say(await chain())
say(order)

async fn boom() -> int {
    throw "async-err"
}

try {
    await boom()
} catch (e) {
    say("caught:" + e)
}

async fn catch_inside() -> string {
    try {
        await boom()
        return "unreachable"
    } catch (e) {
        return "recovered:" + e
    }
}
say(await catch_inside())

async fn slow() -> int {
    return 77
}
let cancelled = slow()
task.cancel(cancelled)
say(task.state(cancelled))
say(task.is_done(cancelled))
try {
    await cancelled
} catch (e) {
    say("cancel-err:" + e)
}

let all = task.await_all([work("X", 3), work("Y", 4)])
say(all)
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "60\n[\"A\", \"B\", \"C\"]\ncaught:async-err\nrecovered:async-err\ncancelled\ntrue\ncancel-err:Task was cancelled.\n[6, 8]\n");
}

MUZ_TEST(phase6_limits_and_std_types) {
    // maxTasks limit enforcement
    auto taskLim = runCode(R"(
async fn t() -> int { return 1 }
let a = t()
let b = t()
let c = t()
)", 64ULL * 1024ULL * 1024ULL, 2, 64);
    MUZ_ASSERT(taskLim.code != 0);
    MUZ_ASSERT(taskLim.diag.find("task limit") != std::string::npos);

    // maxGeneratorDepth enforcement
    auto genLim = runCode(R"(
import "std/iter" as iter
fn recurse(n: int) {
    if (n <= 0) { yield 0 }
    else {
        for v in recurse(n - 1) {
            yield v
        }
    }
}
say(iter.collect(recurse(20)))
)", 64ULL * 1024ULL * 1024ULL, 1024, 5);
    MUZ_ASSERT(genLim.code != 0);
    MUZ_ASSERT(genLim.diag.find("generator recursion depth") != std::string::npos);

    // VM memory limit enforced on struct/tuple allocation
    auto memLim = runCode(R"(
struct Big { a: string = "", b: string = "" }
let arr = []
for (let i = 0; i < 1000; i = i + 1) {
    push(arr, Big { a: "xxxxxxxxxxxxxxxxxxxx", b: "yyyyyyyyyyyyyyyyyyyy" })
}
)", 8192);
    MUZ_ASSERT(memLim.code != 0);
    MUZ_ASSERT(memLim.diag.find("Memory allocation limit") != std::string::npos);

    // std/types helpers
    auto typesRes = runCode(R"(
import "std/types" as ty
struct P { x: int = 1, y: int = 2 }
enum E { A, B }
let p = P {}
let e = E.B
let t = (1, 2, 3)
say(ty.type_of(p))
say(ty.struct_name(p))
say(ty.struct_fields(p))
say(ty.type_of(e))
say(ty.enum_name(e))
say(ty.enum_variant(e))
say(ty.type_of(t))
say(ty.tuple_len(t))
say(ty.is_range(0..5))
)");
    MUZ_ASSERT_EQ(typesRes.code, 0);
    MUZ_ASSERT_EQ(typesRes.out,
        "P\nP\n[\"x\", \"y\"]\nE\nE\nB\ntuple\n3\ntrue\n");
}

void registerPhase6Tests() {
    // Tests self-register via MUZ_TEST static initializers.
}
