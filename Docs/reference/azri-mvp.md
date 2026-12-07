# AZRI MVP Language Reference

Status: normative target for phase P1 (RM-2026-00002), dated 2026-12-07. None of it is implemented yet. Every P1 card implements part of this file; a card that changes behavior updates this file in the same card.

Sources: `Docs/specs/2026-12-07-azri-v0.2-design.md` (called "the spec": §2 G11, §6.3-§6.7, §12.5, §13) and `Docs/AZRI_MANIFESTO.md`. The manifesto's examples are conceptual; where this file fixes an exact form, this file is the contract.

Tags: `[spec]` marks a rule taken from the spec or the manifesto. `[proposal]` marks a choice the spec leaves open, made here as the stricter option; the owner may change it. Some `[spec]` rules are spec hypotheses that P3 measures: mandatory `let` types, mandatory effects, operator families, the local reference rule, and canonical text. Their alternative arms are later checker toggles and are not part of this MVP.

Conventions: AZRI code appears in `azri` fences. Grammar, command lines, diagnostics and program output appear in `text` fences. "Error AZ-Ennnn" means a compile-time diagnostic (§7). "Panic AZ-Pnnnn" means the runtime abort of §6.3.

Files: AZRI source files use the extension `.azr` [spec]. The human annotation sidecar of `name.azr` is `name.azrn`. The compiler never reads it during check, run or test [spec]; its syntax belongs to P2b [spec].

## 1. Lexical grammar

The lexical grammar is [proposal] unless a rule is tagged otherwise, because spec §11 leaves the keyword list and the exact grammar to the builder.

### 1.1 Source text

- A source file is UTF-8 [spec] without a byte-order mark [proposal]. Invalid UTF-8 or a BOM is AZ-E0001.
- Outside string literals and comments, only ASCII may appear [spec]. Any other character is AZ-E0002. So are the ASCII characters `;` `$` `@` `#` `?` `'` `` ` `` `\` [proposal].
- A line ends with LF. A CR, a tab outside string literals, and trailing spaces are layout violations (§1.8) [proposal].

### 1.2 Identifiers

- `IDENT = [A-Za-z_][A-Za-z0-9_]*`. Only ASCII identifiers exist [spec].
- `TypeName = [A-Z][A-Za-z0-9]*` names modules, structs, enums, variants, semantic types and built-in types [proposal].
- `ValueName = [a-z][a-z0-9_]*` names functions, parameters, locals, fields, pattern binders and test targets [proposal].
- The single character `_` is the discard token, not an identifier [proposal].
- An IDENT of any other shape (`myValue`, `My_Type`, `_x`) is AZ-E0204 [proposal].

### 1.3 Keywords and reserved names

Keywords (28), never usable as identifiers [proposal]:

```text
module fn entry struct enum type semantic test case expect let mut ref move
if else while for in match return try requires ensures effects true false result
```

- Reserved words have no MVP meaning and cannot be identifiers: `break continue loop hole unsafe interface impl async await as pub use import self const static where` [proposal]. Using a keyword or reserved word as an identifier is AZ-E0006.
- Contextual words are ordinary ValueNames everywhere except in two places [proposal]:
  - the words `none io stdout stderr fs process`, inside an `effects:` clause;
  - `main`, after `entry`.
- Built-in type names cannot be declared again: `Int32 Int64 UInt64 Float64 Bool String Unit Option Result Vector Own Shared Ref Mut ExitCode IoError`. The same holds for the reserved `Weak Raw Mutex` and for the constructors `Some None Ok Error`. Declaring one of these names is AZ-E0202 [proposal].
- Exactly these 16 built-in functions of §4.6 occupy the value namespace [proposal]: `checked_add checked_sub checked_mul checked_div checked_rem checked_neg wrapping_add wrapping_sub wrapping_mul wrapping_neg print print_error read_text_file write_text_file args panic`. A top-level item with one of these names is AZ-E0202. A local, parameter or binder with one is AZ-E0203 (§5.1).
- No other built-in name is a value [proposal]. Methods (every `x.name(...)` row of §4.6, such as `length`, `slice`, `byte_at`, `concat`, `clone`, `to_string`, `push`, `pop`) and type-qualified operations (`from`, `checked_from`, `round_from`, `empty`, `create`) are looked up only after a `.` on their receiver or type. They never collide with a declared name, so `let length: Int64 = text.length()` in `examples/calculator.azr` is legal.

### 1.4 Literals

```text
INT     = "0" | nonzero { digit } | "0x" hex { hex } | "0b" bin { bin } ;
FLOAT   = ( "0" | nonzero { digit } ) "." digit { digit } [ ( "e" | "E" ) [ "+" | "-" ] digit { digit } ] ;
STRING  = '"' { strchar | escape } '"' ;
escape  = "\" ( '"' | "\" | "n" | "t" | "r" | "0" | "u{" hex [hex] [hex] [hex] [hex] [hex] "}" ) ;
BOOL    = "true" | "false" ;
UNIT    = "(" ")" ;
```

Lexical rules:

- `strchar` is any Unicode scalar value except `"`, `\`, LF and CR. String literals carry full Unicode [spec].
- A leading zero (`007`), an empty `0x`/`0b`, `.5`, and a numeric literal followed directly by an IDENT character (`12ab`) are all AZ-E0005 [proposal].
- After a decimal INT, a `.` followed by a digit continues a FLOAT; a `.` followed by an identifier-start character ends the INT, so `5.to_string` is INT, `.`, IDENT; a `.` followed by anything else (`1.`, `1.)`) is AZ-E0005 [proposal].
- A string literal must close on the same line it opens. An unclosed one is AZ-E0003 [proposal].
- An unknown escape, or a `\u{...}` that is not a Unicode scalar value (a surrogate, or above 10FFFF), is AZ-E0004 [proposal].
- There are no character literals, raw strings, digit separators or literal suffixes [proposal].

Literal typing. A literal never converts a typed value; it is a constant whose type is fixed once, as follows [spec: no implicit conversion; mechanism proposal]:

- `true`/`false` have type `Bool`. A STRING literal has type `String`. `()` has type `Unit`. A FLOAT literal has type `Float64` [proposal].
- An INT literal has no type of its own. It takes the expected type from §5.2, which must be `Int32`, `Int64` or `UInt64` [proposal].
  - If the expected type is `Float64`, that is AZ-E0307. For a decimal literal its fix appends `.0`; hex and binary literals get no machine fix. Any other expected type is AZ-E0301.
  - If no expected type exists, that is AZ-E0306.
- The value must fit the type: two's complement for `Int32`/`Int64`, and 0..2^64-1 for `UInt64`. Hex and binary literals are read as non-negative values [proposal].
- A prefix `-` whose whole operand is a bare INT literal, with no postfix after it, forms one negative constant with it, so `-2147483648` fits `Int32` [proposal].
- Postfix binds tighter than prefix (§3.2 rule 6), so `-5.to_string()` parses as `-(5.to_string())`: a unary `-` on a `String`, which is AZ-E0303 with the fix `(-5).to_string()` [proposal]. Independently, the literal receiver `5` has no expected type and is AZ-E0306 in either spelling (§5.2); bind the value to a typed local first.
- A value outside the range is AZ-E0305. So is a negative `UInt64` constant, and a FLOAT literal that rounds to infinity [proposal].
- The constructors `Some(x)`, `None`, `Ok(x)` and `Error(x)` take their full type from the expected type in the same way. With no expected type, they are AZ-E0306 [proposal].

```azri
let small: Int32 = -2147483648
let mask: UInt64 = 0xFF
let ratio: Float64 = 1.0
let found: Option<Int64> = None
```

### 1.5 Comments

- `//` starts a comment that runs to the end of the line [proposal].
- There are no block comments and no doc comments [proposal]. Explanatory text belongs in `.azrn`, not in the source [spec].

### 1.6 Operators and punctuation

```text
+  -  *  /  %  &  |  ^  ~  <<  >>  ==  !=  <  <=  >  >=  &&  ||  !
=  ->  =>  (  )  {  }  [  ]  ,  :  .  _
```

- Tokens are formed by maximal munch over the tokens above plus the invalid token `--` [proposal]. So `--x` lexes as `--` followed by `x`, never as two prefix `-`.
- `--` is never valid [proposal]. It is AZ-E0101. When an operand follows (one `{ "-" | "!" | "~" } postfix` unit, §2), the fix replaces the `--` token with `- -` (a space between), so `a--b` becomes `a - -b` and `---x` becomes `- - -x`; when no operand follows (`x--`) no fix is offered. For error recovery the parser reads `--` as two `-` tokens. Two prefix minuses are printed by the formatter as `-(-x)` (§1.8).
- In type-argument position, `>>` is split into two `>` tokens [proposal].
- These do not exist: `;`, compound assignment (`+=`), `++`, `?`, `::`, `..` [proposal]. Writing one is AZ-E0101, or AZ-E0002 for `;` and `?`.

### 1.7 Line structure

- The lexer emits an `NL` token at each line end where the nesting depth of `(` and `[` is zero [proposal].
- Consecutive `NL` tokens collapse into one. Blank lines and comment-only lines produce no extra `NL` [proposal].
- Inside `(` `)` and `[` `]`, a line end is whitespace. Braces do not suppress `NL` [proposal].
- Consequences [proposal]:
  - `else` must stay on the line of the preceding `}`.
  - A statement may continue onto another line only inside parentheses or brackets.

### 1.8 Canonical layout

The only acceptable layout is the formatter's output [spec]. `azri fmt` produces it. Any byte difference between the file and the formatter's output is AZ-E0007, whose fix replaces the whole file with the formatted text [proposal]. The formatter keeps the token sequence, the literal spellings, the parentheses and the comments; it changes only whitespace and line breaks, with one exception: a prefix `-` whose operand starts with another prefix `-` gets one parenthesis pair, so `- -x` prints as `-(-x)` and the formatter never emits `--` (§1.6). It is idempotent. All the following rules are [proposal]:

- L1. LF line endings; no tabs outside strings; no trailing spaces. The file ends with exactly one LF.
- L2. Line 1 is `module Name`. Exactly one blank line follows it and separates consecutive top-level items. There are no blank lines inside any item.
- L3. Indentation is 4 spaces per level. A level opens with each `{` that ends a line, and also with the body of a test `case`.
- L4. `fn` and `entry` items: the header line `fn name(a: T, b: U) -> R`; then each clause on its own line at the item's indentation; then `{` alone on a line, the body, and `}` alone on a line.
- L5. Struct declarations, enum declarations and struct literals sit on one line, written as `Name { a: T, b: U }`, with one space inside each brace. An empty one is written `Name {}`.
- L6. `if`, `while`, `for`, `match`, `test` and `case` headers end their line with ` {` (with `:` for `case`). The two `else` forms are `} else {` and `} else if c {`.
- L7. Each match arm is on its own line, as `Pattern => statement`, or as `Pattern => {` followed by the block lines and `}`.
- L8. Spacing: one space each side of every binary operator and of `=`, `=>`, `->`; one space after `,` and `:` unless the line ends there, none before them; no space just inside `( )` or `[ ]`; no space between a function, method, constructor or type name and the `(` of its arguments or parameters, or before the `[` of an index; none around `.`, or around `<` and `>` in type arguments; none between a unary `-`, `!`, `~` and its operand (a `-` before another `-` takes the parentheses above instead); one space after the keywords `ref`, `mut`, `move`, `try`, `return`, `expect`, `let`, `if`, `while`, `for`, `in`, `match`.
- L9. Each statement occupies exactly one line, and the formatter joins continuation lines. Lines have no length limit.
- L10. A comment either takes its own line at the current indentation or follows code after exactly one space. In both cases `//` is followed by one space. A comment found inside a one-line form (L5), or inside parentheses or brackets, moves to its own line above the enclosing statement or item.
- L11. Effects are listed in canonical order: `io.stdout, io.stderr, io.fs, process`.

## 2. Syntax

The EBNF below is [proposal], since spec §11 leaves the exact grammar to the builder. The constructs it expresses are [spec]:

- `module`, `fn`, `entry`;
- `let` with a type, `struct`, `enum`, `match`, `type X = semantic T`;
- the `requires:`/`ensures:`/`effects:` clauses;
- `test`/`case`/`expect`, `move`/`ref`/`mut`, and `try`.

Notation: `"x"` is a terminal; `[ ]` means optional, `{ }` means repeated, and `|` separates alternatives.

Grammar error codes [proposal]. Every token sequence that does not match gets exactly one code:

- The most specific catalog code (§7.4) whose stated condition holds wins. The specific codes are the lexical codes AZ-E0001 to AZ-E0006 (including `;` and `?`), AZ-E0102 to AZ-E0110, AZ-E0204 for an IDENT of the wrong shape in a TypeName or ValueName slot, AZ-E0205 for an unqualified user variant, AZ-E0311 for an invalid pattern (including a wildcard or nested pattern), and AZ-E0611 for `ref`/`mut`/`move` applied to a non-place.
- When two specific codes hold for the same tokens, the lower code wins.
- AZ-E0101 is the fallback, used only when no specific code applies.

```text
file        = [ NL ] "module" TypeName NL { item } ;
item        = ( fn_decl | entry_decl | struct_decl | enum_decl | type_decl | test_decl ) NL ;

fn_decl     = "fn" ValueName "(" [ param { "," param } ] ")" "->" type NL clauses block ;
entry_decl  = "entry" "main" "(" ")" "->" "ExitCode" NL clauses block ;
param       = ValueName ":" type ;
clauses     = { "requires" ":" expr NL } { "ensures" ":" expr NL } "effects" ":" effects NL ;
effects     = "none" | effect { "," effect } ;
effect      = "io" "." ( "stdout" | "stderr" | "fs" ) | "process" ;

struct_decl = "struct" TypeName "{" [ field { "," field } ] "}" ;
field       = ValueName ":" type ;
enum_decl   = "enum" TypeName "{" variant { "," variant } "}" ;
variant     = TypeName [ "(" type ")" ] ;
type_decl   = "type" TypeName "=" "semantic" type ;
test_decl   = "test" ValueName "{" NL { case } "}" ;
case        = "case" STRING ":" NL stmt NL { stmt NL } ;

type        = TypeName [ "<" type { "," type } ">" ] ;

block       = "{" NL { stmt NL } "}" ;
stmt        = let_stmt | assign_stmt | if_stmt | while_stmt | for_stmt
            | match_stmt | return_stmt | expect_stmt | expr_stmt ;
let_stmt    = "let" [ "mut" ] ( ValueName | "_" ) ":" type "=" value ;
assign_stmt = place "=" value ;
if_stmt     = "if" expr block [ "else" ( if_stmt | block ) ] ;
while_stmt  = "while" expr block ;
for_stmt    = "for" ValueName ":" type "in" place block ;
match_stmt  = "match" expr "{" NL arm NL { arm NL } "}" ;
arm         = pattern "=>" ( block | return_stmt | assign_stmt | expr_stmt ) ;
pattern     = ( TypeName "." TypeName | "Some" | "None" | "Ok" | "Error" ) [ "(" ( ValueName | "_" ) ")" ] ;
return_stmt = "return" [ value ] ;
expect_stmt = "expect" expr ;
expr_stmt   = value ;
value       = expr | "try" postfix ;
place       = ValueName { "." ValueName | "[" expr "]" } ;

expr        = operand { binop operand } ;          (* structure is assigned by section 3 *)
binop       = "*" | "/" | "%" | "+" | "-" | "<<" | ">>" | "&" | "^" | "|"
            | "==" | "!=" | "<" | "<=" | ">" | ">=" | "&&" | "||" ;
operand     = { "-" | "!" | "~" } postfix | ( "ref" | "mut" | "move" ) place ;
postfix     = primary { "." ValueName [ args ] | "[" expr "]" } ;
primary     = literal
            | ValueName [ args ]                              (* variable, function call, function reference *)
            | type_ref "." TypeName [ "(" expr ")" ]          (* enum variant value or constructor *)
            | type_ref "." ValueName args                     (* static built-in call: Int64.from(x) *)
            | ( "Some" | "Ok" | "Error" ) "(" expr ")" | "None"
            | TypeName "{" [ ValueName ":" expr { "," ValueName ":" expr } ] "}"   (* struct literal *)
            | "(" expr ")" ;
type_ref    = TypeName [ "<" type { "," type } ">" ] ;
literal     = INT | FLOAT | STRING | "true" | "false" | "(" ")" ;
args        = "(" [ arg { "," arg } ] ")" ;
arg         = [ ValueName ":" ] expr ;
```

Disambiguation rules [proposal]:

- In expression position, `TypeName <` always opens a type-argument list. `Vector<Token>.empty()` is therefore one primary.
- In the `expr` directly after `if`, `while` or `match`, `TypeName {` is not a struct literal; parenthesize the literal instead. This keeps `if x == y {` unambiguous.
- An `arg` beginning `ValueName :` is a named argument. User functions and `Own<T>.create`/`Shared<T>.create` take named arguments only, in declaration order. Every other built-in takes positional arguments only. Breaking the form rule is AZ-E0107; a missing, unknown, duplicate or misordered name is AZ-E0108 [proposal].
- Struct literals name every field once, in declaration order. Anything else is AZ-E0109 [proposal].
- A bare `ValueName` naming a function, and a bare `Enum.Variant` whose variant carries a payload, are converter references. They are legal only as the argument of `map_error` (§4.6). Elsewhere they are AZ-E0319 [proposal].
- `try` may appear only in four places [proposal]:
  - as the whole initializer of a `let`;
  - as the whole right side of an assignment;
  - as the operand of `return`;
  - as a whole expression statement.
  Its operand is the full postfix chain: `try a.b(c).map_error(E.V)`. Any other position is AZ-E0105.
- `expect` is legal only inside a test `case`, and `return` is not legal there. Either violation is AZ-E0110 [proposal].
- `if` and `match` are statements, not expressions [proposal].

Example in the MVP subset [spec: manifesto example, valid as written]:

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

AZRI rejects ambiguity instead of guessing a reading [spec]. ParseAtlas 0052, summarized in spec §6.6, measured the alternative: a full precedence table silently picks one reading in 56,484 of 119,280 cases where grammars disagree, and incomparable pairs reject exactly those cases with no false rejection. That measurement covers only `+ - * /`; extending the rule to the other families is the spec's hypothesis, measured in P3 [spec].

### 3.1 Families

- Arithmetic [spec]:
  - binary: multiplicative `*` `/` `%`; additive `+` `-`;
  - unary: `-`.
- Shift [spec]: `<<` `>>`.
- Bitwise [spec]:
  - binary: `&` `^` `|`;
  - unary: `~`.
- Comparison [spec]: `==` `!=` `<` `<=` `>` `>=`.
- Logic [spec]:
  - binary: `&&` `||`;
  - unary: `!`.

### 3.2 Rules for one operator chain

A chain is the `operand { binop operand }` sequence at one parenthesis level. A parenthesized expression counts as a single operand [spec].

1. All operators in a chain belong to one family. Mixing families without parentheses is AZ-E0401, never a silent reading [spec].
2. Arithmetic [spec]:
   - Split the chain at `+`/`-` into multiplicative runs. Multiplicative binds tighter than additive.
   - Both levels associate to the left [proposal].
   - Within one multiplicative run, any operator after a `/` is AZ-E0402 [spec]. So is any operator after a `%` [proposal].
3. Shift: a chain has at most one shift operator. More is AZ-E0403 [proposal].
4. Comparison: a chain has at most one comparison operator. More is AZ-E0403 [proposal].
5. Bitwise and logic: every operator in the chain must be the same operator, which then associates to the left. `&`, `^` and `|` are mutually incomparable, and so are `&&` and `||`. Mixing them is AZ-E0404 [proposal].
6. Prefix operators bind tighter than every binary operator, and postfix (`.`, call, `[ ]`) binds tighter than prefix [proposal].
7. An operand prefixed by `!` or `~` must not be an operand of a binary operator from a different family; that is AZ-E0405. Unary `-` is exempt [proposal].

### 3.3 Comparable and incomparable pairs

Two binary operators in one chain:

| first \ second | Arithmetic | Shift | Bitwise | Comparison | Logic |
|---|---|---|---|---|---|
| Arithmetic | comparable per rule 2 | AZ-E0401 | AZ-E0401 | AZ-E0401 | AZ-E0401 |
| Shift | AZ-E0401 | AZ-E0403 | AZ-E0401 | AZ-E0401 | AZ-E0401 |
| Bitwise | AZ-E0401 | AZ-E0401 | same operator: comparable; else AZ-E0404 | AZ-E0401 | AZ-E0401 |
| Comparison | AZ-E0401 | AZ-E0401 | AZ-E0401 | AZ-E0403 | AZ-E0401 |
| Logic | AZ-E0401 | AZ-E0401 | AZ-E0401 | AZ-E0401 | same operator: comparable; else AZ-E0404 |

Within arithmetic [spec for the `*`/`/` vs `+`/`-` order and the `/` rule; proposal for `%` and associativity]:

```text
a + b * c          reads a + (b * c)
a * b + c          reads (a * b) + c
a - b + c          reads (a - b) + c
a * b / c          reads (a * b) / c
a / b * c          AZ-E0402   fix: (a / b) * c
a / b / c          AZ-E0402   fix: (a / b) / c
a % b * c          AZ-E0402   fix: (a % b) * c
flags & MASK == 0  AZ-E0401   fix: (flags & MASK) == 0
a + 1 < b          AZ-E0401   fix: (a + 1) < b
a & b | c          AZ-E0404   fix: (a & b) | c
a && b || c        AZ-E0404   fix: (a && b) || c
a < b < c          AZ-E0403   no fix
x << 1 << 2        AZ-E0403   fix: (x << 1) << 2
!a == b            AZ-E0405   fix: (!a) == b
(b != 0) && (a > 1)   accepted
```

Fix construction for AZ-E0401, AZ-E0402, AZ-E0404 and AZ-E0405 [proposal; the two `[spec]` fixes are the spec's own examples]:

- The fix parenthesizes the chain by this conventional binding order, tightest first: prefix, multiplicative, additive, shift, `&`, `^`, `|`, comparison, `&&`, `||`. Equal levels associate to the left.
- Applying the fix is an explicit edit, so the reading is still chosen visibly.
- AZ-E0403 on a comparison chain has no fix.

## 4. Types

### 4.1 MVP types

| Type | Meaning | Tag |
|---|---|---|
| `Int32`, `Int64` | two's complement signed integers, 32 and 64 bit | [spec] |
| `UInt64` | unsigned integer, 0..2^64-1 | [spec] |
| `Float64` | IEEE 754 binary64 | [spec] |
| `Bool` | `true` or `false` | [spec] |
| `String` | immutable UTF-8 byte sequence | [spec] |
| `Unit` | single value `()` | [spec] |
| `Option<T>` | `Some(T)` or `None`; absence without null or sentinel | [spec] |
| `Result<T, E>` | `Ok(T)` or `Error(E)` | [spec] |
| `Vector<T>` | growable owned sequence, indexed by `Int64` from 0 | [spec] type; [proposal] API |
| `Own<T>` | exclusive heap ownership, no reference count | [spec] |
| `Shared<T>` | shared ownership with a reference count, read-only | [spec] |
| `Ref<T>` | temporary read reference | [spec] |
| `Mut<T>` | temporary mutable reference | [spec] |
| struct, enum | user-declared, nominal | [spec] |
| `type S = semantic B` | a new nominal type with the representation of `B` | [spec] |
| `ExitCode` | built-in enum `{ Success, Failure }` | [spec] |
| `IoError` | built-in enum `{ NotFound, PermissionDenied, InvalidUtf8, Other }` | [proposal] |

Restrictions on types:

- An enum variant carries zero or one payload type [proposal].
- `T` in `Own<T>` and `Shared<T>` must be a struct type [proposal].
- Generic arity is fixed: `Option`, `Vector`, `Own`, `Shared`, `Ref` and `Mut` take 1 argument, and `Result` takes 2. A wrong arity, an unknown type, or a broken argument restriction is AZ-E0317 [proposal].

### 4.2 Identity, assignability, equality

- Two types are identical when they have the same name and identical type arguments. User types and semantic types are nominal: `type UserId = semantic UInt64` is a type distinct from `UInt64` and from every other semantic type [spec].
- A value of type `S` is assignable to a place or parameter of type `T` only when `S` is identical to `T` [spec].
  - There is no subtyping and no numeric widening [spec].
  - There is no automatic `ref` or dereference at assignment, argument or return [proposal].
  - A mismatch is AZ-E0301.
- `==` and `!=` require two operands of identical type [spec]; differing types are AZ-E0304. The type must also support equality per §4.3, or it is AZ-E0318.
- Struct and enum equality compares field by field, or variant then payload [proposal].
- `<`, `<=`, `>` and `>=` are defined only on the integer types, `Float64` and `String`, the latter compared bytewise lexicographically [proposal]. On any other type they are AZ-E0318.

### 4.3 Capabilities

| Type | Copy | `==` | Ordering |
|---|---|---|---|
| integers, `Float64` | yes | yes | yes |
| `Bool`, `Unit`, `ExitCode`, `IoError` | yes | yes | no |
| `String` | no | yes | yes |
| `Option<T>` / `Result<T, E>` | if all arguments are copy | if all arguments have `==` | no |
| `Vector<T>` | no | if `T` has `==` | no |
| `Own<T>`, `Shared<T>`, `Mut<T>` | no | no | no |
| `Ref<T>` | yes | no | no |
| struct / enum | if every field or payload is copy | if every field or payload has `==` | no |
| semantic `S` over `B` | if `B` is copy | if `B` has `==` | no |

All rows are [proposal]. A copy type is duplicated when used by value; any other type moves (§5.5).

### 4.4 Smart pointers and references

- `Own<T>.create(f: e, ...)` and `Shared<T>.create(f: e, ...)` build a heap `T`. They take the struct literal's named fields, in declaration order [spec: manifesto `Own<Image>.create()`; exact form proposal].
- On a receiver of type `Ref<T>`, `Mut<T>`, `Own<T>` or `Shared<T>`, field access, method calls and indexing apply to the `T` inside. This auto-dereference goes one level only [proposal].
- `.value` denotes the referenced `T` itself [spec: manifesto `first.value`]. On these four types it always means the referent, never a struct field named `value` [proposal].
- Operators never dereference: write `r.value == x` [proposal].
- Mutation goes through `Mut<T>` and through an `Own<T>` held in a `let mut` binding. `Shared<T>` is read-only [spec §12.5].
- `s.clone()` on a `Shared<T>` makes another handle and increments the count [proposal]. Because `Shared<T>` is read-only, it cannot form cycles in the MVP [proposal].

### 4.5 Semantic types

- `S.from(x)` wraps an `x` whose type is exactly `B`, and `s.raw()` unwraps it again [proposal].
- A semantic type supports only `==` and `!=`, and only when `B` does; otherwise `==` is AZ-E0318. Ordering on a semantic type is always AZ-E0318 (§4.2, §4.3). Arithmetic and `B`'s methods are AZ-E0303 [proposal].

```azri
type UserId = semantic UInt64

fn same_user(a: UserId, b: UserId) -> Bool
effects: none
{
    return a == b
}
```

### 4.6 Built-in operations

Every entry has `effects: none` unless the effects column says otherwise [proposal]. `I` stands for any of `Int32`, `Int64`, `UInt64`. Methods marked "mutating" need a mutable receiver (§5.5).

| Operation | Result | Effects | Rule |
|---|---|---|---|
| `x.to_string()` on `I`, `Float64`, `Bool` | `String` | none | integers: decimal digits, with a leading `-` when negative; `Bool`: `true`/`false`; `Float64`: exactly the characters written by C++ `std::to_chars(first, last, value)`, the plain shortest-round-trip overload, except that every NaN is written `nan` (never `-nan`); infinities are `inf` and `-inf`. Examples: `1.0` gives `1`, `0.1` gives `0.1`, `1.0e20` gives `1e+20`, `-0.0` gives `-0` |
| `Int64.from(x: Int32)`, `Float64.from(x: Int32)` | target | none | lossless widening, the only `from` conversions [spec: manifesto `Int64.from`] |
| `I.checked_from(x)` from another integer type or `Float64` | `Option<I>` | none | `None` if out of range; floats truncate toward zero, and NaN or infinity give `None` |
| `Float64.round_from(x)` from `Int64` or `UInt64` | `Float64` | none | rounds to nearest, ties to even |
| `checked_add`, `checked_sub`, `checked_mul`, `checked_div`, `checked_rem` taking `(a: I, b: I)`, and `checked_neg(a: I)` | `Option<I>` | none | `None` on overflow or a zero divisor [spec] |
| `wrapping_add`, `wrapping_sub`, `wrapping_mul` taking `(a: I, b: I)`, and `wrapping_neg(a: I)` | `I` | none | modulo 2^bits [spec] |
| `s.length()` | `Int64` | none | byte count |
| `s.slice(start: Int64, end: Int64)` | `String` | none | bytes in [start, end); panics AZ-P0007 unless 0 <= start <= end <= length and both ends fall on UTF-8 boundaries |
| `s.byte_at(index: Int64)` | `Int64` | none | the byte value at `index`, in 0..255 (128 or more is a non-ASCII byte); panics AZ-P0003 unless 0 <= index < length |
| `s.concat(other: String)` | `String` | none | a new string; `s` itself is only read |
| `s.clone()` | `String` | none | copy |
| `s.to_int32()`, `s.to_int64()`, `s.to_uint64()` | `Option<I>` | none | the whole string matches `-?[0-9]+`, with no `-` for `UInt64`, and the value is in range; otherwise `None` |
| `s.to_float64()` | `Option<Float64>` | none | the whole string matches `-?[0-9]+(\.[0-9]+)?([eE][+-]?[0-9]+)?`; otherwise `None` |
| `Vector<T>.empty()` | `Vector<T>` | none | an empty vector |
| `v.length()` | `Int64` | none | element count |
| `v.push(x: T)` | `Unit` | none | mutating |
| `v.pop()` | `Option<T>` | none | mutating; removes the last element |
| `v[i]` | `T` place | none | `i: Int64`; panics AZ-P0003 if `i < 0` or `i >= length` |
| `o.is_some()`, `o.is_none()`, `r.is_ok()`, `r.is_error()` | `Bool` | none | read |
| `o.ok_or(e: E)` | `Result<T, E>` | none | consumes `o` [spec: manifesto] |
| `r.map_error(c)` | `Result<T, F>` | none | consumes `r`. The converter `c` is either an `Enum.Variant` whose payload type is exactly `E` (then `F` is that enum), or the name of a function with one parameter of type `E`, return type `F`, and `effects: none`. Anything else is AZ-E0319 [spec: explicit conversion; form proposal] |
| `e.name()` on any enum | `String` | none | the variant name [spec: manifesto] |
| `Own<T>.create(...)`, `Shared<T>.create(...)` | handle | none | see §4.4 |
| `p.clone()` on `Shared<T>` | `Shared<T>` | none | increments the count |
| `S.from(x: B)`, `s.raw()` | `S`, `B` | none | see §4.5 |
| `print(text: String)` | `Unit` | `io.stdout` | writes `text` then LF |
| `print_error(text: String)` | `Unit` | `io.stderr` | writes `text` then LF |
| `read_text_file(path: String)` | `Result<String, IoError>` | `io.fs` | reads the whole file |
| `write_text_file(path: String, text: String)` | `Result<Unit, IoError>` | `io.fs` | creates or truncates the file |
| `args()` | `Vector<String>` | `process` | program arguments (§8.1) |
| `panic(message: String)` | `Unit` | none | panics AZ-P0006; ends control flow for AZ-E0312 and AZ-E0313 |

## 5. Static semantics

The checker enforces everything in this section. A program with any error never runs, in any mode [spec §6.7].

### 5.1 Program structure and names

- One file is one module whose first item is `module Name` [spec]. `Name` is the file stem with each `_`-separated part capitalized (`calculator.azr` gives `Calculator`, `word_count.azr` gives `WordCount`); a missing or mismatched module line is AZ-E0106; the MVP has no imports [proposal].
- Two namespaces exist: types (structs, enums, semantic types, built-in types) and values (functions, built-in functions, parameters, locals, pattern binders) [proposal].
- Top-level items are visible throughout the file in any order; a local is visible from its declaration to the end of its block; a binder inside its arm [proposal].
- Every name resolves statically; there are no string-based calls, runtime imports or monkeypatching [spec §6.3]. An unresolved name, field, method or variant is AZ-E0201. Its fix replaces the name with the single candidate at edit distance at most 2 in the real index; with zero or several candidates there is no fix [spec: suggestions only from the real index; distance proposal].
- A duplicate item, field, variant, parameter or case label is AZ-E0202 [proposal].
- No shadowing: a local, parameter or binder may not reuse the name of a visible local, parameter or binder, a top-level item, or one of the 16 built-in functions listed in §1.3, else AZ-E0203 [proposal]. Built-in method names are not values, so they never collide (§1.3).
- User enum variants are always qualified as `Enum.Variant` in expressions and patterns; `Some`, `None`, `Ok`, `Error` stay unqualified. An unqualified user variant is AZ-E0205; the fix qualifies it when exactly one enum declares that variant [proposal].
- Naming shapes follow §1.2. Violations are AZ-E0204; the fix renames every occurrence in the file when the converted name collides with nothing [proposal].
- `entry main` is not a value and cannot be called [proposal].

### 5.2 Typing

- Every expression has exactly one static type known at compile time; there is no `any`/dynamic type [spec].
- Every `let` states its type [spec]; a missing type is AZ-E0104, whose fix inserts the computed type when determinable. Every function states parameter and return types; one that returns nothing declares `-> Unit` [spec G2; `Unit` proposal].
- No implicit conversions: `Int32` to `Int64`, integer to float, number to string are explicit only (§4.6) [spec]. A mismatch is AZ-E0301. Its fix inserts `ref ` when `Ref<T>` was expected and a place of type `T` given; else wraps the expression in the lossless `from` (§4.6) or in `S.from(...)` for a semantic wrap; else none.
- `Bool` only: conditions of `if` and `while`, `requires`, `ensures`, `expect`, and the operands of `&&`, `||`, `!`; there is no truthiness [spec]. Any other type there is AZ-E0302, never AZ-E0303.
- Operand types [proposal]; anything else is AZ-E0303. Arithmetic: two operands of the same integer type or `Float64`; `%` integer-only; unary `-` signed integer or `Float64`. Bitwise and shift: `UInt64` only, shift amount `UInt64`. Logic operands: AZ-E0302 above. Equality and ordering: §4.2 (AZ-E0304, AZ-E0318). `String` has no `+`; use `concat`.
- Expected-type sources for literal typing (§1.4) and constructors [proposal]: the `let` annotation; the assigned place's type; the callee's parameter type; the declared return type for `return`; the field type in struct literals and `create`; the payload type for variant constructors; the element type for `push`; `Int64` for index, `slice` and `byte_at` arguments; for a binary operator, the other operand's type when determinable without context, else the expected type of the whole arithmetic expression; for `checked_*`/`wrapping_*`, the first argument whose type is determinable. A method receiver is not an expected-type source, so an INT literal receiver (`5.to_string()`) is AZ-E0306. `to_string()` on such a receiver still has type `String`, so checking continues outside it.
- Calls supply exactly the declared parameters; a wrong count is AZ-E0308.
- Returns [proposal]. A `Unit` function may use a bare `return` or fall off the end; a non-`Unit` function must end in a returning statement on every path, else AZ-E0312. A statement *returns* when it is `return` or a `panic(...)` call, a block with a returning statement, an `if` with `else` whose every branch returns, or a `match` whose every arm returns; `while` and `for` never do. A statement after a returning one in the same block is AZ-E0313; the fix deletes it.
- An expression statement must have type `Unit`; discarding another value is AZ-E0314 [proposal]. The fix rewrites it as `let _: T = expr`, which destroys the value at the end of the statement.
- `match` [spec: over enums, `Option` and `Result`; the rest proposal]. The scrutinee must be an enum, `Option` or `Result`; a pattern naming another enum, a binder on a payload-less variant, or a missing binder on a payload variant is AZ-E0311. Each variant appears exactly once and there is no wildcard arm: a missing variant is AZ-E0309, a duplicate AZ-E0310 (fix: delete the later arm). Binders of a copy scrutinee are copies. A non-copy scrutinee must be a temporary or `move x` (binders own the payloads) or `ref x` (each binder is `Ref<P>`), else AZ-E0602.
- `try e` [spec: propagation only when error types match; exact form proposal]. `e` is `Result<T, E>` in a function returning `Result<U, E>` with identical `E`, or `Option<T>` in a function returning `Option<U>`; its value is `T`, otherwise it returns `Error(err)` or `None` at once. A different `E` is AZ-E0315, whose fix appends `.map_error(Enum.Variant)` when exactly one variant of the function's error enum has payload type `E`. A non-`Result`/`Option` operand, or a kind different from the return type, is AZ-E0316.

```azri
// Token, LexError and tokenize are declared as in examples/calculator.azr
enum AppError { Lex(LexError), Empty }

fn parse_all(text: Ref<String>) -> Result<Vector<Token>, AppError>
effects: none
{
    // without .map_error this line is AZ-E0315: LexError is not AppError
    let tokens: Vector<Token> = try tokenize(text: text).map_error(AppError.Lex)
    return Ok(move tokens)
}
```

### 5.3 Effects

- Every function and every `entry` declares `effects:` [spec]; a missing clause is AZ-E0102, whose fix inserts `effects:` with the computed set. The MVP effects are `none`, `io.stdout`, `io.stderr`, `io.fs`, `process` [spec].
- A body's effect set is the union of the effects of every function it calls and every built-in it uses (§4.6). Each must be declared, else AZ-E0501 [spec]; the fix adds it in canonical order, replacing `none`.
- Each declared effect must be used, else AZ-E0502; the fix removes it, or writes `none` when nothing remains [proposal].
- An unknown effect name, a duplicate, `none` combined with another effect, or a non-canonical order (§1.8 L11) is AZ-E0503; the fix deletes or reorders [proposal].
- Clause order is `requires:`, then `ensures:`, then `effects:`; otherwise AZ-E0103, whose fix reorders the lines [proposal].
- Effects exist only at compile time; there are no runtime handlers [spec §12.1]. A test case body may use `io.stdout`, `io.stderr` and `io.fs` but not `process` (AZ-E0501) [proposal].

### 5.4 Contracts

- `requires: e` and `ensures: e` take `Bool` expressions and are checked at runtime in every mode (§6.4); an unproven precondition is never assumed true [spec].
- They may read parameters and call only functions and built-ins with effects `none`; any other call is AZ-E0504 [proposal].
- Inside `ensures`, the keyword `result` denotes the return value; `result` anywhere else, or in a `Unit` function, is AZ-E0320 [proposal].

### 5.5 Ownership and moves

There is no GC, no lifetime annotation and no separate ownership system beyond these rules [spec §6.4].

- Value semantics is the default: copy types (§4.3) are duplicated when used by value [proposal]; all other values move [spec].
- Consuming positions [proposal]: a `let` initializer; an assignment's right side; a call argument; a struct literal or `create` field; a variant, `Some`, `Ok` or `Error` payload; a `return` operand; the argument of `push`; the receiver of `ok_or` and `map_error`.
- In a consuming position a non-copy place must be written `move place`, else AZ-E0602 [spec: manifesto `move image`]. Exception: `return name` of a whole local or by-value parameter moves implicitly [spec: manifesto `return processor`]. Temporaries (call results, literals, constructors, struct literals) move without `move` [proposal]. The fix inserts `move ` when that creates no AZ-E0601, or appends `.clone()` for `String` and `Shared<T>`; else none.
- A `Mut<T>` variable is never moved or copied; reborrow it with `mut p`. Passing it bare is AZ-E0602, fix: insert `mut ` [proposal].
- `move` needs a whole local or by-value parameter of non-reference type, and inside a loop one declared within that same innermost loop body; else AZ-E0603. `move` of a copy type is AZ-E0603 too, with the fix deleting `move ` [proposal].
- Use after move [spec rule 3]: a forward data-flow pass over the control-flow graph marks a variable *maybe moved* after a `move` on any path; joins merge marks and loops iterate to a fixed point. Reading, `ref`, `mut` or `move` of a maybe-moved variable is AZ-E0601. Assigning a new value to a `let mut` variable re-initializes it, and each execution of a `let` (and each iteration's `for` variable) is a fresh, initialized variable: no mark carries over from a previous iteration [proposal].
- Read positions never move [proposal]: operator operands, receivers of non-consuming methods, the base of a field access or index, `ref`/`mut` operands, conditions, `expect`.
- Assignment, a mutating method, or `mut place` needs a mutable root: a `let mut` local, a `Mut<T>` variable, or an `Own<T>` held in a `let mut`. By-value parameters are immutable. Otherwise AZ-E0604, fix: insert `mut ` after the root's `let`. Writing through `Ref<T>` or `Shared<T>` is AZ-E0605 [proposal].

```azri
fn make_processor() -> Own<ImageProcessor>
effects: none
{
    let image: Own<Image> = Own<Image>.create()
    let processor: Own<ImageProcessor> = Own<ImageProcessor>.create(image: move image)
    // any use of `image` here is AZ-E0601
    return processor
}
```

### 5.6 References: the local rule of spec §12.5(a)

- `ref place` gives `Ref<T>` and `mut place` gives `Mut<T>`, `T` being the place's type [spec]. A non-place operand is AZ-E0611 [proposal].
- Reborrowing [proposal]: `mut p` on a `Mut<U>` variable gives `Mut<U>`, and `ref p` on it gives `Ref<U>`. `ref p` on a `Ref<U>` variable is AZ-E0612 (write `p`; `Ref` is copy; fix deletes `ref `). `mut` on a `Ref<U>` is AZ-E0605.
- Placement [spec rule 1]: `Ref<T>`/`Mut<T>` appear only as parameter, local `let` and `for` variable types. In a struct field, enum payload, return type, or type argument of any type (including `Ref<Ref<T>>`) they are AZ-E0606.
- No rebinding [spec §12.5]: assigning a whole `Ref`/`Mut` variable is AZ-E0610 (no fix); declaring one `let mut` is AZ-E0610 (fix deletes `mut `).
- The root of a place is its leading variable; when that variable is itself a `Ref` or `Mut`, that variable is locked [proposal].
- Live range [proposal]. A `Ref`/`Mut` bound by `let` is live from its `let` to the end of the last statement of the same block that contains a use of it (a use in a nested block or loop extends to the whole containing statement). An unbound reference (argument or receiver) is live until the end of its statement. A `for` holds a `Ref` to its collection for the whole `for`, and `match ref x` for the whole `match`.
- Derived references [proposal]. A reference is derived from a reference variable `r` when it copies `r` (`let s: Ref<T> = r`) or is `ref`/`mut` of a place whose root is `r` (`mut r`, `ref r`, `ref r.a`, `ref r[i]`). While a reference derived from `r` is live, `r` is live too: for `r`'s live range only, every use of the derived reference counts as a use of `r`, transitively (it is a use through the derived reference, never an AZ-E0607/AZ-E0608 on `r`). So a lock never ends while any reference that reaches its root is still live.
- Whole-variable lock [spec §12.5(a)]. While a `Ref` rooted at `x` is live, `x` may be read and `ref`'d; assigning `x` or any part of it, moving it, `mut x`, or a mutating method on it is AZ-E0607. While a `Mut` rooted at `x` is live, any use of `x` except through that `Mut` is AZ-E0608. `ref s.a` locks all of `s`, with no per-field splitting [spec]. A conditional reference locks both sources [spec]; the MVP cannot express one, since `if` is not an expression.
- The fix for AZ-E0607/AZ-E0608 moves the offending statement S to just after the statement U holding the reference's last use. It is offered only when S and U share a block, S precedes U, and no statement from S through U mentions S's root except through the reference [spec: a ready fix; condition proposal].
- `for` is read-only [spec]: `for x: Ref<T> in c` with `c` a place of type `Vector<T>`, `Ref<Vector<T>>` or `Mut<Vector<T>>`. A place of any other type is AZ-E0321 [proposal]; a loop-variable type other than `Ref<T>` is AZ-E0301. Mutating `c` in the body is AZ-E0607; change elements by index in a `while` loop.
- Same-call exclusivity [spec rule 4; exact form proposal]: when an argument or the receiver of a call is `mut` of root `x` (including a mutating method's implicit `Mut` receiver), no other argument or receiver of that call may mention `x`. Example: `f(a: mut v, b: ref v)`. This is AZ-E0609, reported instead of AZ-E0608.

```azri
fn first_then_push(values: Mut<Vector<Int32>>, extra: Int32) -> Int32
requires: values.length() > 0
effects: none
{
    let first: Ref<Int32> = ref values[0]
    values.push(extra) // AZ-E0607: `values` is locked while `first` is live
    return first.value
}
```

### 5.7 Entry, tests and policy limits

- `azri run` needs exactly one `entry main() -> ExitCode` [spec: manifesto]. More than one entry (any command), or none (for `run`), is AZ-E0701 [proposal].
- `test name { case "label": ... }` declares tests [spec]. `name` must be a declared function, else AZ-E0206; each case body is its own scope [proposal]. A test block needs at least one case and every case at least one `expect`, else AZ-E0703: a pass requires that something executed [spec §6.8].
- A file has at most 800 lines (AZ-E0704), and a function or case body at most 80 `stmt` occurrences, nested ones included (AZ-E0705); both are configurable compiler policy [spec §6.8].
- A function reachable neither from `entry` nor from any test (through calls or converter references) gets warning AZ-W0001; the fix deletes the item [spec §6.3: a diagnostic; warning severity proposal].

## 6. Dynamic semantics

The P1 executor is typed IR running on a bytecode VM. Later native and JIT modes must match this section exactly [spec §6.7].

### 6.1 Execution and evaluation order

- `azri run` checks the program fully, then calls `main`; `ExitCode.Success` becomes process exit 0 and `ExitCode.Failure` becomes 1 [proposal].
- Calls are strict, with fresh parameters and locals per call; recursion is allowed; call depth is limited to 10,000 frames, beyond which AZ-P0009 panics [proposal].
- The command line sets no limit on the number of executed instructions; `run` and `test` through `azri mcp` stop after 100,000,000 with AZ-P0010 (§7.5) [proposal].
- Evaluation is strictly left to right [proposal]: operands; call arguments in written order (declaration order for named arguments); a method's receiver before its arguments; struct literal fields in written order; an index's base before the index. `&&` and `||` short-circuit.
- Assignment [proposal]: (1) evaluate the target's index and field subexpressions left to right, (2) evaluate the right side, (3) destroy the old value, (4) store the new one. A `let` evaluates its initializer, then binds.

### 6.2 Arithmetic

- Integer `+`, `-` and `*` panic with AZ-P0001 on overflow, in every mode and every build; a release build does not disable the check [spec].
- `/` truncates toward zero and `%` takes the sign of the dividend; a zero divisor panics with AZ-P0002; `MIN / -1`, `MIN % -1` and `-MIN` panic with AZ-P0001 [proposal].
- Shifts and bitwise operators work on `UInt64`: a shift amount of 64 or more panics with AZ-P0008; `<<` discards the bits shifted out; `>>` is logical; `&`, `^`, `|`, `~` act bitwise [proposal].
- `wrapping_*` computes modulo 2^bits, and `checked_*` returns `None` wherever the plain operator would panic (§4.6) [spec].
- `Float64` follows IEEE 754 binary64 with round-to-nearest-even and never panics: dividing by zero yields an infinity or NaN; `==` and every ordering are false when NaN is involved [proposal]. Semantics-changing flags do not exist [spec].

### 6.3 Panic

- A panic is a structured abort of the whole process, with no unwinding and no destructors [spec].
- Buffered stdout is flushed first. Then one report goes to stderr: code, message, source span, and call stack innermost first (one JSON object with `--json`). The exit code is 4 (§8.2). Under `azri test`, a panic aborts the whole run [proposal].
- The JSON report is one §7.3 object on one line, with severity `panic`, no `fix`, and the call stack as its `notes`, innermost first: one note per frame, message `at <function>`, span the panic site for the innermost frame and the call site for each caller, exactly the frames of the text report [proposal].

```text
panic[AZ-P0002]: calc.azr:12:20-12:25: division by zero
  at divide calc.azr:12:20
  at main calc.azr:30:5
```

### 6.4 Runtime contracts

- After the arguments are bound, each `requires` clause is evaluated in order; a `false` one panics with AZ-P0004 [spec: runtime contracts; order proposal].
- After the return value is computed and before any local is destroyed, each `ensures` clause is evaluated in order with `result` bound; a `false` one panics with AZ-P0005 [proposal].
- Contracts are checked identically in every mode [spec].

### 6.5 Destruction

- RAII covers every owned value. At each block exit its locals are destroyed in reverse declaration order [spec]. Moved variables are skipped, using a runtime moved flag for conditional moves [proposal].
- Temporaries are destroyed at the end of their statement in reverse creation order. `return` destroys the locals of every enclosing block, innermost first, after the return value and the `ensures` checks. Struct fields go in reverse declaration order, vector elements from last to first [proposal].
- `Own<T>` destroys its `T`, then frees it; `Shared<T>` decrements its count and destroys the `T` at zero [spec].
- Destruction runs on normal exit and on `Result` error exits, never on a panic [spec]. The MVP has no user-defined destructors [proposal].

## 7. Diagnostics

### 7.1 Codes, severities, spans

- A code is `AZ-`, a severity letter and four digits [proposal]: `E` is an error and blocks `check`, `run` and `test`; `W` is a warning, reported but never changing the exit code; `P` is a runtime panic (§7.5). A `note` is a related span attached to a diagnostic, without a code.
- Codes are stable: once released, a code keeps its meaning and is never reused [spec §13].
- A span has the file path as given on the command line; `start` and `end` as 0-based byte offsets (`end` exclusive); and 1-based `line`, `column`, `end_line`, `end_column`, with columns counted in bytes. Its text form is `path:line:column-end_line:end_column` [proposal].
- Diagnostics are sorted by `start`, then code. At most 100 are printed, then `note: N more diagnostics not shown` [proposal].

### 7.2 Machine-applicable fixes

- A diagnostic carries at most one fix: a title and a list of text edits `{span, replacement}`. Insertion uses an empty span; deletion uses an empty replacement [proposal].
- Edits do not overlap, are sorted by `start`, refer to the original bytes, and apply together or not at all. A fix is offered only if applying it removes that diagnostic, and every fix has a conformance test [proposal].
- Fixes come only from real indexed names and computed types, never invented ones [spec §6.3]. A fix is a proposal: `azri` never applies one implicitly [spec §1].

### 7.3 Output formats

The text form is the default; one diagnostic is shown below. `--json` prints one JSON object per line instead [proposal]. Both forms go to stderr.

```text
error[AZ-E0501]: calc.azr:9:5-9:17: undeclared effect io.stdout (print)
  note: calc.azr:7:10-7:14: effects declared here
  fix: declare io.stdout
{"code":"AZ-E0501","severity":"error","message":"undeclared effect io.stdout (print)","span":{"file":"calc.azr","start":121,"end":133,"line":9,"column":5,"end_line":9,"end_column":17},"notes":[{"message":"effects declared here","span":{"file":"calc.azr","start":87,"end":91,"line":7,"column":10,"end_line":7,"end_column":14}}],"fix":{"title":"declare io.stdout","edits":[{"span":{"file":"calc.azr","start":87,"end":91,"line":7,"column":10,"end_line":7,"end_column":14},"replacement":"io.stdout"}]}}
```

### 7.4 Catalog of MVP checker diagnostics

Codes, one-line meanings and fixes are [proposal]; each underlying rule keeps the tag it has where §1-§6 define it.

| Code | Meaning | Fix |
|---|---|---|
| AZ-E0001 | source is not valid UTF-8, or starts with a BOM | BOM: delete it; otherwise none |
| AZ-E0002 | character not allowed outside strings and comments | `;`: delete it; otherwise none |
| AZ-E0003 | unterminated string literal | none |
| AZ-E0004 | invalid escape sequence | none |
| AZ-E0005 | malformed numeric literal | none |
| AZ-E0006 | keyword or reserved word used as an identifier | none |
| AZ-E0007 | layout differs from the canonical formatter output | replace the file with the formatter output |
| AZ-E0101 | unexpected token, used only when no more specific code applies (§2); the message lists the expected tokens | `--`: rewrite `--x` as `-(-x)` (§1.6); otherwise none |
| AZ-E0102 | missing `effects:` clause | insert `effects:` with the computed set |
| AZ-E0103 | contract or effects clauses out of order | reorder the clause lines |
| AZ-E0104 | `let` without a type | insert the computed `: T` |
| AZ-E0105 | `try` outside the allowed positions | none |
| AZ-E0106 | module line missing, or not matching the file stem | insert or replace with the expected name |
| AZ-E0107 | positional argument where named ones are required, or the reverse | add parameter names when the count matches, or delete the names |
| AZ-E0108 | named arguments missing, unknown, duplicated or out of order | reorder when the name set matches |
| AZ-E0109 | struct literal fields missing, unknown, duplicated or out of order | reorder when the field set matches |
| AZ-E0110 | `expect` outside a test case, or `return` inside one | none |
| AZ-E0201 | unresolved name, field, method or variant | the single candidate within edit distance 2 |
| AZ-E0202 | duplicate declaration, or a redeclared built-in name | none |
| AZ-E0203 | shadowing: a name reuses a visible or top-level name | none |
| AZ-E0204 | identifier violates the naming shape | rename all occurrences, if collision-free |
| AZ-E0205 | user enum variant not qualified | qualify it with its unique enum |
| AZ-E0206 | test target is not a declared function | none |
| AZ-E0301 | type mismatch: expected and found types differ | `ref `, lossless `from`, or semantic `S.from` (§5.2) |
| AZ-E0302 | non-`Bool` condition or logic operand | none |
| AZ-E0303 | operator or method not defined for the operand type; never used for logic operands (AZ-E0302) or for equality and ordering (AZ-E0304, AZ-E0318) | for `-L.m(...)` with a literal `L` (§1.4): `(-L).m(...)`; otherwise none |
| AZ-E0304 | `==`, `!=` or an ordering between different types | none |
| AZ-E0305 | literal out of range for its type | none |
| AZ-E0306 | type of a literal or constructor cannot be determined | none |
| AZ-E0307 | integer literal where `Float64` is expected | decimal literal: append `.0`; hex or binary literal: none |
| AZ-E0308 | wrong number of arguments | none |
| AZ-E0309 | non-exhaustive `match` (the message lists the missing variants) | none |
| AZ-E0310 | duplicate `match` arm | delete the later arm |
| AZ-E0311 | invalid pattern or scrutinee type | none |
| AZ-E0312 | non-`Unit` function can finish without `return` | none |
| AZ-E0313 | unreachable statement | delete the unreachable statements |
| AZ-E0314 | non-`Unit` value discarded | prefix `let _: T = ` |
| AZ-E0315 | `try` error type differs from the function's error type | append `.map_error(Enum.Variant)` when unique |
| AZ-E0316 | `try` operand is not a `Result`/`Option`, or the kind differs from the return type | none |
| AZ-E0317 | unknown type, wrong type-argument count, or broken type-argument rule | none |
| AZ-E0318 | equality or ordering on a type that lacks it | none |
| AZ-E0319 | invalid converter or converter reference | none |
| AZ-E0320 | `result` outside `ensures`, or in a `Unit` function | none |
| AZ-E0321 | `for` collection is a place whose type is not `Vector<T>`, `Ref<Vector<T>>` or `Mut<Vector<T>>` (a non-place there is AZ-E0101) | none |
| AZ-E0401 | operators of different families mixed without parentheses | parenthesize per §3.3 |
| AZ-E0402 | `*`, `/` or `%` after `/` or `%` without parentheses | parenthesize the left part |
| AZ-E0403 | chained comparison or shift operators | shift: parenthesize the left part; comparison: none |
| AZ-E0404 | different bitwise or logic operators mixed | parenthesize per §3.3 |
| AZ-E0405 | `!` or `~` operand inside another family's operator | parenthesize the prefixed operand |
| AZ-E0501 | effect used but not declared | add the effect |
| AZ-E0502 | effect declared but not used | remove it, or write `none` |
| AZ-E0503 | unknown or duplicate effect, `none` combined, or non-canonical order | delete or reorder |
| AZ-E0504 | contract calls a function that has effects | none |
| AZ-E0601 | use after move | none (a note shows the move) |
| AZ-E0602 | non-copy place used by value without `move` (or a bare `Mut`) | insert `move `, `mut `, or `.clone()` (§5.5) |
| AZ-E0603 | invalid `move` operand | copy type: delete `move `; otherwise none |
| AZ-E0604 | write to an immutable place | insert `mut ` in the root's `let` |
| AZ-E0605 | write through `Ref` or `Shared` | none |
| AZ-E0606 | `Ref`/`Mut` in a forbidden position | none |
| AZ-E0607 | locked variable changed while a `Ref` from it is live (including a `for` collection) | move the statement after the last use (§5.6) |
| AZ-E0608 | variable used while a `Mut` from it is live | move the statement after the last use (§5.6) |
| AZ-E0609 | `mut x` together with another use of `x` in one call | none |
| AZ-E0610 | `Ref`/`Mut` variable rebound or declared `let mut` | `let mut`: delete `mut `; otherwise none |
| AZ-E0611 | `ref`/`mut`/`move` applied to a non-place | none |
| AZ-E0612 | redundant `ref` on a `Ref` variable | delete `ref ` |
| AZ-E0701 | no `entry main` for `run`, or more than one entry | none |
| AZ-E0703 | test block without a case, or case without `expect` | none |
| AZ-E0704 | file longer than 800 lines | none |
| AZ-E0705 | function or case body with more than 80 statements | none |
| AZ-W0001 | function unreachable from `entry` and tests | delete the item |
| AZ-W0002 | file changed outside the edit API since receipt r<N> | none |

AZ-W0002 [proposal, spec §12.2] is not found by the check of one source file: the nearest ancestor directory that holds `.azri/receipts.jsonl` has a receipt listing the file, and the file's current hash differs from the `after` hash of the last such receipt. `azri check`, `azri run`, `azri test` and the workspace check report it as a warning with an empty span at 0; it never changes an exit code. Every commit of the edit API appends one such receipt.

### 7.5 Runtime panic codes

| Code | Meaning |
|---|---|
| AZ-P0001 | integer overflow |
| AZ-P0002 | integer division or remainder by zero |
| AZ-P0003 | vector index or string byte index out of bounds |
| AZ-P0004 | `requires` violated |
| AZ-P0005 | `ensures` violated |
| AZ-P0006 | explicit `panic(message)` |
| AZ-P0007 | invalid string slice bounds |
| AZ-P0008 | shift amount of 64 or more |
| AZ-P0009 | call depth limit exceeded |
| AZ-P0010 | step limit exceeded |

All rows are [proposal]; panic as an abort is [spec].

AZ-P0010 is reachable only under a step limit, which `azri run` and `azri test` never set: `run` and `test` through `azri mcp` stop a program after 100,000,000 VM instructions (per test case under `test`) with this panic, exit code 4 like every panic (§8.1, `Docs/reference/azri-mcp.md`).

## 8. CLI contract

### 8.1 Commands

```text
azri check [--json] <file.azr>
azri run   [--json] <file.azr> [program-args...]
azri test  [--json] <file.azr>
azri fmt   <file.azr>
azri mcp   [<dir>]
```

- `check` runs the full static check (lexing, layout, syntax, names, types, effects, ownership and references, policy) without executing anything [spec].
- The check runs in stages: lexing and syntax; names; types, effects, contracts and policy; ownership and references. A stage runs only when every earlier stage reported no error (warnings do not stop it), so a later stage never reports a false error caused by an earlier one [owner decision].
- Layout (AZ-E0007, §1.8) is the last stage: it runs only when every other stage reported no error [proposal]. A layout difference never causes a false error in another stage, so checking it first would only hide real errors behind one that `azri fmt` removes; checked last, it costs at most one extra round. Like every error, AZ-E0007 stops `run` and `test`.
- The run-only AZ-E0701 (no `entry main`) belongs to the types stage of `run` [proposal].
- `run` always performs the full check first and executes only when no error remains [spec]. `program-args` reach the program through `args()` [proposal].
- `test` performs the full check first [spec: no mode skips the check], then runs every case of every test block in source order [proposal].
- `fmt` lexes and parses, then rewrites the file in place with the canonical layout only when the bytes differ, printing nothing; on a lexical or syntax error it leaves the file untouched [proposal].
- The source path must end in `.azr` [spec: owner decision].
- `mcp` serves the workspace at `<dir>` (default: the current directory) to an MCP host: JSON-RPC 2.0 over stdin and stdout, one message per line, until stdin ends; then it exits 0 [spec §6.2]. Its seven tools (`read`, `edit`, `transaction`, `check`, `test`, `run`, `explain`) are the only way the host changes a program; `Docs/reference/azri-mcp.md` is their contract. stdout carries only protocol messages. A second argument, or a `<dir>` that is not a directory, is a usage error on stderr (`usage: azri mcp [<dir>]`), exit 2, before anything is served. `run` and `test` through `mcp` stop after 100,000,000 VM instructions with AZ-P0010; the commands above have no such limit [proposal].
- `azri --version` keeps its P0 behavior: it prints `azri <version>` to stdout and exits 0. A missing or unknown command keeps P0's usage error, exit 2; the usage text lists the file commands only [proposal: P0 contract kept].

### 8.2 Exit codes

| Code | Meaning | Tag |
|---|---|---|
| 0 | check: no errors. run: `main` returned `ExitCode.Success`. test: no failed case and at least one executed. fmt: done. `--version`. mcp: stdin ended | [proposal] |
| 1 | run: `main` returned `ExitCode.Failure`. test: a case failed, or zero cases executed. mcp: stdout failed | [proposal]; "zero executed is not a pass" [spec §6.8] |
| 2 | usage error: missing or unknown command, wrong arguments, a file that is missing or unreadable, or the wrong extension (P0's `exit_usage`); for mcp also a `<dir>` that is not a directory, or (Windows) stdin and stdout that cannot be put in binary mode | [proposal] |
| 3 | at least one error diagnostic; nothing was executed | [proposal] |
| 4 | runtime panic | [proposal] |

### 8.3 Streams

- stdout carries only program output (`print`), the `test` report and `--version`; stderr carries diagnostics, panic reports, usage errors (a reason line followed by the usage text, as in P0) and `print_error` output [proposal]. Under `azri mcp`, stdout carries only protocol messages: a tool's diagnostics and its program's stdout and stderr travel inside the tool result (`Docs/reference/azri-mcp.md`), and only a usage error before serving goes to stderr.
- On success, `check` and `fmt` print nothing [proposal].
- The `test` report gives one line per case in execution order, then a summary line [proposal]:

```text
pass calculate "precedence"
fail calculate "division by zero" at calc.azr:41:9
test result: 1 passed, 1 failed, 2 executed
```

### 8.4 Reference program: `examples/calculator.azr`

A tokenizer plus a recursive-descent evaluator for integer expressions. It uses `struct`; `enum` with payloads; `match`; `Result` with explicit `map_error` conversion; `Vector`; typed `let`s; `effects: io.stdout`; `Ref` and `Mut` parameters with reborrows; a `requires` contract; `move`; and a read-only `for`.

`azri check examples/calculator.azr` prints nothing and exits 0. `azri run examples/calculator.azr` exits 0 with empty stderr and prints exactly this stdout:

```text
2 * (3 + 4) = 14
1 + 2 * 3 = 7
(8 - 2) / 3 = 2
-5 + 12 = 7
17 / 5 = 3
7 / (2 - 2) -> error: division by zero
4 + -> error: unexpected end of input
3 $ 4 -> error: unexpected character at byte 2
4 × 2 -> error: unexpected character at byte 2
2 * * 3 -> error: unexpected token at index 2
(1 + 2) 3 -> error: trailing input at token 5
9223372036854775807 + 1 -> error: overflow
99999999999999999999 -> error: number too large at byte 0
```

`azri test examples/calculator.azr` exits 0 and prints:

```text
pass calculate "precedence"
pass calculate "division by zero"
test result: 2 passed, 0 failed, 2 executed
```

## 9. Out of scope for the MVP

Source constructs below are rejected by the checker (AZ-E0101, AZ-E0201, AZ-E0006 or AZ-E0317), never silently accepted; commands below are usage errors (exit 2) [proposal].

- Generics beyond the built-in `Option`, `Result`, `Vector`, `Own`, `Shared`, `Ref`, `Mut`: no user-declared generic structs, enums or functions [spec].
- Interfaces and dynamic dispatch (P5); concurrency and async, including `Mutex` and `Shared<Mutex<T>>` (P5) [spec].
- JIT (P5) and native code generation, `azri build --native` (P4) [spec].
- `Weak<T>`, `Raw<T>`, `unsafe`; closures and function values other than the `map_error` converter reference [proposal].
- Multiple modules, imports, packages and `azri publish`; refinement types and static contract proving [spec].
- User methods (`impl`), `if`/`match` as expressions, `break`/`continue`, wildcard and nested patterns, a character type, compound assignment, vector literals [proposal].
- Typed holes, templates and `azri skeleton` (P2b); reading and writing `.azrn` (P2b) [spec]. The MCP server `azri mcp` exists since P2a (§8.1, `Docs/reference/azri-mcp.md`); it does not serve resources, prompts or any transport but stdio [proposal].
- Standard library beyond §4.6, such as `Path`, file metadata and HTTP [spec: only a minimal IO/Process part].
