// STD-2 (reference §4.1, §4.3, §4.6): the built-in type `Bytes`, a byte sequence without
// an encoding invariant, and the byte I/O. Every operation and its panic run from AZRI
// source; all 256 byte values round-trip through write_file_bytes and read_file_bytes;
// write_stdout and write_stderr write 0x00 and 0xFF exactly, into a captured stream and
// from a child `azri run`; to_utf8 refuses overlong, surrogate and truncated sequences; a
// NUL path is Error(Other); `b[i]` is no place (AZ-E0303); String behaves as before.

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "ai/process.hpp"
#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/ir.hpp"
#include "azri/lexer.hpp"
#include "azri/ownership.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"
#include "azri/vm.hpp"
#include "scratch_dir.hpp"

namespace {

using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace ir = azri::ir;
namespace vm = azri::vm_detail;
using ir::Builtin;

static_assert(sizeof(vm::Value) == 16, "a Bytes is a String cell: a Value stays 16 bytes");

struct Outcome {
    int code;
    std::string out;
    std::string err;
};

// `azri <command> bytes_demo.azr` on `text`, read from memory, with `hooks`.
Outcome command(azri::Command which, const std::string& text, const azri::RunHooks& hooks = {}) {
    const azri::SourceFile source("bytes_demo.azr", text);
    std::ostringstream out;
    std::ostringstream err;
    const int code = azri::run_command(which, source, {}, false, out, err, hooks);
    return Outcome{code, out.str(), err.str()};
}

bool mentions(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// `module BytesDemo`, then `items` (each followed by a blank line), then `entry main` with
// `effects` running `body`, whose lines are indented by four spaces.
std::string program(std::string_view effects, std::string_view body, std::string_view items = {}) {
    return "module BytesDemo\n\n" + std::string(items) + "entry main() -> ExitCode\neffects: " +
           std::string(effects) + "\n{\n" + std::string(body) + "    return ExitCode.Success\n}\n";
}

// Prints "ok" or the IoError name of a Result<Unit, IoError>.
const std::string show_item = "fn show(outcome: Result<Unit, IoError>) -> Unit\n"
                              "effects: io.stdout\n"
                              "{\n"
                              "    match outcome {\n"
                              "        Ok(_) => print(text: \"ok\")\n"
                              "        Error(problem) => print(text: problem.name())\n"
                              "    }\n"
                              "}\n"
                              "\n";

std::string utf8(const fs::path& path) {
    const std::u8string bytes = path.generic_u8string();
    return std::string(bytes.begin(), bytes.end());
}

std::string file_bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// "ok", or the IoError variant name of a Result.
std::string outcome_of(const vm::Value& result) {
    if (result.tag() == ir::kOkTag) {
        return "ok";
    }
    switch (result.items().at(0).tag()) {
        case ir::kIoNotFoundTag:
            return "NotFound";
        case ir::kIoPermissionDeniedTag:
            return "PermissionDenied";
        case ir::kIoInvalidUtf8Tag:
            return "InvalidUtf8";
        default:
            return "Other";
    }
}

// A Bytes built-in of vm_bytes.cpp on `first` and `second`, as host_builtin hands them.
vm::Value bytes_call(Builtin which, vm::Value first, vm::Value second = vm::Value{}) {
    std::array<vm::Value, 2> operands{std::move(first), std::move(second)};
    return vm::bytes_builtin(ir::make_builtin(which), operands.data());
}

// b.to_utf8() on `bytes`: the String, or nullopt for None.
std::optional<std::string> to_utf8(const std::string& bytes) {
    const vm::Value result = bytes_call(Builtin::bytes_to_utf8, vm::make_string(bytes));
    if (result.tag() == ir::kNoneTag) {
        return std::nullopt;
    }
    return result.items().at(0).text();
}

// Requires `run`, a program the front end accepts, to panic with `code`.
void check_panic(const std::string& body, std::string_view code) {
    const Outcome run = command(azri::Command::run, program("io.stdout", body));
    CAPTURE(body);
    CAPTURE(run.err);
    CHECK(run.code == 4);
    CHECK(mentions(run.err, code));
}

// Requires `check` and `run` to refuse `body` with `code` (exit code 3, never a VM fault).
void check_error(const std::string& body, std::string_view code) {
    for (const azri::Command which : {azri::Command::check, azri::Command::run}) {
        const Outcome result = command(which, program("io.stdout", body));
        CAPTURE(body);
        CAPTURE(result.err);
        CHECK(result.code == 3);
        CHECK(mentions(result.err, code));
    }
}

// The error diagnostics of lex to type check and those of the ownership stage.
struct Stages {
    std::vector<azri::Diagnostic> earlier;
    std::vector<azri::Diagnostic> ownership;
};

Stages stages(const std::string& text) {
    const azri::SourceFile source("test.azr", text);
    azri::DiagnosticSink early;
    const std::vector<azri::Token> tokens = azri::lex(source, early);
    const azri::ast::File file = azri::parse(source, tokens, early);
    const azri::ResolvedProgram resolved = azri::resolve(source, file, early);
    const azri::TypedProgram typed = azri::check_types(source, file, resolved, early);
    Stages out;
    for (const azri::Diagnostic& diagnostic : early.all()) {
        if (diagnostic.severity == azri::Severity::error) {
            out.earlier.push_back(diagnostic);
        }
    }
    azri::DiagnosticSink sink;
    azri::check_ownership(source, file, resolved, typed, sink);
    out.ownership = sink.all();
    return out;
}

}  // namespace

TEST_CASE("every Bytes operation runs from AZRI source with String's names") {
    const std::string items = "fn first_byte(data: Ref<Bytes>) -> Int64\n"
                              "effects: none\n"
                              "{\n"
                              "    return data[0]\n"
                              "}\n"
                              "\n"
                              "fn grow(data: Mut<Bytes>) -> Unit\n"
                              "effects: none\n"
                              "{\n"
                              "    data.push(byte: 7)\n"
                              "}\n"
                              "\n";
    const std::string body =
        "    let text: String = \"h\\u{E9}\"\n"
        "    let mut data: Bytes = text.to_bytes()\n"
        "    print(text: data.length().to_string())\n"
        "    print(text: data[0].to_string())\n"
        "    print(text: data[1].to_string())\n"
        "    print(text: (data[2] == 169).to_string())\n"
        "    let head: Bytes = data.slice(start: 0, end: 2)\n"
        "    print(text: head.length().to_string())\n"
        "    data.push(byte: 255)\n"
        "    data.push(byte: 0)\n"
        "    print(text: data.length().to_string())\n"
        "    print(text: data[3].to_string())\n"
        "    print(text: data[4].to_string())\n"
        "    let tail: Bytes = data.slice(start: 3, end: 5)\n"
        "    print(text: data.starts_with(prefix: head).to_string())\n"
        "    print(text: data.ends_with(suffix: tail).to_string())\n"
        "    print(text: data.contains(part: tail).to_string())\n"
        "    match data.find(part: tail) {\n"
        "        Some(at) => print(text: at.to_string())\n"
        "        None => print(text: \"none\")\n"
        "    }\n"
        "    let both: Bytes = head.concat(other: tail)\n"
        "    let copy: Bytes = both.clone()\n"
        "    print(text: both.length().to_string())\n"
        "    print(text: (copy == both).to_string())\n"
        "    print(text: (head < tail).to_string())\n"
        "    print(text: (tail != head).to_string())\n"
        "    let items: List<Int64> = both.to_list()\n"
        "    print(text: items.length().to_string())\n"
        "    match Bytes.from_list(items: items) {\n"
        "        Some(back) => print(text: (back == both).to_string())\n"
        "        None => print(text: \"none\")\n"
        "    }\n"
        "    let mut wrong: List<Int64> = List<Int64>.empty()\n"
        "    wrong.add(item: 256)\n"
        "    print(text: Bytes.from_list(items: wrong).is_none().to_string())\n"
        "    match head.to_utf8() {\n"
        "        Some(valid) => print(text: valid)\n"
        "        None => print(text: \"invalid\")\n"
        "    }\n"
        "    match text.to_bytes().to_utf8() {\n"
        "        Some(valid) => print(text: valid)\n"
        "        None => print(text: \"invalid\")\n"
        "    }\n"
        "    let blank: Bytes = Bytes.empty()\n"
        "    print(text: blank.length().to_string())\n"
        "    print(text: (blank < head).to_string())\n"
        "    grow(data: mut data)\n"
        "    print(text: first_byte(data: ref data).to_string())\n"
        "    print(text: data[5].to_string())\n"
        "    let mut seen: Dictionary<Bytes, Int64> = Dictionary<Bytes, Int64>.empty()\n"
        "    seen.add(key: head.clone(), value: 1)\n"
        "    seen[tail.clone()] = 2\n"
        "    print(text: seen.length().to_string())\n"
        "    print(text: seen.contains_key(key: tail).to_string())\n";
    const Outcome run = command(azri::Command::run, program("io.stdout", body, items));
    CAPTURE(run.err);
    REQUIRE(run.code == 0);
    // head is "h" and the lead byte of é: a Bytes slices inside a character, compares
    // bytewise as unsigned (0x68 < 0xFF) and is no UTF-8.
    CHECK(run.out ==
          "3\n104\n195\ntrue\n2\n5\n255\n0\ntrue\ntrue\ntrue\n3\n4\ntrue\ntrue\ntrue\n4\ntrue\n"
          "true\ninvalid\nh\xC3\xA9\n0\ntrue\n104\n7\n2\ntrue\n");
}

TEST_CASE("Bytes panics: b[i] AZ-P0003, slice AZ-P0007, push outside 0..255 AZ-P0001") {
    const std::string two = "    let data: Bytes = \"ab\".to_bytes()\n";
    check_panic(two + "    print(text: data[2].to_string())\n", "AZ-P0003");
    check_panic(two + "    print(text: data[-1].to_string())\n", "AZ-P0003");
    check_panic(two + "    print(text: data.slice(start: 1, end: 3).length().to_string())\n",
                "AZ-P0007");
    check_panic(two + "    print(text: data.slice(start: 2, end: 1).length().to_string())\n",
                "AZ-P0007");
    const std::string grows = "    let mut data: Bytes = Bytes.empty()\n";
    for (const char* byte : {"256", "-1"}) {
        const std::string body = grows + "    data.push(byte: " + byte +
                                 ")\n    print(text: data.length().to_string())\n";
        check_panic(body, "AZ-P0001");
        CHECK(mentions(command(azri::Command::run, program("io.stdout", body)).err,
                       "outside 0..255"));
    }
}

TEST_CASE("b[i] is no place: assignment, ref and mut are AZ-E0303 check errors") {
    const std::string two = "    let mut data: Bytes = \"ab\".to_bytes()\n";
    check_error(two + "    data[0] = 1\n    print(text: data.length().to_string())\n", "AZ-E0303");
    check_error(two + "    let r: Ref<Int64> = ref data[0]\n    print(text: r.value.to_string())\n",
                "AZ-E0303");
    check_error(two + "    let m: Mut<Int64> = mut data[0]\n    print(text: m.value.to_string())\n",
                "AZ-E0303");
    // push needs a mutable receiver; Bytes is its own type; String still has no index.
    check_error("    let data: Bytes = Bytes.empty()\n    data.push(byte: 1)\n"
                "    print(text: data.length().to_string())\n",
                "AZ-E0604");
    check_error("    let data: Bytes = Bytes.empty()\n    print(text: data)\n", "AZ-E0301");
    check_error("    let text: String = \"ab\"\n    print(text: text[0].to_string())\n", "AZ-E0303");
    check_error("    let items: List<Int64> = List<Int64>.empty()\n"
                "    print(text: List<Int64>.from_list(items: items).is_none().to_string())\n",
                "AZ-E0201");
}

TEST_CASE("Bytes is no copy type: AZ-E0602 offers `.clone()`, as for a String") {
    const std::string text = "module Test\n"
                             "\n"
                             "fn f() -> Unit\n"
                             "effects: none\n"
                             "{\n"
                             "    let s: Bytes = Bytes.empty()\n"
                             "    let t: Bytes = s\n"
                             "    let n: Int64 = s.length()\n"
                             "}\n";
    const Stages found = stages(text);
    REQUIRE(found.earlier.empty());
    REQUIRE(found.ownership.size() == 1);
    CHECK(found.ownership.front().code == "AZ-E0602");
    REQUIRE(found.ownership.front().fix.has_value());
    const std::string fixed = azri::apply_fix(text, *found.ownership.front().fix);
    CHECK(mentions(fixed, "    let t: Bytes = s.clone()\n"));
    const Stages again = stages(fixed);
    CHECK(again.earlier.empty());
    CHECK(again.ownership.empty());
}

TEST_CASE("all 256 byte values round-trip through write_file_bytes and read_file_bytes") {
    const azri_test::ScratchDir dir("bytes_test");
    const fs::path file = dir.path() / "all.bin";
    const std::string body =
        "    let file: String = \"" + utf8(file) + "\"\n"
        "    let mut values: List<Int64> = List<Int64>.empty()\n"
        "    let mut next: Int64 = 0\n"
        "    while next < 256 {\n"
        "        values.add(item: next)\n"
        "        next = next + 1\n"
        "    }\n"
        "    match Bytes.from_list(items: values) {\n"
        "        Some(all) => show(outcome: write_file_bytes(path: file, data: all))\n"
        "        None => print(text: \"none\")\n"
        "    }\n"
        "    match read_file_bytes(path: file) {\n"
        "        Ok(back) => print(text: (back.to_list() == values).to_string())\n"
        "        Error(problem) => print(text: problem.name())\n"
        "    }\n"
        "    let mut last: Bytes = Bytes.empty()\n"
        "    last.push(byte: 255)\n"
        "    show(outcome: append_file_bytes(path: file, data: last))\n"
        "    match read_file_bytes(path: file) {\n"
        "        Ok(back) => print(text: back.length().to_string())\n"
        "        Error(problem) => print(text: problem.name())\n"
        "    }\n";
    const Outcome run = command(azri::Command::run, program("io.stdout, io.fs", body, show_item));
    CAPTURE(run.err);
    REQUIRE(run.code == 0);
    CHECK(run.out == "ok\ntrue\nok\n257\n");
    std::string expected;
    for (int byte = 0; byte < 256; ++byte) {
        expected.push_back(static_cast<char>(byte));
    }
    expected.push_back('\xFF');
    CHECK(file_bytes(file) == expected);
    const vm::Value read = vm::read_file_bytes(utf8(file));
    REQUIRE(outcome_of(read) == "ok");
    CHECK(read.items().at(0).text() == expected);
}

TEST_CASE("read_file_bytes never validates UTF-8; read_text_file still does") {
    const azri_test::ScratchDir dir("bytes_test");
    const fs::path file = dir.path() / "raw.bin";
    std::ofstream(file, std::ios::binary) << std::string("\xFF\xFE\0\xC0\x80", 5);
    CHECK(outcome_of(vm::read_text_file(utf8(file))) == "InvalidUtf8");
    const vm::Value read = vm::read_file_bytes(utf8(file));
    REQUIRE(outcome_of(read) == "ok");
    CHECK(read.items().at(0).text() == std::string("\xFF\xFE\0\xC0\x80", 5));
    CHECK(outcome_of(vm::read_file_bytes(utf8(dir.path() / "missing.bin"))) == "NotFound");
    CHECK(outcome_of(vm::read_file_bytes(utf8(dir.path()))) == "Other");  // a directory
}

TEST_CASE("a path with a NUL is Error(Other) in every byte file built-in and touches no file") {
    const azri_test::ScratchDir dir("bytes_test");
    const fs::path file = dir.path() / "a.bin";
    std::ofstream(file, std::ios::binary) << "a";
    CHECK(outcome_of(vm::read_file_bytes(utf8(file) + std::string("\0.bak", 5))) == "Other");
    const std::string cut = utf8(dir.path() / "cut") + "\\0.bak";
    const std::string body =
        "    show(outcome: write_file_bytes(path: \"" + cut + "\", data: Bytes.empty()))\n"
        "    show(outcome: append_file_bytes(path: \"" + cut + "\", data: Bytes.empty()))\n"
        "    match read_file_bytes(path: \"" + utf8(file) + "\\0\") {\n"
        "        Ok(_) => print(text: \"ok\")\n"
        "        Error(problem) => print(text: problem.name())\n"
        "    }\n";
    const Outcome run = command(azri::Command::run, program("io.stdout, io.fs", body, show_item));
    CAPTURE(run.err);
    REQUIRE(run.code == 0);
    CHECK(run.out == "Other\nOther\nOther\n");
    CHECK_FALSE(fs::exists(dir.path() / "cut"));
    CHECK(file_bytes(file) == "a");
}

TEST_CASE("write_stdout and write_stderr write the bytes exactly, 0x00 and 0xFF included") {
    const std::string body = "    let mut data: Bytes = Bytes.empty()\n"
                             "    data.push(byte: 0)\n"
                             "    data.push(byte: 255)\n"
                             "    data.push(byte: 10)\n"
                             "    write_stdout(data: data)\n"
                             "    write_stderr(data: data)\n"
                             "    print(text: \"done\")\n";
    const std::string text = program("io.stdout, io.stderr", body);
    const std::string bytes("\0\xFF\n", 3);
    const Outcome captured = command(azri::Command::run, text);
    CHECK(captured.code == 0);
    CHECK(captured.out == bytes + "done\n");
    CHECK(captured.err == bytes);
    // A child `azri run`: on Windows both streams are binary, so LF stays LF.
    const azri_test::ScratchDir dir("bytes_test");
    const fs::path path = dir.path() / "bytes_demo.azr";
    std::ofstream(path, std::ios::binary) << text;
    const std::vector<std::string> argv{AZRI_EXE, "run", azri::ai::path_utf8(path)};
    const azri::ai::ProcessResult child = azri::ai::run_process(argv, dir.path(), "", 60s);
    CAPTURE(child.err);
    CHECK_FALSE(child.timed_out);
    CHECK(child.exit_code == 0);
    CHECK(child.out == bytes + "done\n");
    CHECK(child.err == bytes);
}

TEST_CASE("read_stdin_bytes reads the input once, its bytes unchanged; a failed read is empty") {
    const std::string body = "    let first: Bytes = read_stdin_bytes()\n"
                             "    print(text: first.length().to_string())\n"
                             "    let all: List<Int64> = first.to_list()\n"
                             "    for byte: Ref<Int64> in all {\n"
                             "        print(text: byte.value.to_string())\n"
                             "    }\n"
                             "    let second: Bytes = read_stdin_bytes()\n"
                             "    print(text: second.length().to_string())\n";
    const std::string text = program("io.stdout, process", body);
    azri::RunHooks feeding;
    feeding.read_stdin = [] { return std::optional<std::string>(std::string("\xFF\0a", 3)); };
    CHECK(command(azri::Command::run, text, feeding).out == "3\n255\n0\n97\n0\n");
    azri::RunHooks failing;
    failing.read_stdin = [] { return std::optional<std::string>(); };
    CHECK(command(azri::Command::run, text, failing).out == "0\n0\n");
    CHECK(command(azri::Command::run, text).out == "0\n0\n");  // no reader: empty
}

TEST_CASE("to_utf8 accepts UTF-8 and refuses overlong, surrogate and truncated sequences") {
    CHECK(to_utf8("h\xC3\xA9llo") == "h\xC3\xA9llo");
    CHECK(to_utf8("") == "");
    CHECK(to_utf8(std::string("a\0b", 3)) == std::string("a\0b", 3));
    CHECK(to_utf8("\xF0\x9F\x98\x80") == "\xF0\x9F\x98\x80");
    for (const char* refused : {"\xC0\x80", "\xE0\x80\xAF", "\xF0\x80\x80\xAF",  // overlong
                                "\xED\xA0\x80", "\xED\xBF\xBF",                   // surrogates
                                "\xE2\x82", "\xF0\x9F\x98", "\xC3",               // truncated
                                "\xFF", "\x80"}) {
        CAPTURE(refused);
        CHECK_FALSE(to_utf8(refused).has_value());
    }
}

TEST_CASE("from_list takes exactly 0..255; to_list gives each byte back") {
    std::vector<vm::Value> items;
    for (const std::int64_t byte : {std::int64_t{0}, std::int64_t{128}, std::int64_t{255}}) {
        items.push_back(vm::make_signed(ir::Num::int64, byte));
    }
    const vm::Value some = bytes_call(Builtin::bytes_from_list, vm::make_vector(items));
    REQUIRE(some.tag() == ir::kSomeTag);
    CHECK(some.items().at(0).text() == std::string("\0\x80\xFF", 3));
    const vm::Value back = bytes_call(Builtin::bytes_to_list, some.items().at(0));
    REQUIRE(back.items().size() == 3);
    CHECK(back.items()[2].integer() == 255);
    for (const std::int64_t outside : {std::int64_t{-1}, std::int64_t{256}}) {
        std::vector<vm::Value> wrong = items;
        wrong.push_back(vm::make_signed(ir::Num::int64, outside));
        CHECK(bytes_call(Builtin::bytes_from_list, vm::make_vector(wrong)).tag() == ir::kNoneTag);
    }
}

TEST_CASE("push appends in place only to an unshared cell (copy on write)") {
    vm::Value original = vm::make_string("ab");
    vm::Value copy = original;
    REQUIRE(copy.cell() == original.cell());
    bytes_call(Builtin::bytes_push, vm::make_address(&copy), vm::make_signed(ir::Num::int64, 255));
    CHECK(copy.text() == "ab\xFF");
    CHECK(original.text() == "ab");
    CHECK(copy.cell() != original.cell());
    const void* own = copy.cell();
    bytes_call(Builtin::bytes_push, vm::make_address(&copy), vm::make_signed(ir::Num::int64, 0));
    CHECK(copy.cell() == own);
    CHECK(copy.text() == std::string("ab\xFF\0", 4));
}

TEST_CASE("String behaves as before: UTF-8 boundaries, byte_at, find") {
    const std::string body = "    let text: String = \"h\\u{E9}\"\n"
                             "    print(text: text.slice(start: 0, end: 3))\n"
                             "    print(text: text.byte_at(index: 1).to_string())\n"
                             "    print(text: text.length().to_string())\n"
                             "    print(text: text.find(part: \"\\u{E9}\").is_some().to_string())\n";
    const Outcome run = command(azri::Command::run, program("io.stdout", body));
    CAPTURE(run.err);
    REQUIRE(run.code == 0);
    CHECK(run.out == "h\xC3\xA9\n195\n3\ntrue\n");
    check_panic("    let text: String = \"h\\u{E9}\"\n"
                "    print(text: text.slice(start: 0, end: 2))\n",
                "AZ-P0007");
}
