# AZRI MVP Language Reference

Status: normative target of phase P1 (RM-2026-00002), dated 2026-12-07; a card changing behavior updates this file in that card. §7.4, §7.5 and §8 are in `Docs/reference/azri-toolchain.md`, equally normative.

Sources: `Docs/specs/2026-12-07-azri-v0.2-design.md` ("the spec") and `Docs/AZRI_MANIFESTO.md`, whose examples are conceptual; where this file fixes an exact form, it governs.

Tags: `[spec]` marks a rule from the spec or the manifesto; any other rule is [proposal], the stricter option where the spec leaves a choice open, changeable by the owner. Mandatory `let` types and effects, operator families, the local reference rule and canonical text are spec hypotheses P3 measures; their alternative arms are later checker toggles, not in this MVP.

Files: sources use `.azr` [spec]. The human annotation sidecar of `name.azr` is `name.azrn`, never read during check, run or test; its syntax belongs to P2b [spec].

## 1. Lexical grammar

### 1.1 Source text

- A source file is UTF-8 [spec] without a byte-order mark; invalid UTF-8 or a BOM is AZ-E0001.
- Outside string literals and comments only ASCII may appear [spec]; any other character is AZ-E0002, as are `;` `$` `@` `#` `?` `'` `` ` `` `\`.

### 1.2 Identifiers

- `IDENT = [A-Za-z_][A-Za-z0-9_]*`; only ASCII identifiers exist [spec].
- `TypeName = [A-Z][A-Za-z0-9]*` names modules, structs, enums, variants, semantic and built-in types; `ValueName = [a-z][a-z0-9_]*` names functions, parameters, locals, fields, pattern binders and test targets. Any other IDENT shape (`myValue`, `My_Type`, `_x`) is AZ-E0204.
- `_` alone is the discard token, not an identifier.

### 1.3 Keywords and reserved names

Keywords (25), never identifiers:

```text
module fn struct enum type let mut ref move if else while for in match
return try requires ensures effects true false hole pub use
```

- Contextual words (5), keywords only in one position and ordinary ValueNames elsewhere: `entry` and `test` start an item before a name; `case` at a line start directly in a test block; `expect` starts a statement in a case body (a local `expect` there is AZ-E0006) and, before an operand, elsewhere (AZ-E0110); `semantic` after `type TypeName =`.
- Reserved, with no MVP meaning: `break continue loop unsafe interface impl async await as import self const static where`. A keyword or reserved word used as an identifier is AZ-E0006, whose message names the word and its kind. Only a local or struct field may be named `result`, else AZ-E0006; in `ensures:` it is the return value (§5.4).
- `none io stdout stderr fs process spawn` are ordinary ValueNames outside `effects:`, as is `main` outside `entry main`.
- Declaring a type name of §4.1, the reserved `Weak Raw Mutex`, or a constructor `Some None Ok Error` is AZ-E0202.
- Exactly the 38 free functions of §4.6 (`checked_*`, `wrapping_*`, `is_ascii_*`, `print`, `print_error`, `read_text_file`, `write_text_file`, `args`, `read_stdin`, `panic`, `exit`, `from_code_point`, `env_var`, `now_unix_millis`, `monotonic_nanos`, `file_exists`, `remove_file`, `rename_file`, `append_text_file`, `create_dir`, `list_dir`, `read_file_bytes`, `write_file_bytes`, `append_file_bytes`, `read_stdin_bytes`, `write_stdout`, `write_stderr`, `run_process`) are values: a top-level item with such a name is AZ-E0202, a local, parameter or binder AZ-E0203 (§5.1).
- No other built-in name is a value: methods (§4.6) and type-qualified operations (`from`, `checked_from`, `round_from`, `wrapping_from`, `from_bits`, `empty`, `create`, and `from_list` of `Bytes` alone) follow a `.` only, so `let length: Int64 = text.length()` is legal.

### 1.4 Literals

```text
INT     = "0" | nonzero { digit } | "0x" hex { hex } | "0b" bin { bin } ;
FLOAT   = ( "0" | nonzero { digit } ) "." digit { digit } [ ( "e" | "E" ) [ "+" | "-" ] digit { digit } ] ;
STRING  = '"' { strchar | escape } '"' ;
escape  = "\" ( '"' | "\" | "n" | "t" | "r" | "0" | "u{" hex [hex] [hex] [hex] [hex] [hex] "}" ) ;
BOOL    = "true" | "false" ;
UNIT    = "(" ")" ;
```

- `strchar` is any Unicode scalar value except `"`, `\`, LF and CR; strings carry full Unicode [spec].
- AZ-E0005: a leading zero (`007`), an empty `0x`/`0b`, `.5`, a numeric literal directly followed by an IDENT character (`12ab`). After a decimal INT, `.` and a digit continue a FLOAT, `.` and an identifier start end the INT (`5.to_string` is INT, `.`, IDENT), `.` and anything else (`1.`, `1.)`) are AZ-E0005.
- A string literal must close on its line, else AZ-E0003. An unknown escape, or a `\u{...}` that is not a Unicode scalar value (a surrogate, or above 10FFFF), is AZ-E0004.
- No character literals, raw strings, digit separators or literal suffixes.

Literal typing [spec: no implicit conversion]: a literal never converts a typed value; its type is fixed once.

- `true`/`false` are `Bool`, a STRING `String`, `()` `Unit`, a FLOAT `Float64`.
- An INT literal takes its expected type (§5.2), which must be `Int32`, `Int64`, `UInt64`, `Int256` or `UInt256`: expected `Float64` is AZ-E0307 (fix for a decimal literal: append `.0`; none for hex or binary), another type AZ-E0301, none AZ-E0306.
- The value must fit (two's complement for `Int32`/`Int64`/`Int256`, 0..2^64-1 for `UInt64`, 0..2^256-1 for `UInt256`; hex and binary are non-negative), else AZ-E0305, as is a negative `UInt64` or `UInt256` constant or a FLOAT literal rounding to infinity. A prefix `-` whose whole operand is a bare INT literal without postfix forms one negative constant: `-2147483648` fits `Int32`, -2^255 fits `Int256`.
- Postfix binds tighter than prefix (§3.2 rule 6): `-5.to_string()` is `-(5.to_string())`, `-` on a `String`, AZ-E0303 with the fix `(-5).to_string()`. A method receiver gets no expected type, so the receiver `5` is AZ-E0306 in either spelling (its `to_string()` is still a `String`); bind it to a typed local first.
- `Some(x)`, `None`, `Ok(x)`, `Error(x)` take their full type from the expected type likewise; without one, AZ-E0306.

```azri
let small: Int32 = -2147483648
let mask: UInt64 = 0xFF
let ratio: Float64 = 1.0
let found: Option<Int64> = None
```

### 1.5 Comments

`//` starts a comment to the end of the line. No block or doc comments; explanatory text belongs in `.azrn` [spec].

### 1.6 Operators and punctuation

```text
+ - * / % & | ^ ~ << >> == != < <= > >= && || !
= -> => ( ) { } [ ] , : . _
```

- Tokens form by maximal munch over the tokens above plus the invalid `--`: `--x` lexes as `--`, `x`.
- `--` is always AZ-E0101. When an operand follows (one `{ "-" | "!" | "~" } postfix` unit, §2), the fix replaces `--` with `- -` (`a--b` becomes `a - -b`, `---x` becomes `- - -x`); with none (`x--`), no fix. For recovery the parser reads `--` as two `-`.
- In type-argument position `>>` splits into two `>`.
- `;`, compound assignment (`+=`), `++`, `?`, `::`, `..` do not exist: AZ-E0101, or AZ-E0002 for `;` and `?`.

### 1.7 Line structure

The lexer emits `NL` at each line end where the `(`/`[` nesting depth is zero; consecutive `NL`s collapse, and blank or comment-only lines add none. Inside `( )` and `[ ]` a line end is whitespace; braces do not suppress `NL`. So `else` stays on the line of the preceding `}`, and a statement continues onto another line only inside parentheses or brackets.

### 1.8 Canonical layout

The only acceptable layout is the formatter's output [spec], made by `azri fmt`; any byte difference is AZ-E0007 (fix: replace the file with it). The formatter is idempotent and changes only whitespace and line breaks, keeping tokens, literal spellings, parentheses and comments, except that a prefix `-` whose operand starts with a prefix `-` gets one parenthesis pair: `- -x` prints as `-(-x)`, never `--`. The one other exception: it sorts the `use` lines (L2), each with its own comments, and changes no other token order.

- L1. LF line endings; a CR, a tab outside strings, or a trailing space is a violation; exactly one final LF.
- L2. Line 1 is `module Name`; exactly one blank line follows it and separates top-level items; none inside an item. `use` lines come after it, one per line, sorted bytewise, then one blank line.
- L3. 4 spaces per indentation level, opened by each line-ending `{` and by a test `case` body.
- L4. `fn`/`entry`: the header line `fn name(a: T, b: U) -> R`, each clause on its own line at the item's indentation, `{` alone, the body, `}` alone.
- L5. Struct and enum declarations and struct literals are one line, `Name { a: T, b: U }`, one space inside each brace; empty: `Name {}`.
- L6. `if`, `while`, `for`, `match`, `test`, `case` headers end with ` {` (`:` for `case`); `else` forms: `} else {`, `} else if c {`.
- L7. Each match arm has its own line: `Pattern => statement`, or `Pattern => {`, the block lines, `}`.
- L8. One space each side of binary operators and `=`, `=>`, `->`; one space after `,` and `:` unless at line end, none before them; no space just inside `( )` or `[ ]`, between a function, method, constructor or type name and its `(`, before an index `[`, around `.`, around type-argument `<` `>`, or between a unary `-`, `!`, `~` and its operand (a `-` before a `-` takes the parentheses above); one space after `ref`, `mut`, `move`, `try`, `return`, `expect`, `let`, `if`, `while`, `for`, `in`, `match`.
- L9. A statement is exactly one line (the formatter joins continuation lines), of unlimited length.
- L10. A comment has its own line at the current indentation or follows code after one space; `//` is followed by one space. One inside a one-line form (L5) or inside parentheses or brackets moves to its own line above the enclosing statement or item.
- L11. Effects in canonical order: `io.stdout, io.stderr, io.fs, process, process.spawn`.

## 2. Syntax

The constructs are [spec]: `module`, `fn`, `entry`, typed `let`, `struct`, `enum`, `match`, `type X = semantic T`, `requires:`/`ensures:`/`effects:`, `test`/`case`/`expect`, `move`/`ref`/`mut`, `try`; the exact EBNF is not. Notation: `"x"` terminal, `[ ]` optional, `{ }` repeated, `|` alternatives. A contextual word (§1.3) is the terminal only where written below, and every `ValueName` also matches it.

Grammar error codes: a non-matching token sequence gets exactly one code, the most specific §7.4 code whose condition holds (the lower of two), else the fallback AZ-E0101. Specific: the lexical AZ-E0001 to AZ-E0006 (`;` and `?` included), AZ-E0102 to AZ-E0110, AZ-E0204 (wrong-shape IDENT in a TypeName or ValueName slot), AZ-E0205 (unqualified user variant), AZ-E0311 (invalid pattern, wildcard or nested included), AZ-E0611 (`ref`/`mut`/`move` on a non-place).

```text
file = [ NL ] "module" TypeName NL { use } { item } ;
use = "use" TypeName NL ;
item = ( [ "pub" ] ( fn_decl | struct_decl | enum_decl | type_decl ) | entry_decl | test_decl ) NL ;

fn_decl = "fn" ValueName "(" [ param { "," param } ] ")" "->" type NL clauses block ;
entry_decl = "entry" "main" "(" ")" "->" "ExitCode" NL clauses block ;
param = ValueName ":" type ;
clauses = { "requires" ":" expr NL } { "ensures" ":" expr NL } "effects" ":" effects NL ;
effects = "none" | effect { "," effect } ;
effect = "io" "." ( "stdout" | "stderr" | "fs" ) | "process" [ "." "spawn" ] ;

struct_decl = "struct" TypeName "{" [ field { "," field } ] "}" ;
field = ValueName ":" type ;
enum_decl = "enum" TypeName "{" variant { "," variant } "}" ;
variant = TypeName [ "(" type ")" ] ;
type_decl = "type" TypeName "=" "semantic" type ;
test_decl = "test" ValueName "{" NL { case } "}" ;
case = "case" STRING ":" NL stmt NL { stmt NL } ;

type = TypeName [ "<" type { "," type } ">" ] ;

block = "{" NL { stmt NL } "}" ;
stmt = let_stmt | assign_stmt | if_stmt | while_stmt | for_stmt
  | match_stmt | return_stmt | expect_stmt | expr_stmt ;
let_stmt = "let" [ "mut" ] ( ValueName | "_" ) ":" type "=" value ;
assign_stmt = place "=" value ;
if_stmt = "if" expr block [ "else" ( if_stmt | block ) ] ;
while_stmt = "while" expr block ;
for_stmt = "for" ValueName ":" type "in" place block ;
match_stmt = "match" expr "{" NL arm NL { arm NL } "}" ;
arm = pattern "=>" ( block | return_stmt | assign_stmt | expr_stmt ) ;
pattern = ( TypeName "." TypeName | "Some" | "None" | "Ok" | "Error" ) [ "(" ( ValueName | "_" ) ")" ] ;
return_stmt = "return" [ value ] ;
expect_stmt = "expect" expr ;
expr_stmt = value ;
value = expr | "try" postfix ;
place = ValueName { "." ValueName | "[" expr "]" } ;

expr = operand { binop operand } ; (* structure is assigned by section 3 *)
binop = "*" | "/" | "%" | "+" | "-" | "<<" | ">>" | "&" | "^" | "|"
  | "==" | "!=" | "<" | "<=" | ">" | ">=" | "&&" | "||" ;
operand = { "-" | "!" | "~" } postfix | ( "ref" | "mut" | "move" ) place ;
postfix = primary { "." ValueName [ args ] | "[" expr "]" } ;
primary = literal
  | ValueName [ args ] (* variable, function call, function reference *)
  | type_ref "." TypeName [ "(" expr ")" ] (* enum variant value or constructor *)
  | type_ref "." ValueName args (* static built-in call: Int64.from(x: n) *)
  | ( "Some" | "Ok" | "Error" ) "(" expr ")" | "None"
  | TypeName "{" [ ValueName ":" expr { "," ValueName ":" expr } ] "}" (* struct literal *)
  | "(" expr ")" | "hole" ;
type_ref = TypeName [ "<" type { "," type } ">" ] ;
literal = INT | FLOAT | STRING | "true" | "false" | "(" ")" ;
args = "(" [ arg { "," arg } ] ")" ;
arg = [ ValueName ":" ] expr ;
```

Disambiguation:

- In expressions `TypeName <` always opens type arguments: `List<Token>.empty()` is one primary.
- In the `expr` after `if`, `while` or `match`, `TypeName {` is no struct literal; parenthesize the literal.
- An `arg` starting `ValueName :` is named. Every call of a user function, built-in function, method or `Own<T>.create`/`Shared<T>.create` names all its arguments, in declaration order; a positional argument there is AZ-E0107 (fix: add the parameter names), a missing, unknown, duplicate or misordered name AZ-E0108. Variant constructors and patterns take their payload positionally.
- Struct literals name every field once, in declaration order, else AZ-E0109.
- A bare `ValueName` naming a function, or a bare `Enum.Variant` with a payload, is a converter reference, legal only as the `map_error` argument (§4.6), else AZ-E0319.
- `try` stands only as a `let`'s whole initializer, an assignment's whole right side, `return`'s operand, or a whole expression statement, else AZ-E0105; its operand is the full postfix chain: `try a.b(c: c).map_error(c: E.V)`.
- `expect` only inside a test `case`, and no `return` there, else AZ-E0110.
- `if` and `match` are statements, not expressions.
- `use` takes one TypeName and nothing else, and stands before every item; `pub` precedes only `fn`, `struct`, `enum` and `type`. Any other form is AZ-E0101.

Example [spec: manifesto, valid as written]:

```azri
fn percent(part: Int64, whole: Int64) -> Int64
requires: whole > 0
effects: none
{
    let scaled: Int64 = part * 100
    return scaled / whole
}
```

## 3. Operator precedence

AZRI rejects ambiguity instead of guessing a reading [spec].

### 3.1 Families

All [spec]: arithmetic (binary multiplicative `*` `/` `%`, additive `+` `-`; unary `-`); shift (`<<` `>>`); bitwise (binary `&` `^` `|`; unary `~`); comparison (`==` `!=` `<` `<=` `>` `>=`); logic (binary `&&` `||`; unary `!`).

### 3.2 Rules for one operator chain

A chain is the `operand { binop operand }` sequence at one parenthesis level; a parenthesized expression is one operand [spec].

1. A chain's operators belong to one family; mixing families without parentheses is AZ-E0401, never a silent reading [spec].
2. Arithmetic: the chain splits at `+`/`-` into multiplicative runs, so multiplicative binds tighter [spec]; both levels associate left. In a multiplicative run any operator after `/` is AZ-E0402 [spec], as is any after `%`.
3. Shift: at most one shift operator per chain, else AZ-E0403.
4. Comparison: at most one comparison operator per chain, else AZ-E0403.
5. Bitwise and logic: a chain's operators are all the same one, associating left; `&`, `^`, `|` are mutually incomparable, as are `&&`, `||`: mixing is AZ-E0404.
6. Prefix operators bind tighter than binary ones; postfix (`.`, call, `[ ]`) tighter than prefix.
7. A `!`- or `~`-prefixed operand of another family's binary operator is AZ-E0405; unary `-` is exempt.

### 3.3 Comparable and incomparable pairs

Two binary operators in one chain, by §3.2: of different families, AZ-E0401; both arithmetic, comparable per rule 2; both shift or both comparison, AZ-E0403; both bitwise or both logic, comparable when the same operator, else AZ-E0404.

Readings ([spec]: `*`/`/` before `+`/`-`, and the `/` rule):

```text
a + b * c  reads a + (b * c)
a * b + c  reads (a * b) + c
a - b + c  reads (a - b) + c
a * b / c  reads (a * b) / c
a / b * c  AZ-E0402  fix: (a / b) * c
a / b / c  AZ-E0402  fix: (a / b) / c
a % b * c  AZ-E0402  fix: (a % b) * c
flags & MASK == 0  AZ-E0401  fix: (flags & MASK) == 0
a + 1 < b  AZ-E0401  fix: (a + 1) < b
a & b | c  AZ-E0404  fix: (a & b) | c
a && b || c  AZ-E0404  fix: (a && b) || c
a < b < c  AZ-E0403  no fix
x << 1 << 2  AZ-E0403  fix: (x << 1) << 2
!a == b  AZ-E0405  fix: (!a) == b
(b != 0) && (a > 1)  accepted
```

The fix for AZ-E0401, AZ-E0402, AZ-E0404 and AZ-E0405 (two above are the spec's own examples [spec]) parenthesizes the chain by the conventional binding order, tightest first: prefix, multiplicative, additive, shift, `&`, `^`, `|`, comparison, `&&`, `||`; equal levels associate left. Applying it is an explicit edit. AZ-E0403 on a comparison chain has no fix.

## 4. Types

### 4.1 MVP types

All are [spec] except the `List<T>` and `Dictionary<K, V>` APIs, `Bytes` and `IoError`.

| Type | Meaning |
|---|---|
| `Int32`, `Int64` | two's complement signed integers, 32 and 64 bit |
| `UInt64` | unsigned integer, 0..2^64-1 |
| `Int256`, `UInt256` | two's complement signed integer, 256 bit; unsigned integer, 0..2^256-1; same rules as `Int64` and `UInt64` |
| `Float64` | IEEE 754 binary64 |
| `Bool` | `true` or `false` |
| `String` | immutable UTF-8 byte sequence |
| `Bytes` | owned byte sequence of any bytes, no encoding; grows only by `push` |
| `Unit` | single value `()` |
| `Option<T>` | `Some(T)` or `None`; absence without null or sentinel |
| `Result<T, E>` | `Ok(T)` or `Error(E)` |
| `List<T>` | growable owned sequence, indexed by `Int64` from 0 |
| `Dictionary<K, V>` | owned map, iterated in insertion order |
| `Own<T>` | exclusive heap ownership, no reference count |
| `Shared<T>` | shared ownership with a reference count, read-only |
| `Ref<T>`, `Mut<T>` | temporary read, and mutable, reference |
| struct, enum | user-declared, nominal |
| `type S = semantic B` | a new nominal type with the representation of `B` |
| `ExitCode` | built-in enum `{ Success, Failure }` |
| `IoError` | built-in enum `{ NotFound, PermissionDenied, InvalidUtf8, Other }` |
| `ProcessResult` | built-in struct `{ exit_code: Option<Int64>, signal: Option<Int64>, stdout: Bytes, stderr: Bytes }`, what `run_process` returns (§4.6); its literal and fields are written as a user struct's; `==`, not copy (§4.3) |

An enum variant has zero or one payload type; `T` in `Own<T>` and `Shared<T>` is a struct type; `K` is `Int32`, `Int64`, `UInt64`, `Int256`, `UInt256`, `String`, `Bytes`, `Bool`, a payload-less enum or a semantic type over one. `Option`, `List`, `Own`, `Shared`, `Ref`, `Mut` take 1 type argument, `Result`, `Dictionary` 2. A wrong arity, unknown type or broken argument restriction is AZ-E0317.

### 4.2 Identity, assignability, equality

- Types are identical when their names and type arguments are; user and semantic types are nominal: `type UserId = semantic UInt64` is distinct from `UInt64` and every other semantic type [spec]. A value is assignable to a place or parameter only of identical type, with no subtyping or numeric widening [spec] and no automatic `ref` or dereference at assignment, argument or return; else AZ-E0301.
- `==`/`!=` operands have identical type [spec], else AZ-E0304. Equality and ordering (`<`, `<=`, `>`, `>=`; `String` and `Bytes` bytewise lexicographic, bytes unsigned) need the §4.3 capability, else AZ-E0318. Struct and enum equality compares field by field, or variant then payload; dictionaries, keys and values in any order.

### 4.3 Capabilities

| Type | Copy | `==` | Ordering |
|---|---|---|---|
| integers, `Float64` | yes | yes | yes |
| `Bool`, `Unit`, `ExitCode`, `IoError` | yes | yes | no |
| `String`, `Bytes` | no | yes | yes |
| `Option<T>` / `Result<T, E>` | if all arguments are copy | if all arguments have `==` | no |
| `List<T>`, `Dictionary<K, V>` | no | if `T`, `V` has `==` | no |
| `Own<T>`, `Shared<T>`, `Mut<T>` | no | no | no |
| `Ref<T>` | yes | no | no |
| struct / enum | if every field or payload is copy | if every field or payload has `==` | no |
| semantic `S` over `B` | if `B` is copy | if `B` has `==` | no |

A copy type is duplicated when used by value; any other type moves (§5.5).

### 4.4 Smart pointers and references

- `Own<T>.create(f: e, ...)` [spec] and `Shared<T>.create(f: e, ...)` build a heap `T` from the struct literal's named fields, in declaration order.
- On a `Ref<T>`, `Mut<T>`, `Own<T>` or `Shared<T>` receiver, field access, method calls and indexing reach the `T` inside, one level only; there `.value` [spec] is always the referent `T`, never a field `value`. Operators never dereference: write `r.value == x`.
- Mutation goes through `Mut<T>` and an `Own<T>` in a `let mut`; `Shared<T>` is read-only [spec §12.5], so acyclic. `s.clone()` on a `Shared<T>` makes another handle and increments the count.

### 4.5 Semantic types

`S.from(x: v)` wraps a `v` of exactly type `B`; `s.raw()` unwraps it. Arithmetic and `B`'s methods on `S` are AZ-E0303; equality: §4.3.

```azri
type UserId = semantic UInt64

fn same_user(a: UserId, b: UserId) -> Bool
effects: none
{
    return a == b
}
```

### 4.6 Built-in operations

`I` is any of `Int32`, `Int64`, `UInt64`, `Int256`, `UInt256`. Effects are `none` unless the rule names one. "Mutating" methods need a mutable receiver (§5.5).

| Operation | Result | Rule |
|---|---|---|
| `x.to_string()` on `I`, `Float64`, `Bool` | `String` | integers: decimal digits, a leading `-` when negative; `Bool`: `true`/`false`; `Float64`: exactly the characters of C++ `std::to_chars(first, last, value)`, the plain shortest-round-trip overload, except every NaN is `nan` (never `-nan`); infinities are `inf` and `-inf`. So `1.0`: `1`, `0.1`: `0.1`, `1.0e20`: `1e+20`, `-0.0`: `-0` |
| `Int64.from(x: Int32)`, `Float64.from(x: Int32)`, `Int256.from(x)` from `Int32`, `Int64` or `UInt64`, `UInt256.from(x: UInt64)` | target | lossless widening, the only `from` conversions [spec] |
| `I.checked_from(x)` from another integer type or `Float64` | `Option<I>` | `None` if out of range; floats truncate toward zero; NaN or infinity give `None` |
| `Float64.round_from(x)` from `Int64`, `UInt64`, `Int256` or `UInt256` | `Float64` | rounds to nearest, ties to even |
| `I.wrapping_from(x)` from another integer type | `I` | `x` modulo 2^bits of `I`, read as two's complement when `I` is signed; never panics: `UInt64.wrapping_from(x)` of `Int64` -1 is 18446744073709551615, `Int32.wrapping_from(x)` of `Int64` 4294967301 is 5. `x` of type `I` or `Float64` is AZ-E0301, as for `checked_from` |
| `checked_add`, `checked_sub`, `checked_mul`, `checked_div`, `checked_rem` `(a: I, b: I)`, `checked_neg(a: I)` | `Option<I>` | `None` on overflow or a zero divisor [spec] |
| `wrapping_add`, `wrapping_sub`, `wrapping_mul` `(a: I, b: I)`, `wrapping_neg(a: I)` | `I` | modulo 2^bits [spec] |
| `s.length()` | `Int64` | byte count |
| `s.slice(start: Int64, end: Int64)` | `String` | bytes in [start, end); panics AZ-P0007 unless 0 <= start <= end <= length and both ends are UTF-8 boundaries |
| `s.byte_at(index: Int64)` | `Int64` | the byte at `index`, 0..255 (128 or more is non-ASCII); panics AZ-P0003 unless 0 <= index < length |
| `s.concat(other: String)` | `String` | a new string; `s` is only read |
| `s.clone()` | `String` | copy |
| `s.to_int32()`, `s.to_int64()`, `s.to_uint64()`, `s.to_int256()`, `s.to_uint256()` | `Option<I>` | the whole string matches `-?[0-9]+` (no `-` for `UInt64` and `UInt256`) and the value is in range; else `None` |
| `s.to_float64()` | `Option<Float64>` | the whole string matches `-?[0-9]+(\.[0-9]+)?([eE][+-]?[0-9]+)?`; else `None` |
| `s.split(separator: String)` | `List<String>` | pieces between non-overlapping occurrences, left to right: n occurrences give n+1, empty ones kept; an empty `separator` panics AZ-P0011 |
| `v.join(separator: String)` on `List<String>` | `String` | the elements with `separator` between them; `""` if empty; `v` is only read |
| `s.contains(part: String)`, `s.starts_with(prefix: String)`, `s.ends_with(suffix: String)` | `Bool` | byte-wise; an empty argument gives `true` |
| `s.find(part: String)` | `Option<Int64>` | byte index of the first occurrence; an empty `part` gives `Some(0)` |
| `s.trim()` | `String` | without leading and trailing ASCII space, tab, CR and LF |
| `s.to_bytes()` | `Bytes` | the UTF-8 bytes of `s` |
| `Bytes.empty()`, `b.length()`, `b.clone()` | `Bytes`, `Int64`, `Bytes` | no bytes; byte count; copy |
| `b[i]` | `Int64` | the byte at `i`, 0..255, only read: assigning it, `ref b[i]` and `mut b[i]` are AZ-E0303; panics AZ-P0003 unless 0 <= i < length |
| `b.slice(start: Int64, end: Int64)`, `b.concat(other: Bytes)` | `Bytes` | as on `String`, but `slice` has no UTF-8 boundary rule: it panics AZ-P0007 unless 0 <= start <= end <= length |
| `b.contains(part: Bytes)`, `b.starts_with(prefix: Bytes)`, `b.ends_with(suffix: Bytes)`, `b.find(part: Bytes)` | `Bool`, `Option<Int64>` | as on `String` |
| `b.push(byte: Int64)` | `Unit` | mutating; appends the byte; panics AZ-P0001 unless 0 <= byte <= 255 |
| `Bytes.from_list(items: List<Int64>)`, `b.to_list()` | `Option<Bytes>`, `List<Int64>` | `None` if an item is outside 0..255; one item 0..255 per byte |
| `b.to_utf8()` | `Option<String>` | `Some` of the same bytes when they are UTF-8 (shortest forms, scalars only, as `read_text_file` checks), else `None`; no other `Bytes` operation or byte built-in checks UTF-8 |
| `is_ascii_digit`, `is_ascii_letter`, `is_ascii_space` `(byte: Int64)` | `Bool` | `0`-`9`; `A`-`Z`, `a`-`z`; space, tab, CR, LF (as `trim`); any other value, even negative or above 255, is `false` |
| `List<T>.empty()`, `v.length()` | `List<T>`, `Int64` | element count |
| `v.add(item: T)`, `v.pop()` | `Unit`, `Option<T>` | mutating; `pop` removes the last element |
| `v.insert(index: Int64, item: T)`, `v.remove_at(index: Int64)`, `v.clear()` | `Unit`, `T`, `Unit` | mutating; panics AZ-P0003 unless 0 <= index <= length (`insert`), < length (`remove_at`) |
| `v.contains(item: T)`, `v.index_of(item: T)` | `Bool`, `Option<Int64>` | the first equal element; needs `==` on `T`, else AZ-E0318 |
| `v[i]` | `T` place | `i: Int64`; panics AZ-P0003 if `i < 0` or `i >= length` |
| `Dictionary<K, V>.empty()`, `d.length()`, `d.contains_key(key: K)`, `d.keys()` | `Dictionary<K, V>`, `Int64`, `Bool`, `List<K>` | `keys` copies them in iteration order |
| `d.add(key: K, value: V)`, `d.remove(key: K)`, `d.clear()` | `Unit`, `Option<V>`, `Unit` | mutating; `add` of a present key panics AZ-P0012 |
| `d[key]` | `V` place | `key: K` or `Ref<K>` (the `for key in d` variable); panics AZ-P0013 if `key` is absent, but `d[key] = v` inserts (last) or replaces (in place) |
| `v.clone()`, `d.clone()` | `List<T>`, `Dictionary<K, V>` | a new collection of copies of the elements (keys and values) in the same order; reads `v` or `d`; changing either never changes the other; AZ-E0303 when `T` or `V` holds an `Own<...>` anywhere (field, payload, type argument; not behind a `Shared<T>`, whose copy is another handle), which has one owner |
| `o.is_some()`, `o.is_none()`, `r.is_ok()`, `r.is_error()` | `Bool` | read |
| `o.ok_or(e: E)` | `Result<T, E>` | consumes `o` [spec] |
| `r.map_error(c)` | `Result<T, F>` | consumes `r`; `c` is an `Enum.Variant` whose payload type is exactly `E` (`F` is that enum), or the name of a function with one parameter of type `E`, return type `F` and `effects: none`; anything else is AZ-E0319 [spec: explicit conversion] |
| `e.name()` on any enum | `String` | the variant name [spec] |
| `Own<T>.create(...)`, `Shared<T>.create(...)` | handle | §4.4 |
| `p.clone()` on `Shared<T>` | `Shared<T>` | increments the count |
| `S.from(x: B)`, `s.raw()` | `S`, `B` | §4.5 |
| `print(text: String)` | `Unit` | `io.stdout`; writes `text` then LF (`azri` puts stdout and stderr in binary mode on Windows: LF, never CRLF) |
| `print_error(text: String)` | `Unit` | `io.stderr`; writes `text` then LF |
| `read_text_file(path: String)` | `Result<String, IoError>` | `io.fs`; reads the whole file |
| `write_text_file(path: String, text: String)` | `Result<Unit, IoError>` | `io.fs`; creates or truncates the file |
| `args()` | `List<String>` | `process`; the program arguments, without the program name (§8.1) |
| `read_stdin()` | `Result<String, IoError>` | `process`; the whole standard input to its end, bytes unchanged (Windows reads it in binary mode: CRLF stays CRLF, Ctrl-Z is data); `Ok("")` when it is empty or closed, and on every later call; `Error(IoError.InvalidUtf8)` when it is not UTF-8, `Error(IoError.Other)` when reading fails. `azri run` reads its own stdin, `azri mcp`'s `run` tool its `stdin` argument, `azri test` none |
| `panic(message: String)` | `Unit` | panics AZ-P0006; ends control flow for AZ-E0312 and AZ-E0313 |
| `exit(code: Int32)` | `Unit` | `process`; flushes stdout and stderr, then ends the program with exit code `code` (§6.1); panics AZ-P0014 unless 0 <= code <= 255; ends control flow for AZ-E0312 and AZ-E0313 |
| `x.sqrt()`, `x.floor()`, `x.ceil()`, `x.trunc()`, `x.round()`, `x.abs()`, `x.exp()`, `x.ln()`, `x.log10()`, `x.log2()`, `x.sin()`, `x.cos()`, `x.tan()`, `x.asin()`, `x.acos()`, `x.atan()` on `Float64` | `Float64` | bit for bit the C `<cmath>` `sqrt`, `floor`, `ceil`, `trunc`, `round` (halves away from zero, unlike `round_from`), `fabs`, `exp`, `log`, `log10`, `log2`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan` of the build platform; never panics: NaN and infinities follow IEEE 754 as C gives them |
| `x.pow(y: Float64)`, `y.atan2(x: Float64)`, `x.rem(y: Float64)` | `Float64` | C `pow(x, y)`, `atan2(y, x)` (the receiver is `y`), `fmod(x, y)` (the sign of `x`) |
| `x.is_nan()`, `x.is_infinite()`, `x.is_finite()` | `Bool` | NaN; an infinity; neither |
| `x.to_bits()`, `Float64.from_bits(bits: UInt64)` | `UInt64`, `Float64` | the IEEE 754 binary64 bit pattern of `x` as held (sign, exponent, fraction; a NaN keeps its payload; `-0.0` gives `0x8000000000000000`); the value with exactly that pattern, so `Float64.from_bits(bits: x.to_bits())` is bit-identical to `x`, NaNs included |
| `x.to_string_fixed(digits: Int64)`, `x.to_string_exponent(digits: Int64)`, `x.to_string_general(precision: Int64)` | `String` | exactly C `snprintf` with `%.*f`, `%.*e`, `%.*g` and that precision (`%.14g` is `to_string_general(precision: 14)`), NaN and infinities spelled as the build platform's C library does; panics AZ-P0007 unless 0 <= argument <= 1000 |
| `from_code_point(code: Int64)` | `Option<String>` | the UTF-8 string of the one Unicode scalar `code`; `None` for a negative `code`, a surrogate D800-DFFF or one above 10FFFF |
| `s.code_points()` | `List<Int64>` | the Unicode scalars of `s` in order; `from_code_point` of each, concatenated, is `s` |
| `env_var(name: String)` | `Option<String>` | `process`; the environment variable's value; `None` when it is unset, `name` is empty or holds `=` or NUL, or the value is not UTF-8 (Windows reads the UTF-16 environment) |
| `now_unix_millis()`, `monotonic_nanos()` | `Int64` | `process`; wall-clock milliseconds since 1970-01-01 UTC; nanoseconds of a steady clock from an unspecified start, never decreasing within a run |
| `file_exists(path: String)` | `Bool` | `io.fs`; a file or directory is at `path` |
| `remove_file(path: String)`, `rename_file(from: String, to: String)`, `append_text_file(path: String, text: String)`, `create_dir(path: String)` | `Result<Unit, IoError>` | `io.fs`; `remove_file` deletes a file (a directory is `Error(IoError.Other)`); `rename_file` moves `from` to `to`, replacing a file `to`; `append_text_file` writes `text` at the end, creating the file; `create_dir` makes one directory in an existing parent (an existing `path` is `Error(IoError.Other)`) |
| `list_dir(path: String)` | `Result<List<String>, IoError>` | `io.fs`; the entry names, without `.` and `..`, sorted bytewise; a `path` that is no directory is `Error(IoError.Other)`, a name that is not UTF-8 `Error(IoError.InvalidUtf8)`. Every `io.fs` built-in: a missing path or parent is `Error(IoError.NotFound)`, denied access `Error(IoError.PermissionDenied)`, a path holding NUL `Error(IoError.Other)` before any system call (`file_exists`: `false`), any other failure `Error(IoError.Other)`; none panics |
| `read_file_bytes(path: String)` | `Result<Bytes, IoError>` | `io.fs`; `read_text_file` without the UTF-8 check |
| `write_file_bytes(path: String, data: Bytes)`, `append_file_bytes(path: String, data: Bytes)` | `Result<Unit, IoError>` | `io.fs`; as `write_text_file` and `append_text_file`, the bytes exactly |
| `read_stdin_bytes()` | `Bytes` | `process`; `read_stdin` without the UTF-8 check, and the same one read: the first call of either reads the input, every later one is empty; empty when the input is empty, closed or reading fails |
| `write_stdout(data: Bytes)`, `write_stderr(data: Bytes)` | `Unit` | `io.stdout`, `io.stderr`; writes `data` exactly, no LF |
| `run_process(program: String, args: List<String>, input: Bytes)` | `Result<ProcessResult, IoError>` | `process.spawn`; runs `program` with `args` and waits for it to end, with no shell between: a `program` without a path separator is found on `PATH` (Windows: `PATH` only, never the current directory, with `.exe` added when it has no extension; a `.bat` or `.cmd` file, its name's trailing dots and spaces dropped as Windows drops them, and a name holding `:` are `Error(IoError.Other)`, as `cmd.exe` would run it). `input` is written to its standard input, which is then closed; its stdout and stderr are read whole while it runs, so it never waits on a full pipe. `exit_code` is `Some(code)` when it exited (Windows: the 32-bit exit code, 0..4294967295), `signal` is `Some(n)` when POSIX signal `n` ended it; the other is `None`. The child inherits the environment and only its three pipes (POSIX: `posix_spawnp`, with glibc 2.34 or later; on another libc a descriptor the host holds without close-on-exec stays open in the child; Windows: `CreateProcessW`, arguments quoted by the MSVCRT rules). An empty or missing `program` is `Error(IoError.NotFound)`, any other failure to start `Error(IoError.Other)`, a NUL in `program` or an argument `Error(IoError.Other)` before any system call; none panics. `args` and `input` are only read |

## 5. Static semantics

The checker enforces this section; a program with any error never runs, in any mode [spec §6.7].

### 5.1 Program structure and names

- A file is one module whose first item is `module Name` [spec], `Name` being the file stem with each `_`-separated part capitalized (`word_count.azr`: `WordCount`), else AZ-E0106.
- Program (M1): the file a command names, its root, plus every module it reaches through `use` lines, all in the root's directory; `use Ledger` names `ledger.azr` (toolchain §8.1). A missing module file is AZ-E0207 (fix: the single module file within edit distance 2), and so is a module file present only under another letter case (`Tally.azr` for `use Tally`), on every platform alike, in a directory of at most 4096 entries (toolchain §7.4); a `use` cycle, a module using itself included, is AZ-E0209 at the `use` line that closes it. A file checked on its own (MCP) keeps its `use` lines unresolved, and `pub` has no effect there.
- An item of another module is written only qualified, `M.x`: `Ledger.post(...)`, `Ledger.Journal`, `Ledger.Journal { ... }`, `Ledger.Kind.Income` in expressions and patterns, `Ledger.Amount.from(x: v)`; there is no unqualified import, alias or wildcard. Only `pub` items (`fn`, `struct`, `enum`, `type`) are visible outside their module, with every field and variant of a `pub` struct or enum; `M.x` naming a private item is AZ-E0208, with the definition's `file:line`. Loading a module runs nothing. `run` and `test` link every module into one program: `M.f` is the one `f` of `M`, a type of another module is the same type at run time, and `test` runs every module's cases, dependencies first (toolchain §8.1).
- In a module of a program, an unqualified name that only used modules declare stays AZ-E0201, or AZ-E0317 in a type position, with the same fixes: qualify it, when exactly one used module declares it `pub`; and for `M.x` that the used module `M` does not declare, the single `pub` item of `M` within edit distance 2. A second `use` of one module, or a top-level type named like a used module, is AZ-E0202; a `use` whose module no qualified name of the file names is AZ-E0210 (fix: delete the line). In a module other than the root, a `pub` signature, field, payload or semantic base naming a private type of the module is AZ-E0211, and `entry main` is AZ-E0212.
- Types, effects, contracts and ownership work across modules as within one file: a call of `M.f` is checked against `f`'s `pub` signature, and its diagnostics also give the definition's `file:line`. A `pub` function of a used module is reachable for AZ-W0001; the size limits stay per file (§5.7).
- Namespaces: types (structs, enums, semantic and built-in types) and values (functions, built-in functions, parameters, locals, pattern binders).
- Scope: a top-level item, the whole file in any order; a local, from its declaration to its block's end; a binder, its arm.
- Every name resolves statically: no string-based calls, runtime imports or monkeypatching [spec §6.3]. An unresolved name, field, method or variant is AZ-E0201 (fix: the real-index candidate within edit distance 2, if exactly one) [spec: suggestions only from the real index]. An integer free function of §4.6 (`checked_*`, `wrapping_*`) called as a method of an integer (`x.wrapping_sub(b: y)`) or as a type-qualified operation of an integer type (`Int64.wrapping_add(a: x, b: y)`) is AZ-E0322 instead (fix: the free call `wrapping_sub(a: x, b: y)`, when the argument count fits).
- A duplicate item, field, variant, parameter or case label is AZ-E0202.
- No shadowing: a local, parameter or binder reusing the name of a visible local, parameter or binder, a top-level item, or a built-in function (§1.3) is AZ-E0203.
- User variants are written `Enum.Variant` in expressions and patterns (`Some`, `None`, `Ok`, `Error` unqualified), else AZ-E0205 (fix: qualify, when exactly one enum declares it).
- A naming-shape (§1.2) violation is AZ-E0204 (fix: rename every occurrence in the file, if the new name collides with nothing).
- `entry main` is not a value and cannot be called.

### 5.2 Typing

- Every expression has exactly one static type known at compile time; no `any`/dynamic type [spec].
- Every `let` states its type [spec], else AZ-E0104 (fix: insert the computed type when determinable). Functions state parameter and return types [spec G2], `-> Unit` when returning nothing.
- No implicit conversions: `Int32` to `Int64`, integer to float and number to string are explicit (§4.6) [spec]. A mismatch is AZ-E0301 (fix: insert `ref ` when `Ref<T>` was expected and a place of type `T` given, else wrap in the lossless `from` (§4.6) or, for a semantic wrap, `S.from(...)`, else none).
- Conditions of `if` and `while`, `requires`, `ensures`, `expect`, and operands of `&&`, `||`, `!` must be `Bool`, no truthiness [spec], else AZ-E0302, never AZ-E0303.
- Operand types, else AZ-E0303: arithmetic, two operands of one integer type or `Float64`; `%`, integers only; unary `-`, a signed integer or `Float64`; `&`, `|`, `^`, two operands of one integer type, unary `~`, any integer type (§6.2); shifts, `UInt64` or `UInt256` only, the shift amount of the shifted value's type: on a signed integer AZ-E0303 has a note naming `UInt64.wrapping_from(x: v)` (`UInt256` for `Int256`) and no fix, since a signed `>>` is arithmetic in C, logical in Lua. Equality and ordering: §4.2. `String` has no `+`; use `concat`.
- Expected-type sources for literals (§1.4) and constructors: the `let` annotation; the assigned place's type; the callee's parameter type; the declared return type for `return`; the field type in struct literals and `create`; the payload type for variant constructors; the element type for `add`; `Int64` (a dictionary's `K`) for index, `slice` and `byte_at` arguments; for a binary operator, the other operand's type when determinable without context, else the whole arithmetic expression's expected type; for `checked_*`/`wrapping_*`, the first argument whose type is determinable. Never a method receiver (§1.4).
- A call supplies exactly the declared parameters, else AZ-E0308.
- A `hole` takes its expected type like a literal (§1.4), else AZ-E0306. As the last statement of a function body it stands for the rest: the return type is expected and control flow ends. In `requires:`/`ensures:`, or as any other statement, it is AZ-E0112. It uses no place and adds no effect. `check` lists each hole (AZ-H0001); `run` and `test` refuse it (AZ-E0111).
- Returns: a `Unit` function may use a bare `return` or fall off the end; a non-`Unit` function must end in a returning statement on every path, else AZ-E0312. Returning: `return`, `panic(...)`, `exit(...)`, a block containing a returning statement, an `if` with `else` whose every branch returns, a `match` whose every arm returns; never `while` or `for`. A statement after a returning one in its block is AZ-E0313 (fix: delete it).
- An expression statement must have type `Unit`, else AZ-E0314 (fix: `let _: T = expr`, destroying the value at the statement's end).
- `match` [spec: over enums, `Option` and `Result`]: the scrutinee must be an enum, `Option` or `Result`; a pattern naming another enum, a binder on a payload-less variant or none on a payload variant is AZ-E0311. Every variant appears exactly once, no wildcard arm: missing is AZ-E0309, duplicate AZ-E0310 (fix: delete the later arm). Binders of a copy scrutinee are copies; a non-copy scrutinee must be a temporary, `move x` (binders own) or `ref x` (binders are `Ref<P>`), else AZ-E0602. `match r` on a `Ref<E>`/`Mut<E>` is AZ-E0311 (fix: insert `ref `).
- `try e` [spec: propagation only when error types match]: `e` is `Result<T, E>` in a function returning `Result<U, E>` with identical `E`, or `Option<T>` in one returning `Option<U>`; its value is `T`, else it returns `Error(err)` or `None` at once. A different `E` is AZ-E0315 (fix: append `.map_error(c: Enum.Variant)` when exactly one variant of the function's error enum has payload type `E`); a non-`Result`/`Option` operand, or a kind unlike the return type, AZ-E0316.

```azri
// Token, LexError and tokenize are declared as in examples/calculator.azr
enum AppError { Lex(LexError), Empty }

fn parse_all(text: Ref<String>) -> Result<List<Token>, AppError>
effects: none
{
    // without .map_error this line is AZ-E0315
    let tokens: List<Token> = try tokenize(text: text).map_error(c: AppError.Lex)
    return Ok(move tokens)
}
```

### 5.3 Effects

- Every function and `entry` declares `effects:` (`none`, `io.stdout`, `io.stderr`, `io.fs`, `process`, `process.spawn`) [spec], else AZ-E0102 (fix: insert the computed set). `process.spawn` (starting another program, `run_process`) is an effect of its own: `process` does not imply it.
- A body's effects (those of every function it calls and built-in it uses, §4.6) must be declared [spec], else AZ-E0501 (fix: add in canonical order, replacing `none`); an unused declared one is AZ-E0502 (fix: remove it, or write `none` if nothing remains).
- An unknown or duplicate effect, `none` with another, or a non-canonical order (§1.8 L11) is AZ-E0503 (fix: delete or reorder). Clause order is `requires:`, `ensures:`, `effects:`, else AZ-E0103 (fix: reorder).
- Effects are compile-time only, without runtime handlers [spec §12.1]. A test case body may use `io.stdout`, `io.stderr`, `io.fs`, not `process` or `process.spawn` (AZ-E0501), so it never calls `args()`, `exit(...)` or `run_process(...)`.

### 5.4 Contracts

- `requires: e` and `ensures: e` take `Bool` expressions checked at runtime in every mode (§6.4); an unproven precondition is never assumed true [spec]. They may read parameters and call only functions and built-ins with effects `none`, else AZ-E0504.
- In `ensures`, `result` is the return value; in `requires`, or in `ensures` of a `Unit` function, it is AZ-E0320.

### 5.5 Ownership and moves

No GC, no lifetime annotations, no ownership system beyond these rules [spec §6.4].

- Copy types (§4.3) are duplicated when used by value; all other values move [spec].
- Consuming positions: a `let` initializer; an assignment's right side; a call argument; a struct literal or `create` field; a variant, `Some`, `Ok` or `Error` payload; a `return` operand; the `add` and `insert` arguments; the receiver of `ok_or` and `map_error`. A non-copy place there is written `move place` [spec], else AZ-E0602, but `return name` of a whole local, by-value parameter or owned binder moves implicitly [spec]. Temporaries (call results, literals, constructors, struct literals) move without `move`. Fix: insert `move ` if that creates no AZ-E0601, or append `.clone()` for `String`, `Bytes`, `Shared<T>`, and a `List` or `Dictionary` that `clone()` accepts (§4.6); else none.
- An argument that a built-in only reads (`print`, `print_error`, `panic`, `read_text_file`, `write_text_file`, the other `io.fs` built-ins, `env_var`, `concat`, the other `String` operations of §4.6, `contains`, `index_of`, `contains_key`) is a read: a place needs no `move`.
- A `Mut<T>` variable is never moved or copied but reborrowed with `mut p`; passing it bare is AZ-E0602 (fix: insert `mut `).
- `move` needs a whole local, by-value parameter or owned binder of non-reference type, inside a loop one declared in its innermost body, else AZ-E0603, as is `move` of a `for` variable, a `match ref` binder (no fix) or a copy type (fix: delete `move `).
- Use after move [spec rule 3]: a forward data-flow pass marks a variable *maybe moved* after a `move` on any path; joins merge marks, loops iterate to a fixed point. Reading, `ref`, `mut` or `move` of a maybe-moved variable is AZ-E0601. Assigning a `let mut` variable re-initializes it; each execution of a `let`, and each iteration's `for` variable, is fresh, initialized and unmarked.
- Read positions never move: operator operands, receivers of non-consuming methods, the base of a field access or index, `ref`/`mut` operands, conditions, `expect`.
- Assignment, a mutating method, or `mut place` needs a mutable root: a `let mut` local, a `Mut<T>` variable, or an `Own<T>` in a `let mut` (by-value parameters are immutable), else AZ-E0604 (fix: insert `mut ` after the root's `let`). Writing through `Ref<T>` or `Shared<T>` is AZ-E0605.

### 5.6 References: the local rule of spec §12.5(a)

- `ref place` gives `Ref<T>`, `mut place` `Mut<T>`, `T` being the place's type [spec]; a non-place operand is AZ-E0611.
- On a `Mut<U>` variable, `mut p` gives `Mut<U>` and `ref p` `Ref<U>`. `ref p` on a `Ref<U>` variable is AZ-E0612 (`Ref` is copy: write `p`; fix deletes `ref `) except as a `match` scrutinee; `mut` on a `Ref<U>` is AZ-E0605.
- Placement [spec rule 1]: `Ref<T>`/`Mut<T>` are only parameter, local `let` and `for` variable types; as a struct field, enum payload, return type, or any type argument (including `Ref<Ref<T>>`) they are AZ-E0606.
- No rebinding [spec §12.5]: assigning a whole `Ref`/`Mut` variable is AZ-E0610 (no fix), as is declaring one `let mut` (fix deletes `mut `).
- A place's root is its leading variable; when it is itself a `Ref` or `Mut`, it is locked.
- Live range: a `let`-bound `Ref`/`Mut`, from its `let` to the end of the last statement of its block containing a use of it (a use in a nested block or loop extends to the whole containing statement); an unbound reference (argument or receiver), until its call returns, because no call result holds a reference (AZ-E0606), so one in an `if`/`while` condition or a `match` scrutinee ends before the bodies; a `for`'s `Ref` to its collection, the whole `for`; `match ref x`, the whole `match`.
- Derived references: a reference derived from a reference variable `r` copies `r` (`let s: Ref<T> = r`) or is `ref`/`mut` of a place rooted at `r` (`mut r`, `ref r`, `ref r.a`, `ref r[i]`). While it is live, so is `r`: for `r`'s live range only, each use of it counts, transitively, as a use of `r` through it, never as AZ-E0607/AZ-E0608 on `r`.
- Whole-variable lock [spec §12.5(a)]: while a `Ref` rooted at `x` is live, `x` may be read and `ref`'d, but assigning `x` or any part of it, moving it, `mut x`, or a mutating method on it is AZ-E0607. While a `Mut` rooted at `x` is live, any use of `x` not through that `Mut` is AZ-E0608. `ref s.a` locks all of `s`, with no per-field splitting [spec]. A conditional reference locks both sources [spec] (inexpressible in the MVP).
- The AZ-E0607/AZ-E0608 fix moves the offending statement S to just after the statement U holding the reference's last use, only if S and U share a block, S precedes U, and no statement from S through U mentions S's root except through the reference [spec: a ready fix].
- `for` is read-only [spec]: in `for x: Ref<T> in c`, `c` is a place of type `List<T>`, `Ref<List<T>>` or `Mut<List<T>>`, or likewise `Dictionary<T, V>`, whose keys it visits in insertion order, else AZ-E0321; another loop-variable type is AZ-E0301. Mutating `c` in the body is AZ-E0607; change elements by index in a `while`.
- Same-call exclusivity [spec rule 4]: in a call C that takes `mut` of root `x` (a `mut x...` argument, or a mutating method's receiver), another mention of `x` in an argument or the receiver of C is AZ-E0609, reported instead of AZ-E0608, unless it is a read that leaves no reference into `x` live while C runs (§6.1: arguments are evaluated before the call), namely: (a) a read whose value is copied: the read place's type is a copy type that is not a reference (`Bool`, the integer types, `Float64`, `Unit`, an enum without payloads; not `Ref`/`Mut`/`Shared`), including inside a struct or enum literal that is an argument of C (`st.toks.add(item: Token { t: t, line: st.lineno })`, `v.add(item: v[0])`); or (b) any read, or `ref`, nested inside another call or method call made while evaluating C's arguments (`v.add(item: v.length())`, `st.name.clone()`): that call returns a value (no call result holds a reference, AZ-E0606), so its references end before C runs. Still AZ-E0609: `ref x...` or `mut x...` as an argument of C (`f(a: mut v, b: ref v)`); a place of `x` passed directly to C as a by-reference argument (a user `Ref`/`Mut` parameter or a built-in's read-only argument), or as a receiver C only reads; a move or consume of any part of `x`; any `mut x` or mutating method on `x` nested in C's arguments. The message names the root, `` `mut st` together with another use of `st` in one call ``, at the other use, with a note at the `mut` operand or receiver.

```azri
fn first_then_add(values: Mut<List<Int32>>, extra: Int32) -> Int32
requires: values.length() > 0
effects: none
{
    let first: Ref<Int32> = ref values[0]
    values.add(item: extra) // AZ-E0607: `values` is locked while `first` is live
    return first.value
}
```

### 5.7 Entry, tests and policy limits

- `azri run` needs exactly one `entry main() -> ExitCode` [spec]; more than one entry (any command), or none (for `run`), is AZ-E0701.
- `test name { case "label": ... }` declares tests [spec]; `name` must be a declared function, else AZ-E0206; each case body is its own scope. A test block without a case, or a case without `expect`, is AZ-E0703, as a pass requires that something executed [spec §6.8].
- At most 800 lines per file (AZ-E0704) and 80 `stmt` occurrences, nested included, per function or case body (AZ-E0705), both configurable compiler policy [spec §6.8].
- A function reachable neither from `entry` nor from a test (via calls or converter references) gets warning AZ-W0001 (fix: delete it) [spec §6.3: a diagnostic].

## 6. Dynamic semantics

The P1 executor is a bytecode VM; later native and JIT modes must match this section exactly [spec §6.7].

### 6.1 Execution and evaluation order

- `azri run` checks the program fully, then calls `main`; `ExitCode.Success` exits 0, `ExitCode.Failure` 1.
- `exit(code: c)` (§4.6) ends the program at once from any function: stdout and stderr are flushed, so everything printed before it stays, and `azri run` exits with c; like a panic it runs no destructor (§6.5). A c outside 0..255 panics AZ-P0014 instead (exit code 4). Codes 2 and 3 coincide with the CLI's own usage-error and diagnostics codes (toolchain §8.2): as with any program, a caller cannot tell them apart.
- Calls are strict, with fresh parameters and locals; recursion is allowed; call depth beyond 10,000 frames panics AZ-P0009.
- Only `azri mcp` limits instructions: AZ-P0010 after 100,000,000 (§7.5).
- Evaluation is strictly left to right: operands; call arguments as written (declaration order for named ones); a receiver before its arguments; struct literal fields as written; an index's base before the index. `&&` and `||` short-circuit.
- Assignment: (1) the target's index and field subexpressions left to right, (2) the right side, (3) destroy the old value, (4) store the new one. A `let` evaluates its initializer, then binds.

### 6.2 Arithmetic

- Integer `+`, `-`, `*` overflow panics AZ-P0001 in every mode and build, release included [spec].
- `/` truncates toward zero; `%` takes the dividend's sign; a zero divisor panics AZ-P0002; `MIN / -1`, `MIN % -1`, `-MIN` panic AZ-P0001.
- `&`, `^`, `|` and `~` work on the two's complement bits of any integer type and give that type, so they never panic: on `Int64`, `-1 & 255` is 255, `~0` is -1, MIN `^` -1 is MAX. Shifts take `UInt64` or `UInt256` (§5.2): a shift amount of the bit width (64, 256) or more panics AZ-P0008; `<<` drops bits shifted out; `>>` is logical. `Int256` and `UInt256` follow every other rule of this section as `Int64` and `UInt64` do, with MIN -2^255 and 2^bits 2^256.
- `wrapping_*` computes modulo 2^bits; `checked_*` returns `None` wherever the plain operator would panic (§4.6) [spec].
- `Float64` is IEEE 754 binary64, round-to-nearest-even, never panicking: division by zero yields an infinity or NaN; `==` and every ordering are false with NaN. No semantics-changing flags exist [spec].

### 6.3 Panic

- A panic is a structured abort of the whole process, with no unwinding and no destructors [spec].
- Buffered stdout is flushed, then one report goes to stderr: code, message, source span, call stack innermost first (one JSON object with `--json`); exit code 4 (§8.2). Under `azri test` a panic aborts the whole run.
- The JSON report is one §7.3 object on one line: severity `panic`, no `fix`, `notes` one per frame, innermost first, message `at <function>`, span the panic site (innermost) or call site (callers), exactly the text report's frames.

```text
panic[AZ-P0002]: calc.azr:12:20-12:25: division by zero
  at divide calc.azr:12:20
  at main calc.azr:30:5
```

### 6.4 Runtime contracts

- After the arguments are bound, each `requires` is evaluated in order; a `false` one panics AZ-P0004 [spec: runtime contracts].
- After the return value is computed, before any local is destroyed, each `ensures` is evaluated in order with `result` bound; a `false` one panics AZ-P0005.
- Contracts are checked identically in every mode [spec].

### 6.5 Destruction

- RAII covers every owned value: at each block exit its locals are destroyed in reverse declaration order [spec], skipping moved variables (a runtime moved flag covers conditional moves).
- Temporaries are destroyed at the end of their statement in reverse creation order. `return` destroys the locals of every enclosing block, innermost first, after the return value and `ensures` checks. Struct fields go in reverse declaration order, list elements last to first.
- `Own<T>` destroys its `T`, then frees it; `Shared<T>` decrements its count and destroys the `T` at zero [spec].
- Destruction runs on normal and `Result` error exits, never on a panic [spec] or an `exit(...)` (§6.1). There are no user-defined destructors.

## 7. Diagnostics

### 7.1 Codes, severities, spans

- A code is `AZ-`, a severity letter and four digits: `E`, an error, blocks `check`, `run` and `test`; `W`, a warning, never changes the exit code; `P` is a runtime panic (§7.5). A `note` is a code-less related span attached to a diagnostic.
- A released code keeps its meaning and is never reused [spec §13].
- `H` is a hole task (§5.2): listed by `check`, never an error.
- A span has the file path as given on the command line, 0-based byte offsets `start` and `end` (exclusive), and 1-based `line`, `column`, `end_line`, `end_column` (columns in bytes); text form `path:line:column-end_line:end_column`.
- Diagnostics are sorted by `start`, then code; at most 100 are printed, then `note: N more diagnostics not shown`.

### 7.2 Machine-applicable fixes

- A diagnostic carries at most one fix: a title and text edits `{span, replacement}` (insertion: empty span; deletion: empty replacement).
- Edits do not overlap, are sorted by `start`, refer to the original bytes, and apply all or none. A fix is offered only if applying it removes that diagnostic; each fix has a conformance test.
- Fixes come only from real indexed names and computed types [spec §6.3]. A fix is a proposal `azri` never applies implicitly [spec §1].

### 7.3 Output formats

Text is the default (one diagnostic below); `--json` prints one JSON object per line instead, with the keys shown last (spans as in §7.1). Both go to stderr.

```text
error[AZ-E0501]: calc.azr:9:5-9:17: undeclared effect io.stdout (print)
  note: calc.azr:7:10-7:14: effects declared here
  fix: declare io.stdout
{"code","severity","message","span":{"file","start","end","line","column","end_line","end_column"},"notes":[{"message","span"}],"fix":{"title","edits":[{"span","replacement"}]}}
```

### 7.4 Catalog of MVP checker diagnostics — in Docs/reference/azri-toolchain.md §7.4

### 7.5 Runtime panic codes — in Docs/reference/azri-toolchain.md §7.5

## 8. CLI contract — in Docs/reference/azri-toolchain.md §8

## 9. Out of scope for the MVP

The checker rejects these constructs (AZ-E0101, AZ-E0201, AZ-E0006 or AZ-E0317), never silently accepting them; these commands are usage errors (exit 2).

- [spec]: generics beyond the built-in `Option`, `Result`, `List`, `Dictionary`, `Own`, `Shared`, `Ref`, `Mut` (no user-declared generic structs, enums or functions); interfaces, dynamic dispatch, concurrency and async, including `Mutex` and `Shared<Mutex<T>>` (P5); JIT (P5) and native code, `azri build --native` (P4); packages, search paths, `azri publish` (modules of one directory are §5.1); refinement types, static contract proving; reading and writing `.azrn` (P2b); a standard library beyond §4.6, such as `Path`, file metadata, HTTP (only a minimal IO/Process part).
- `Weak<T>`, `Raw<T>`, `unsafe`; closures and function values other than the `map_error` converter reference; user methods (`impl`), `if`/`match` as expressions, `break`/`continue`, wildcard and nested patterns, a character type, compound assignment, list literals. `azri mcp` (P2a, `Docs/reference/azri-mcp.md`) serves no resources, prompts or transport but stdio.
