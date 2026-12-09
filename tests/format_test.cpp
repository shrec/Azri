// Tests of the canonical formatter (reference §1.8). Every input is parsed
// without a diagnostic first, so a failure here names the formatter, not the
// parser.

#include <cstddef>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/format.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"

namespace {

namespace ast = azri::ast;

// The LF form of `text`: a raw-string program may be checked out with CRLF.
std::string lf(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c != '\r') {
            out += c;
        }
    }
    return out;
}

std::string with_crlf(const std::string& text) {
    std::string out;
    for (const char c : lf(text)) {
        if (c == '\n') {
            out += '\r';
        }
        out += c;
    }
    return out;
}

std::string read_example(const char* name) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/examples/") + name, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

// Lexes, parses (requiring no diagnostic) and formats `text`.
std::string format_text(const std::string& text, const std::string& path = "test.azr") {
    const azri::SourceFile file(path, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(file, sink);
    const ast::File tree = azri::parse(file, tokens, sink);
    INFO(azri::render_text(file, sink.all()));
    REQUIRE(sink.all().empty());
    return azri::format_file(file, tree);
}

// One program with every construct of reference §2, already canonical.
std::string every_construct() {
    return lf(R"azr(module Test

// a comment between items
struct Empty {}

struct Point { x: Int64, y: Int64 }

enum Shape { Dot, Circle(Int64), Box(Point) }

type UserId = semantic UInt64

fn area(shape: Shape, scale: Int64) -> Result<Vector<Option<Int64>>, IoError>
requires: scale > 0
requires: scale < 100
ensures: result.is_ok()
effects: io.stdout, io.stderr, io.fs, process
{
    let mut total: Int64 = 0
    let _: Unit = ()
    let ratio: Float64 = 1.5e3
    let mask: UInt64 = ~0x0F
    let flag: Bool = (total == 0) && !(total != 1)
    let shifted: UInt64 = mask << 2
    let negative: Int64 = -total
    let wrapped: Int64 = -(-total)
    let sum: Int64 = (total + scale) * 2 - total / 4
    let origin: Point = Point { x: 0, y: 0 }
    let blank: Empty = Empty {}
    let items: Vector<Int64> = Vector<Int64>.empty()
    let wide: Int64 = Int64.from(narrow)
    let boxed: Own<Point> = Own<Point>.create(x: 1, y: 2)
    let first: Ref<Int64> = ref items[0]
    let text: String = "tab\t \"quoted\" // not a comment"
    items[1] = total + 2 * 3
    origin.x = 5
    while total < 10 {
        total = total + 1
    }
    for item: Ref<Int64> in items {
        print(item.to_string())
    }
    if flag {
        return Ok(items)
    } else if total > 5 {
        return Error(IoError.NotFound)
    } else {
        let value: Int64 = try parse(text: text).map_error(AppError.Lex)
        consume(point: move origin, view: ref items, edit: mut items)
    }
    match shape {
        Shape.Dot => return Ok(items)
        Shape.Circle(radius) => {
            total = radius
        }
        Shape.Box(_) => print("box")
    }
    return Error(IoError.Other)
}

fn same_user(a: UserId, b: UserId) -> Bool
effects: none
{
    return a == b
}

test same_user {
    case "equal ids":
        let left: UserId = UserId.from(1)
        expect same_user(a: left, b: left)
    case "bare expect":
        expect true
}

entry main() -> ExitCode
effects: none
{
    return ExitCode.Success
}
)azr");
}

std::string messy_input() {
    return lf(R"azr(module   Test


struct   Point{x:Int64,y:Int64}
enum Shape{Dot,Circle( Int64 )}

fn   add(a:Int64,b:Int64)->Int64
effects:none
{
        let   total:Int64=a+b

  let sum:Int64=add(
        a:1,
        b:2
    )
    if total>0{
    return  total
    }else{
        return 0
    }
}
)azr");
}

std::string messy_output() {
    return lf(R"azr(module Test

struct Point { x: Int64, y: Int64 }

enum Shape { Dot, Circle(Int64) }

fn add(a: Int64, b: Int64) -> Int64
effects: none
{
    let total: Int64 = a + b
    let sum: Int64 = add(a: 1, b: 2)
    if total > 0 {
        return total
    } else {
        return 0
    }
}
)azr");
}

std::string comment_input() {
    return lf(R"azr(module Test // after module
// before struct
struct Point { x: Int64, y: Int64 } // after struct

fn f() -> Unit // after header
// before clause
effects: none // after clause
{ // after open
    // own line in body
    let x: Int64 = 1 // trailing let
    let y: Int64 = foo(a, // inside parens
        b)

    if x > 0 { // after if
        // inside if
        return
    } // after if close
    //no space
    //
    let z: String = "// not a comment" //   padded
    // before close
} // after close

// final comment
)azr");
}

std::string comment_output() {
    return lf(R"azr(module Test // after module

// before struct
struct Point { x: Int64, y: Int64 } // after struct

fn f() -> Unit // after header
// before clause
effects: none // after clause
{ // after open
    // own line in body
    let x: Int64 = 1 // trailing let
    // inside parens
    let y: Int64 = foo(a, b)
    if x > 0 { // after if
        // inside if
        return
    } // after if close
    // no space
    //
    let z: String = "// not a comment" // padded
    // before close
} // after close

// final comment
)azr");
}

std::string unary_input() {
    return lf(R"azr(module Test

fn f(x: Int64, a: Int64, b: Int64) -> Int64
effects: none
{
    let first: Int64 = - -x
    let second: Int64 = -(-x)
    let third: Int64 = - - -x
    let fourth: Int64 = a - -b
    let fifth: Int64 = -x.abs()
    return first
}
)azr");
}

std::string parentheses_program() {
    return lf(R"azr(module Test

fn f(a: Int64, b: Int64, c: Int64) -> Bool
effects: none
{
    let sum: Int64 = (a + b) * c
    let twice: Int64 = ((a))
    let both: Bool = (a == 1) && (c < 2)
    let mixed: Bool = (a + 1) < b
    return both
}
)azr");
}

std::string empty_body_program() {
    return lf(R"azr(module Test

struct Empty {}

fn nothing() -> Unit
effects: none
{
}
)azr");
}

}  // namespace

TEST_CASE("formatting examples/calculator.azr returns it byte for byte") {
    const std::string source = lf(read_example("calculator.azr"));
    REQUIRE(!source.empty());
    CHECK(format_text(source, "calculator.azr") == source);
}

TEST_CASE("a CRLF calculator.azr formats to the LF text") {
    const std::string source = lf(read_example("calculator.azr"));
    REQUIRE(!source.empty());
    CHECK(format_text(with_crlf(source), "calculator.azr") == source);
}

TEST_CASE("a program with every §2 construct formats to itself") {
    const std::string program = every_construct();
    CHECK(format_text(program) == program);
}

TEST_CASE("layout is rebuilt from the tree: spaces, indentation, blank lines, continuations") {
    CHECK(format_text(messy_input()) == messy_output());
}

TEST_CASE("formatting is idempotent") {
    const std::vector<std::string> programs = {
        lf(read_example("calculator.azr")), every_construct(),     messy_input(),
        comment_input(),                    unary_input(),         parentheses_program(),
        empty_body_program(),
    };
    for (const std::string& program : programs) {
        // The parser requires the file stem to match the module name (§5.1).
        const std::string path =
            program.rfind("module Calculator", 0) == 0 ? "calculator.azr" : "test.azr";
        const std::string once = format_text(program, path);
        CAPTURE(once);
        CHECK(format_text(once, path) == once);
    }
}

TEST_CASE("output has LF endings only and ends with exactly one LF") {
    const std::vector<std::string> programs = {every_construct(), messy_input(), comment_input()};
    for (const std::string& program : programs) {
        const std::string out = format_text(with_crlf(program));
        REQUIRE(out.size() > 2);
        CHECK(out.find('\r') == std::string::npos);
        CHECK(out.back() == '\n');
        CHECK(out[out.size() - 2] != '\n');
    }
}

TEST_CASE("comments survive at their places") {
    CHECK(format_text(comment_input()) == comment_output());
}

TEST_CASE("a `//` inside a string literal is not a comment") {
    const std::string program = every_construct();
    const std::string out = format_text(program);
    CHECK(out.find("\"tab\\t \\\"quoted\\\" // not a comment\"\n") != std::string::npos);
}

TEST_CASE("a CRLF input formats to the same LF output as its LF twin") {
    const std::vector<std::string> programs = {every_construct(), messy_input(), comment_input(),
                                               unary_input()};
    for (const std::string& program : programs) {
        CHECK(format_text(with_crlf(program)) == format_text(program));
    }
}

TEST_CASE("`- -x` formats as `-(-x)` and the output never holds `--`") {
    const std::string out = format_text(unary_input());
    CHECK(out.find("let first: Int64 = -(-x)\n") != std::string::npos);
    CHECK(out.find("let second: Int64 = -(-x)\n") != std::string::npos);
    CHECK(out.find("let third: Int64 = -(-(-x))\n") != std::string::npos);
    CHECK(out.find("let fourth: Int64 = a - -b\n") != std::string::npos);
    CHECK(out.find("let fifth: Int64 = -x.abs()\n") != std::string::npos);
    CHECK(out.find("--") == std::string::npos);
}

TEST_CASE("parentheses are kept") {
    const std::string program = parentheses_program();
    CHECK(format_text(program) == program);
}

TEST_CASE("an empty body keeps `{` and `}` on their own lines") {
    const std::string program = empty_body_program();
    CHECK(format_text(program) == program);
}

TEST_CASE("`result` as a local, a field and a clause name round-trips") {
    const std::string program =
        "module Test\n\nstruct Outcome { result: Int64 }\n\n"
        "fn g(a: Int64) -> Int64\nensures: result > a\neffects: none\n{\n"
        "    let result: Int64 = a + 1\n    let outcome: Outcome = Outcome { result: result }\n"
        "    return outcome.result\n}\n";
    CHECK(format_text(program) == program);
}

// M1-1 (Docs/specs/2026-12-08-azri-modules-m1.md D1, D3): `use` lines and `pub`.
namespace {

// Unsorted `use` lines, no blank line after the module line, several before the
// first item, and `pub` on each of the four items it may precede.
std::string use_input() {
    return lf(R"azr(module Books
use Stock
use Ledger


use Ab
use AB
pub fn sale() -> Int64
effects: none
{
    return 1
}
pub   struct Sale{amount:Int64}
struct Plain { amount: Int64 }
pub enum Kind{Income,Expense}
pub type Cents = semantic Int64
entry main() -> ExitCode
effects: none
{
    return ExitCode.Success
}
)azr");
}

std::string use_output() {
    return lf(R"azr(module Books

use AB
use Ab
use Ledger
use Stock

pub fn sale() -> Int64
effects: none
{
    return 1
}

pub struct Sale { amount: Int64 }

struct Plain { amount: Int64 }

pub enum Kind { Income, Expense }

pub type Cents = semantic Int64

entry main() -> ExitCode
effects: none
{
    return ExitCode.Success
}
)azr");
}

}  // namespace

TEST_CASE("`use` lines are sorted bytewise with one blank line around the block, `pub` is printed") {
    CHECK(format_text(use_input(), "books.azr") == use_output());
}

TEST_CASE("a canonical `use` block and `pub` items format to themselves") {
    const std::string program = use_output();
    CHECK(format_text(program, "books.azr") == program);
}

TEST_CASE("formatting `use` lines is idempotent") {
    const std::string once = format_text(use_input(), "books.azr");
    CHECK(format_text(once, "books.azr") == once);
    const std::string only_uses = "module Books\nuse Stock\nuse Ledger\n";
    const std::string uses_once = format_text(only_uses, "books.azr");
    CHECK(uses_once == "module Books\n\nuse Ledger\nuse Stock\n");
    CHECK(format_text(uses_once, "books.azr") == uses_once);
}

TEST_CASE("comments around `use` lines survive and formatting them is idempotent") {
    const std::string program =
        "module Books // after module\n\n// first\nuse Stock // stock\nuse Ledger // ledger\n\n"
        "// before fn\npub fn sale() -> Int64 // header\neffects: none\n{\n    return 1\n}\n";
    const std::string once = format_text(program, "books.azr");
    CAPTURE(once);
    std::size_t comments = 0;
    for (std::size_t at = once.find("//"); at != std::string::npos; at = once.find("//", at + 2)) {
        ++comments;
    }
    CHECK(comments == 6);
    CHECK(once.find("use Ledger") < once.find("use Stock"));
    CHECK(format_text(once, "books.azr") == once);
}

namespace {

const char* const kUseMain = "entry main() -> ExitCode\neffects: none\n{\n    return ExitCode.Success\n}\n";

// `input` formats to exactly `expected`, and `expected` is a fixed point.
void expect_use_format(const std::string& input, const std::string& expected) {
    const std::string once = format_text(input, "books.azr");
    CAPTURE(once);
    CHECK(once == expected);
    CHECK(format_text(once, "books.azr") == once);
}

}  // namespace

TEST_CASE("a whole-line comment above an unsorted `use` moves with that line") {
    expect_use_format(
        std::string("module Books\n\nuse Stock\n// the ledger\nuse Ledger\n\n") + kUseMain,
        std::string("module Books\n\n// the ledger\nuse Ledger\nuse Stock\n\n") + kUseMain);
    expect_use_format(
        std::string("module Books\n\n// the stock\nuse Stock\n// the ledger\nuse Ledger\n\n") +
            kUseMain,
        std::string("module Books\n\n// the ledger\nuse Ledger\n// the stock\nuse Stock\n\n") +
            kUseMain);
}

TEST_CASE("a trailing comment on an unsorted `use` stays on its line") {
    expect_use_format(
        std::string("module Books\n\nuse Stock // stock\nuse Ledger\n\n") + kUseMain,
        std::string("module Books\n\nuse Ledger\nuse Stock // stock\n\n") + kUseMain);
    expect_use_format(
        std::string("module Books\n\nuse Stock // stock\nuse Ledger // ledger\n\n") + kUseMain,
        std::string("module Books\n\nuse Ledger // ledger\nuse Stock // stock\n\n") + kUseMain);
}

TEST_CASE("leading and trailing comments on unsorted `use` lines each keep their own line") {
    expect_use_format(
        std::string("module Books // module\n\n// the stock\nuse Stock // stock\n// the ledger\n"
                    "use Ledger // ledger\n\n// the main item\n") +
            kUseMain,
        std::string("module Books // module\n\n// the ledger\nuse Ledger // ledger\n// the stock\n"
                    "use Stock // stock\n\n// the main item\n") +
            kUseMain);
}
