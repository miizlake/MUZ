# MUZ 0.5.0 Standard Library Reference

MUZ preserves its 44 global built-in functions in the default namespace and organizes expanded capabilities into 14 virtual `std/*` modules (including `std/test` for native testing).

## Global Built-ins (44)

I/O & assertions: `say`, `print`, `ask`, `assert`, `clock`
Types & conversions: `type`, `to_int`, `to_float`, `to_str`, `to_bool`
Collections & sequences: `len`, `push`, `pop`, `slice`, `contains`, `join`, `split`, `reverse`, `range`
Dictionaries: `has`, `get`, `remove`, `keys`, `values`, `entries`
Higher-order functions: `map`, `filter`, `reduce`
UTF-8 & strings: `upper`, `lower`, `trim`, `replace`, `byte_len`, `ord`, `chr`, `is_valid_utf8`
Math: `abs`, `min`, `max`, `floor`, `ceil`, `round`, `sqrt`, `pow`

## Virtual Standard Library Modules (`import "std/..."`)

### `std/fs` (Sandboxed Filesystem)
> **Default security**: `fsRoots` is **empty by default** — all `std/fs` operations are denied unless roots are explicitly authorized via `--fs-root <dir>` or `RuntimePolicy::addFsRoot()`. Relative paths resolve against the first authorized root directory.

- `read_text(path)` — Read UTF-8 validated text file (enforces `maxFileBytes`, default 16 MiB)
- `write_text(path, text)` — Write UTF-8 text file
- `append_text(path, text)` — Append UTF-8 text file
- `read_bytes(path)` — Read binary file as array of byte integers (`0..255`)
- `write_bytes(path, bytes)` — Write array of byte integers (`0..255`)
- `exists(path)` — Check if path exists inside authorized roots
- `remove(path)` — Remove a file
- `copy(src, dst)` — Copy a file
- `move(src, dst)` — Move/rename a file or directory
- `info(path)` — Return metadata dict (`is_file`, `is_dir`, `size`, etc.)
- `mkdir(path)` — Create directory (and parents)
- `list_dir(path)` — List directory entry names
- `rmdir(path, [recursive])` — Remove directory (blocks deleting an authorized root itself)
- `resolve(path)` — Resolve canonical path inside authorized roots

### `std/json` (RFC 8259 JSON)
- `parse(text)` — Parse JSON (UTF-8, `\uXXXX` + UTF-16 surrogate pairs, preserves int vs float, enforces `maxJsonDepth = 64` and `maxJsonBytes = 4 MiB`)
- `stringify(value, [pretty], [indent])` — Serialize JSON with cycle detection and non-finite float rejection
- `is_valid(text)` — Return `true` if string is valid JSON within limits

### `std/env` (Environment & Process)
- `get(name, [default])` — Read environment variable (disabled by `--deny-env`)
- `has(name)` — Check whether environment variable is set
- `args()` — Script arguments passed after `--`
- `exe()` — Executable name
- `cwd()` — Current working directory
- `chdir(dir)` — Change directory (disabled by default; requires `--allow-chdir` and path inside authorized `fsRoots`)
- `platform()` — Platform identifier string
- `exit([code])` — Request clean VM termination with exit code (does not call `std::exit`)

### `std/math`
Constants: `PI`, `E`, `TAU`, `SQRT2`
Functions: `abs`, `min`, `max`, `floor`, `ceil`, `round`, `sqrt`, `pow`, `trunc`, `cbrt`, `exp`, `log`, `log2`, `log10`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `atan2`, `sinh`, `cosh`, `tanh`, `hypot`, `clamp`, `is_nan`, `is_inf`, `is_finite`

### `std/collections`
`sort`, `reverse`, `find`, `find_index`, `contains`, `filter`, `map`, `reduce`, `unique`, `slice`, `copy`, `deep_copy`, `flatten`, `zip`, `count`, `any`, `all`, `range`

### `std/random` (Per-VM `std::mt19937_64`)
`seed(n)`, `int(min, max)`, `float([min], [max])`, `choice(arr)`, `shuffle(arr)`

### `std/time` (Portable UTC)
`now()`, `now_ms()`, `date([ts])`, `clock_parts([ts])`, `parts([ts])`, `from_parts(dict)`, `format(ts, fmt)`, `parse(text, fmt)`, `diff(a, b)`

### `std/str` (UTF-8 Utilities)
`len`, `byte_len`, `ord`, `chr`, `is_valid_utf8`, `upper`, `lower`, `trim`, `trim_left`, `trim_right`, `starts_with`, `ends_with`, `contains`, `index_of`, `last_index_of`, `replace`, `split`, `join`, `slice`, `reverse`, `repeat`, `pad_left`, `pad_right`, `format` (supports `{}`, `{0}`, `{1}`, `{{`, `}}`)

### `std/regex` (Safe ECMAScript Regex)
- `match(pattern, text)` — Full-string match (`bool`)
- `test(pattern, text)` — Substring match test (`bool`)
- `search(pattern, text)` — First match dict `{matched, index, text, groups}` or `null`
- `find_all(pattern, text)` — Array of match dicts
- `replace(pattern, text, replacement)` — Regex replacement
- `split(pattern, text)` — Regex split

Enforces `maxRegexPatternLen = 1024`, `maxRegexInputLen = 262144`, and rejects nested unbounded quantifiers (ReDoS guard).

### `std/data`
`deep_copy` (cycle-safe), `to_json`, `from_json`, `inspect` (escaped container inspection), `merge`, `to_int`, `to_float`, `to_str`, `to_bool`, `type`

### `std/types` (MUZ 0.4.0)
`type_of`, `is_null`, `is_bool`, `is_int`, `is_float`, `is_number`, `is_string`, `is_array`, `is_dict`, `is_tuple`, `is_struct`, `is_enum`, `is_range`, `is_generator`, `is_task`, `is_callable`, `struct_name`, `struct_fields`, `enum_name`, `enum_variant`, `tuple_len`

### `std/iter` (MUZ 0.4.0)
`next`, `gen_state`, `is_done`, `collect`, `take` (supports arrays, tuples, strings, dicts, lazy ranges, and generators)

### `std/task` (MUZ 0.4.0)
`state`, `is_done`, `cancel`, `await_all` (cooperative single-threaded FIFO task scheduler; not parallel OS threads)

