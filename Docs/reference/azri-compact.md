# AZRI compact reference

Same rules as `azri-mvp.md`, which governs. Codes are written without `AZ-`: E0001 is AZ-E0001. E error (blocks check, run, test), W warning, H hole, P panic.

## 1. Lexical grammar

- UTF-8, no BOM E0001. Only ASCII outside strings and comments, and no `;` `$` `@` `#` `?` `'` backtick `\` E0002.
- TypeName `[A-Z][A-Za-z0-9]*` (modules, structs, enums, variants, semantic and built-in types); ValueName `[a-z][a-z0-9_]*` (all else); other shapes E0204.
- Keywords and reserved words (§4) are no identifiers E0006; only a local or field may be `result`. `none io stdout stderr fs process spawn` and `main` are words only in `effects:` and after `entry`.
- Declaring a built-in type, `Weak` `Raw` `Mutex` or a constructor E0202. The 38 free functions (§4) are values: a top-level item of that name E0202, a local, parameter or binder E0203; methods and `T.op` names follow `.` only.
- INT `0 | [1-9][0-9]* | 0x hex+ | 0b bin+`; FLOAT `decimal-INT . digit+ [e [+-] digit+]`; STRING one line, escapes `\" \\ \n \t \r \0 \u{1-6 hex}`; malformed number (`007` `0x` `.5` `12ab` `1.`) E0005, unclosed string E0003, bad escape E0004.
- An INT takes the expected type (§5.2), only an `I` (§4): `Float64` E0307, other E0301, none E0306; it must fit E0305 (also negative unsigned, FLOAT overflow). A method receiver has no expected type: a literal receiver, and `Some` `None` `Ok` `Error` without one, E0306.
- `//` comments only. Tokens: the §3 operators, `= -> => ( ) { } [ ] , : .`; `--` `+=` `++` `::` `..` E0101. `>>` splits in type arguments. A line end ends a statement except inside `( )` `[ ]`; `else` follows `}`.
- Layout is exactly `azri fmt` output, else E0007: LF only, 4-space indent, one blank line between top-level items, one-line struct, enum and struct literal `Name { a: T }`, one space around binary operators, none inside brackets; effects `io.stdout, io.stderr, io.fs, process, process.spawn`.

## 2. Syntax

```text
x,.. is comma-separated x; {x} repeat; [x] optional; bare words and . : , = -> => literal
file = module TypeName NL {use TypeName NL} {item NL}
item = fn ValueName "(" [p,..] ")" -> t NL clauses block
  | entry main "(" ")" -> ExitCode NL clauses block
  | struct TypeName "{" [p,..] "}" | enum TypeName "{" v,.. "}" | type TypeName = semantic t
  | test ValueName "{" NL {case STRING : NL stmt NL {stmt NL}} "}"
p = ValueName : t ; v = TypeName ["(" t ")"] ; t = TypeName ["<" t,.. ">"]
clauses = {requires : expr NL} {ensures : expr NL} effects : (none | e,..) NL
e = io . (stdout|stderr|fs) | process [. spawn] ; block = "{" NL {stmt NL} "}"
stmt = let [mut] (ValueName|_) : t = value | place = value | return [value]
  | if expr block [else (if | block)] | while expr block | expect expr | value
  | for ValueName : t in place block | match expr "{" NL {arm NL} "}"
arm = pattern => (block | return | assignment | value)
pattern = (TypeName . TypeName | Some | None | Ok | Error) ["(" (ValueName|_) ")"]
value = expr | try postfix ; place = ValueName {. ValueName | "[" expr "]"}
expr = operand {binop operand} ; operand = {- | ! | ~} postfix | (ref|mut|move) place
postfix = primary {. ValueName [args] | "[" expr "]"} ; args = "(" [[ValueName :] expr,..] ")"
primary = literal | ValueName [args] | t . TypeName ["(" expr ")"] | t . ValueName args
  | (Some|Ok|Error) "(" expr ")" | None | TypeName "{" [ValueName : expr,..] "}" | "(" expr ")" | hole
```

- `TypeName <` opens type arguments; after `if` `while` `match`, `TypeName {` is no struct literal (parenthesize).
- Every call of a user function, built-in function, method or `T.op` (`from`, `checked_from`, `round_from`, `wrapping_from`, `from_bits`, `empty`, `Own<T>.create`, `Shared<T>.create`) takes only named arguments `name: expr` in declaration order, the parameter names of §4 (a method's receiver is no argument); positional E0107, missing, unknown or duplicate names or wrong order E0108. `Some` `Ok` `Error` and `Enum.Variant(x)` constructors and patterns keep their one positional payload. Struct literals name every field once, in order E0109.
- A bare function name or payload `Enum.Variant` (converter reference) only as the `map_error` argument E0319.
- `try` only as a whole `let` initializer, assignment right side, `return` operand or expression statement, over a whole postfix chain E0105. `expect` only in a test `case`, no `return` there E0110. `if` and `match` are statements.

## 3. Operator precedence

Families: arithmetic (`* / %` over `+ -`, unary `-`), shift (`<< >>`), bitwise (`& ^ |`, unary `~`), comparison (`== != < <= > >=`), logic (`&& ||`, unary `!`). In a chain (`operand {binop operand}` at one parenthesis level): mixed families E0401; any operator after `/` or `%` in a run E0402 (`(a / b) * c`); two shift or two comparison operators E0403; two different bitwise or two different logic operators E0404; a `!` or `~` operand of another family's binary operator E0405 (unary `-` exempt). `* / %` bind tighter than `+ -`, both left; prefix tighter than binary, postfix (`.` call `[ ]`) tighter than prefix.

## 4. Types

`I` is `Int32`, `Int64`, `UInt64`, `Int256` or `UInt256`. `ord` is `<` `<=` `>` `>=`. Every built-in call names its arguments (§2), in the order written here; a built-in has no effect unless named.

| Name | Signature; rule |
|---|---|
| `Int32` `Int64` `UInt64` `Int256` `UInt256` | `I`: two's complement 32, 64, 256 bit; 0..2^64-1, 0..2^256-1; copy, `==`, ord |
| `Float64` | IEEE binary64, never panics; copy, `==`, ord, NaN compares false |
| `Bool` `Unit` `ExitCode` `IoError` | `true`/`false`; `()`; `Success`/`Failure`; `NotFound`/`PermissionDenied`/`InvalidUtf8`/`Other`; copy, `==` |
| `String` | immutable UTF-8 bytes; `==`, bytewise ord, not copy |
| `Bytes` | any bytes, no encoding; `==`, bytewise ord, not copy; `Bytes.empty()`; `length` `slice` `concat` `clone` `contains` `starts_with` `ends_with` `find` as on `String`, `slice` without UTF-8 rule; `b[i] -> Int64` only read (place E0303), P0003 |
| `Option` `Result` | `Option<T>`, `Result<T, E>`; copy, `==` if arguments are |
| `Some` `None` `Ok` `Error` | `Some(x)`, `None`, `Ok(x)`, `Error(x)`: positional payload |
| `List` | `List<T>`, index `Int64` from 0; `==` if `T`, not copy; `v.clone()` unless `T` holds `Own` (E0303) |
| `Dictionary` | `Dictionary<K, V>`, `K` an `I`, `String`, `Bytes`, `Bool`, payload-less enum or semantic over one, else E0317; insertion order; `==` if `V` (any order), not copy; `d.clone()` likewise for `V` |
| `Own` `Shared` | `Own<T>`, `Shared<T>`, `T` a struct; not copy, no `==`; `Shared` read-only |
| `Ref` `Mut` | `Ref<T>`, `Mut<T>`; `Ref` copy; no `==` |
| `to_string` | `x.to_string() -> String`, x `I` `Float64` `Bool`: decimal, `true`, Float64 as C++ `std::to_chars(first,last,value)`, NaN `nan`, `inf`, `-inf` |
| `from` | `Int64.from(x: Int32)`, `Float64.from(x: Int32)`, `Int256.from(x: v)` v `Int32` `Int64` `UInt64`, `UInt256.from(x: UInt64)`, `S.from(x: B)` (`S` semantic over `B`); lossless |
| `checked_from` | `I.checked_from(x: v) -> Option<I>`, v another integer or `Float64` (truncated); None out of range, NaN, infinity |
| `round_from` | `Float64.round_from(x: v) -> Float64`, v `Int64` `UInt64` `Int256` `UInt256`; ties to even |
| `wrapping_from` `to_bits` `from_bits` | `I.wrapping_from(x: v) -> I`, v another integer type; x modulo 2^bits, two's complement, never panics; `x.to_bits() -> UInt64` on `Float64`, `Float64.from_bits(bits: UInt64) -> Float64`: IEEE binary64 bit pattern, NaN payload kept |
| `checked_add` `checked_sub` `checked_mul` `checked_div` `checked_rem` `checked_neg` | `(a: I, b: I) -> Option<I>`, `checked_neg(a: I)`; None on overflow or zero divisor |
| `wrapping_add` `wrapping_sub` `wrapping_mul` `wrapping_neg` | `(a: I, b: I) -> I`, `wrapping_neg(a: I)`; modulo 2^bits |
| `length` `concat` `clone` | `s.length()`, `v.length() -> Int64`, `s.concat(other: String)`, `s.clone() -> String`, `p.clone() -> Shared<T>` |
| `slice` `byte_at` | `s.slice(start: Int64, end: Int64) -> String` (bytes [start, end)), `s.byte_at(index: Int64) -> Int64`; P0007 unless 0<=start<=end<=length on UTF-8 boundaries, P0003 index out of range |
| `to_int32` `to_int64` `to_uint64` `to_int256` `to_uint256` | `s.to_int32() -> Option<I>`; whole string `-?[0-9]+` (no `-` if unsigned), in range |
| `to_float64` | `s.to_float64() -> Option<Float64>`; whole string `-?[0-9]+(\.[0-9]+)?([eE][+-]?[0-9]+)?` |
| `split` `join` | `s.split(separator: String) -> List<String>`: n hits, n+1 pieces, empties kept, empty separator P0011; `v.join(separator: String) -> String`, `List<String>` |
| `contains` `starts_with` `ends_with` | `s.contains(part: String) -> Bool`, `s.starts_with(prefix: String)`, `s.ends_with(suffix: String)`; empty argument true |
| `find` `trim` | `s.find(part: String) -> Option<Int64>` (first byte index), `s.trim() -> String` (ASCII space, tab, CR, LF) |
| `is_ascii_digit` `is_ascii_letter` `is_ascii_space` | `(byte: Int64) -> Bool`; else false |
| `empty` `pop` `insert` `remove_at` `clear` | `List<T>.empty()`, `v.add(item: T) -> Unit`, `v.pop() -> Option<T>`, `v.insert(index: Int64, item: T) -> Unit` (P0003 unless 0<=index<=length), `v.remove_at(index: Int64) -> T` (P0003), `v.clear() -> Unit`; all but `empty` mutate |
| `index_of` | `v.contains(item: T) -> Bool`, `v.index_of(item: T) -> Option<Int64>` (first); `T` needs `==` E0318 |
| `add` `contains_key` `remove` `keys` | `Dictionary<K, V>.empty()`, `d.length()`, `d.add(key: K, value: V) -> Unit` (present key P0012), `d.contains_key(key: K) -> Bool`, `d.remove(key: K) -> Option<V>`, `d.keys() -> List<K>`, `d.clear()`; `add` `remove` `clear` mutate; place `d[key]` (absent P0013); `d[key] = v` inserts or replaces |
| `is_some` `is_none` `is_ok` `is_error` | `o.is_some() -> Bool`, `r.is_ok() -> Bool` |
| `ok_or` `map_error` | `o.ok_or(e: E) -> Result<T, E>`, `r.map_error(c: k) -> Result<T, F>`; consume receiver; `k` is `Enum.Variant` with payload `E`, or a function `E -> F` with `effects: none` |
| `name` `raw` | `e.name() -> String`, `s.raw() -> B` |
| `create` | `Own<T>.create(f: e, ..)`, `Shared<T>.create(..)`; named fields |
| `print` `print_error` | `(text: String) -> Unit`; `io.stdout`, `io.stderr`; LF |
| `read_text_file` `write_text_file` | `(path: String) -> Result<String, IoError>`, `(path: String, text: String) -> Result<Unit, IoError>`; `io.fs` |
| `args` `read_stdin` | `() -> List<String>`; `() -> Result<String, IoError>`: all stdin bytes unchanged, later calls `Ok("")`; `process` |
| `panic` | `(message: String) -> Unit`; P0006, ends control flow |
| `exit` | `(code: Int32) -> Unit`; `process`; flushes stdout and stderr, exits with `code`; outside 0..255 P0014; ends control flow |
| `sqrt` `floor` `ceil` `trunc` `round` `abs` `exp` `ln` `log10` `log2` `sin` `cos` `tan` `asin` `acos` `atan` `pow` `atan2` `rem` `is_nan` `is_infinite` `is_finite` | on `Float64`: `x.sqrt() -> Float64` .. `x.atan()`, `x.pow(y: Float64)`, `y.atan2(x: Float64)`, `x.rem(y: Float64)`, `x.is_nan() -> Bool`; bit for bit C `<cmath>` (`round` halves away from zero, `abs` is `fabs`, `ln` `log`, `rem` `fmod`) |
| `to_string_fixed` `to_string_exponent` `to_string_general` | `x.to_string_fixed(digits: Int64) -> String`, `(digits: Int64)`, `(precision: Int64)`: C `snprintf` `%.*f` `%.*e` `%.*g`; P0007 unless 0..1000 |
| `from_code_point` `code_points` | `from_code_point(code: Int64) -> Option<String>`, None if negative, D800-DFFF or above 10FFFF; `s.code_points() -> List<Int64>`, its scalars |
| `env_var` `now_unix_millis` `monotonic_nanos` | `(name: String) -> Option<String>`, None if unset or not UTF-8; `() -> Int64`: Unix ms, steady ns; `process` |
| `file_exists` `remove_file` `rename_file` `append_text_file` `create_dir` `list_dir` | `(path: String) -> Bool` (file or directory); `(path: String)`, `(from: String, to: String)` (replaces), `(path: String, text: String)`, `(path: String) -> Result<Unit, IoError>` (one level; existing `Other`); `(path: String) -> Result<List<String>, IoError>` (sorted); `io.fs`; no panic |
| `push` `to_list` `to_utf8` `to_bytes` `from_list` | `b.push(byte: Int64) -> Unit` mutates, P0001 outside 0..255; `Bytes.from_list(items: List<Int64>) -> Option<Bytes>` (None outside 0..255); `b.to_list() -> List<Int64>`; `b.to_utf8() -> Option<String>` (None unless UTF-8); `s.to_bytes() -> Bytes` |
| `read_file_bytes` `write_file_bytes` `append_file_bytes` `read_stdin_bytes` `write_stdout` `write_stderr` | `(path: String) -> Result<Bytes, IoError>`, `(path: String, data: Bytes) -> Result<Unit, IoError>`, `io.fs`; `() -> Bytes`, `process`, `read_stdin`'s one read, failure empty; `(data: Bytes) -> Unit`, `io.stdout`, `io.stderr`, exact bytes, no LF; no UTF-8 check |
| `run_process` `ProcessResult` | `(program: String, args: List<String>, input: Bytes) -> Result<ProcessResult, IoError>`, `process.spawn`; no shell, a `program` without path separator found on PATH; `input` to stdin, then closed; stdout, stderr read whole, no deadlock; waits; built-in struct `ProcessResult { exit_code: Option<Int64>, signal: Option<Int64>, stdout: Bytes, stderr: Bytes }`, `signal` (POSIX) or `exit_code` set; missing program `NotFound`, other start failure or NUL `Other` |
| `Weak` `Raw` `Mutex` | reserved type names |
| `module` `fn` `struct` `enum` `type` `let` `mut` `ref` `move` `if` `else` `while` `for` `in` `match` `return` `try` `requires` `ensures` `effects` `true` `false` `hole` `pub` `use` | keywords |
| `entry` `test` `case` `expect` `semantic` | contextual words: keywords only in `entry main`, `test f {`, its `case`, the `expect` statement of a case body (no local `expect` there E0006) and `type T = semantic`; names elsewhere |
| `break` `continue` `loop` `unsafe` `interface` `impl` `async` `await` `as` `import` `self` `const` `static` `where` | reserved words |

- Nominal: `type UserId = semantic UInt64` differs from `UInt64`; only an identical type fits a place or parameter (no widening, automatic `ref` or dereference) E0301. `==` `!=` across types E0304; `==` or ord without the capability E0318. Struct, enum: copy, `==` if every field or payload is, no ord. Semantic `S`: arithmetic or `B`'s methods E0303.
- 1 type argument for `Option` `List` `Own` `Shared` `Ref` `Mut`, 2 for `Result` `Dictionary`; other arity or unknown type E0317.
- On `Ref` `Mut` `Own` `Shared`, fields, methods, indexing reach `T` one level in; `.value` is the referent; operators never dereference (`r.value == x`).

## 5. Static semantics

### 5.1 Names

- Module name = file stem, `_` parts capitalized (`word_count.azr`: `WordCount`) E0106; other modules §5.7. A local is visible from its declaration to block end, a binder in its arm.
- Unresolved name, field, method, variant E0201 (`x.wrapping_add(b: y)` or `Int64.wrapping_add(..)`: E0322, fix: free call); duplicate item, field, variant, parameter, case label E0202; shadowing a visible local, parameter, binder, top-level item or built-in function E0203; unqualified user variant E0205. `entry main` is no value.

### 5.2 Typing

- Every `let` states its type E0104; functions state parameter and return types (`-> Unit`). No implicit conversion E0301. Wrong argument count E0308.
- `if` `while` `requires` `ensures` `expect` conditions and `&&` `||` `!` operands are `Bool` E0302. Else E0303: arithmetic needs two operands of one integer type or `Float64`, `%` integers, unary `-` signed or `Float64`, `& | ^` two of one integer type and `~` one (two's complement, never panic), shift `UInt64` or `UInt256` (shift amount too; a signed one's note names `UInt64.wrapping_from(x: v)`, `UInt256` for `Int256`); `String` has no `+`.
- Expected type of a literal or constructor: the `let` annotation, assigned place, parameter, return type, field, payload, `add` element, `Int64` for index (`K` for a dictionary), `slice`, `byte_at`; a binary operator's other operand, else the whole expression's; the first determinable argument of `checked_*` `wrapping_*`; never a method receiver.
- `hole` takes its expected type; as a body's last statement it stands for the rest, elsewhere or in `requires`/`ensures` E0112; `check` lists it (H0001), `run` and `test` refuse it (E0111).
- A non-`Unit` function returns on every path E0312 (`return`, `panic(..)`, `exit(..)`, a block containing one, an `if`/`else` or `match` whose branches all return; never a loop); a statement after one E0313. An expression statement is `Unit` E0314.
- `match` on an enum, `Option` or `Result`; another enum's pattern, a binder on a payload-less variant, none on a payload one, or a `Ref`/`Mut` scrutinee E0311; every variant once, no wildcard (missing E0309, duplicate E0310); a non-copy scrutinee is a temporary, `move x` (binders own) or `ref x` (binders `Ref<P>`), else E0602.
- `try e`: `Result<T, E>` in a function returning `Result<U, E>`, or `Option<T>` in one returning `Option<U>`; value `T`, else returns `Error(err)`/`None`. Other `E` E0315 (use `.map_error`); other operand or kind E0316.

### 5.3 Effects and contracts

- Every function and entry declares `effects:` E0102; used but undeclared E0501, declared but unused E0502; unknown or duplicate effect, `none` with another, non-canonical order E0503; clause order `requires`, `ensures`, `effects` E0103. Test cases may use `io.stdout` `io.stderr` `io.fs`, not `process` or `process.spawn`.
- `requires` and `ensures` are `Bool`, checked at run time; they call only `effects: none` functions E0504. `result` is the return value in `ensures`, else E0320 (`requires`, `Unit` function).

### 5.4 Ownership

- Non-copy values move. Consuming positions: `let` initializer, assignment right side, call argument, struct or `create` field, `Some` `Ok` `Error` or variant payload, `return` operand, `add` `insert` argument, receiver of `ok_or` `map_error`. There a non-copy place needs `move place` E0602; `return name` of a whole local, parameter or owned binder, temporaries, and places a built-in only reads (`print`, `concat`, `contains_key`, ..) need none. A `Mut<T>` variable is reborrowed `mut p`, bare E0602.
- `move` takes a whole local, by-value parameter or owned binder of non-reference type (in a loop, declared in its body), else E0603; also E0603 for a `for` variable, `match ref` binder or copy type.
- After `move` on any path, any use but assignment E0601; assigning a `let mut` variable revives it.
- Assignment, mutating method, `mut place` need a mutable root (`let mut` local, `Mut<T>`, `Own<T>` in `let mut`; parameters are immutable) E0604; writing through `Ref`/`Shared` E0605.

### 5.5 References

- `ref place` is `Ref<T>`, `mut place` `Mut<T>`; non-place E0611. `ref p` on a `Ref` variable E0612 (except as `match` scrutinee), `mut` on one E0605.
- `Ref`/`Mut` only as parameter, `let`, `for` variable types; elsewhere (field, payload, return, type argument) E0606. Assigning such a variable or declaring it `let mut` E0610.
- Live range: from `let` to the last statement of its block using it; unbound, until its call returns; a `for`'s, the loop; `match ref x`, the match; a reference derived from `r` keeps `r` live.
- While a `Ref` rooted at `x` is live: assigning `x` or a part, moving it, `mut x`, a mutating method E0607. While a `Mut` is live: any use of `x` not through it E0608. `ref s.a` locks all of `s`.
- `for x: Ref<T> in c`: `c` a place of `List<T>` or `Dictionary<T, V>` (keys, insertion order), or a `Ref`/`Mut` of one, E0321; other variable type E0301; mutating `c` in the body E0607.
- A call with `mut x` and another argument or receiver mentioning `x` E0609, except a by-value read of a copy non-reference type, or a read or `ref` inside a nested call.

### 5.6 Entry, tests, limits

- `azri run` needs exactly one `entry main() -> ExitCode` E0701. A test's name is a declared function E0206; a test without a case or a case without `expect` E0703. Over 800 lines per file E0704, over 80 statements per function or case E0705. An unreachable function: warning W0001.

### 5.7 Modules

- A program is the root file plus every module it reaches through `use`, all in the root's directory. `use Ledger` names `ledger.azr`; absent, or present only in another letter case, E0207 (fix: the one module within edit distance 2). `use` lines come one per line, sorted, after `module` and a blank line, then a blank line. A `use` cycle, a module using itself included, E0209.
- An item of another module is written only qualified: `Ledger.post(..)`, `Ledger.Journal`, `Ledger.Kind.Income`. No alias, wildcard or unqualified import; an unqualified name only a used module declares stays E0201 (E0317 as a type; fix: qualify it). A second `use` of a module, or a top-level type named like a used module, E0202.
- Items are private. `pub` before `fn` `struct` `enum` `type` exports it with every field and variant; `M.x` naming a private item E0208 (names the definition's `file:line`); `pub` before `entry`, `test` or a local E0101.
- A `use` whose module no qualified name of the file names E0210 (fix: delete the line). In a module other than the root, a `pub` signature, field, payload or semantic base naming a private type E0211, and `entry main` E0212: it belongs in the root only.
- Example, `main.azr` the root, then `ledger.azr`:

```azri
module Main

use Ledger

entry main() -> ExitCode
effects: io.stdout
{
    let posted: Ledger.Entry = Ledger.post(kind: Ledger.Kind.Income, amount: 5)
    print(text: posted.amount.to_string())
    return ExitCode.Success
}
```

```azri
module Ledger

pub enum Kind { Income, Expense }

pub struct Entry { kind: Kind, amount: Int64 }

pub fn post(kind: Kind, amount: Int64) -> Entry
effects: none
{
    return Entry { kind: kind, amount: amount }
}
```

## 6. Dynamic semantics

- `run` checks, then calls `main`: `Success` exits 0, `Failure` 1, `exit(code: c)` c at once, no destructors (2 and 3 coincide with the CLI's own codes). Evaluation is left to right; `&&` `||` short-circuit; `/` truncates toward zero, `%` has the dividend's sign, `>>` is logical.
- A panic aborts, exit code 4: P0001 integer `+ - *` overflow, `MIN / -1`, `MIN % -1`, `-MIN`; P0002 zero divisor; P0004, P0005 false `requires`, `ensures`; P0008 shift by the bit width (64, 256) or more; P0009 call depth over 10,000; P0010 `azri mcp` limit; P0014 `exit` code outside 0..255.

## 7. Diagnostics

`azri-mvp.md` §7; catalogs `azri-toolchain.md` §7.4, §7.5.
After an error run `azri fix f.azr` first; edit by hand only what it leaves.

## 8. CLI contract

`azri-toolchain.md` §8.

## 9. Out of scope

`azri-mvp.md` §9.
