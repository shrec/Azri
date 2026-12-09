// Tests of `azri skeleton` and the template store (toolchain reference §8.1, design
// 2026-12-08 §4): the embedded catalog, `--list` and `--show`, one insertion per
// template that is then filled and run, the refusals, and the effect rules. Files
// a test writes live in a unique directory under `.scratch/` of the source tree
// (scratch_dir.hpp) and are removed when the test ends.

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/skeleton.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;

struct Outcome {
    int code = 0;
    std::string out;
    std::string err;
};

// Runs the CLI with `words`, which stay alive for the whole call.
Outcome cli(const std::vector<std::string>& words) {
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    Outcome outcome;
    outcome.code = azri::run_cli(args, out, err);
    outcome.out = out.str();
    outcome.err = err.str();
    return outcome;
}

std::string program(std::initializer_list<std::string_view> lines) {
    std::string text;
    for (const std::string_view line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

std::string read_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

std::size_t count(const std::string& text, std::string_view part) {
    std::size_t found = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++found;
    }
    return found;
}

// A unique directory of the source tree's `.scratch/`, removed with its files.
class Scratch {
public:
    Scratch() : dir_("skeleton_test") {}

    std::string path(const std::string& name) const { return dir_.path().generic_string() + "/" + name; }

    std::string write(const std::string& name, const std::string& content) const {
        const std::string target = path(name);
        std::ofstream file(target, std::ios::binary | std::ios::trunc);
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
        return target;
    }

private:
    azri_test::ScratchDir dir_;
};

// Replaces the first `hole` body line after `fn <function>(` with `body` (lines
// of four-space indentation, each ending in LF).
std::string fill_hole(const std::string& text, const std::string& function,
                      const std::string& body) {
    constexpr std::string_view hole_line = "    hole\n";
    const std::size_t at = text.find("fn " + function + "(");
    REQUIRE(at != std::string::npos);
    const std::size_t hole = text.find(hole_line, at);
    REQUIRE(hole != std::string::npos);
    return text.substr(0, hole) + body + text.substr(hole + hole_line.size());
}

// Fills `function` like fill_hole and sets its `effects:` line to `effects`: filling
// a part declares exactly the effects its body uses, else AZ-E0502.
std::string fill_part(const std::string& text, const std::string& function,
                      const std::string& effects, const std::string& body) {
    const std::size_t at = text.find("fn " + function + "(");
    REQUIRE(at != std::string::npos);
    constexpr std::string_view marker = "\neffects: ";
    const std::size_t line = text.find(marker, at);
    REQUIRE(line != std::string::npos);
    const std::size_t end = text.find('\n', line + marker.size());
    REQUIRE(end != std::string::npos);
    const std::string with_effects =
        text.substr(0, line + marker.size()) + effects + text.substr(end);
    return fill_hole(with_effects, function, body);
}

// A one-function module (file `prog.azr`) whose function body is `body`.
std::string minimal(const std::string& signature, const std::string& effects,
                    const std::string& body = "hole") {
    return "module Prog\n\nfn " + signature + "\neffects: " + effects + "\n{\n    " + body + "\n}\n";
}

const std::string kParseProgram = program({
    "module Prog",
    "",
    "struct Entry { number: Int64, text: String }",
    "",
    "fn load(source: Ref<String>) -> Result<Vector<Entry>, String>",
    "effects: none",
    "{",
    "    hole",
    "}",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    let text: String = \"alpha\\r\\n\\r\\n  beta  \\n\\ngamma\"",
    "    match load(source: ref text) {",
    "        Ok(rows) => {",
    "            for row: Ref<Entry> in rows {",
    "                print(text: row.number.to_string().concat(other: \":\").concat(other: row.text))",
    "            }",
    "            return ExitCode.Success",
    "        }",
    "        Error(message) => {",
    "            print(text: message)",
    "            return ExitCode.Failure",
    "        }",
    "    }",
    "}",
});

// Like kParseProgram, but the user struct is a copy type (every field is copy).
const std::string kCopyParseProgram = program({
    "module Prog",
    "",
    "struct Entry { number: Int64 }",
    "",
    "fn load(source: Ref<String>) -> Result<Vector<Entry>, String>",
    "effects: none",
    "{",
    "    hole",
    "}",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    let text: String = \"a\\r\\n\\r\\n  b  \\n\\nc\"",
    "    match load(source: ref text) {",
    "        Ok(rows) => {",
    "            for row: Ref<Entry> in rows {",
    "                print(text: row.number.to_string())",
    "            }",
    "            return ExitCode.Success",
    "        }",
    "        Error(message) => {",
    "            print(text: message)",
    "            return ExitCode.Failure",
    "        }",
    "    }",
    "}",
});

const std::string kReadProgram = program({
    "module Prog",
    "",
    "fn load(path: String) -> ExitCode",
    "effects: io.stdout, io.stderr, io.fs",
    "{",
    "    hole",
    "}",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout, io.stderr, io.fs, process",
    "{",
    "    let arguments: Vector<String> = args()",
    "    return load(path: arguments[0].clone())",
    "}",
});

const std::string kReportProgram = program({
    "module Prog",
    "",
    "struct Row { name: String }",
    "",
    "fn show(rows: Ref<Vector<Row>>) -> ExitCode",
    "effects: io.stdout",
    "{",
    "    hole",
    "}",
    "",
    "entry main() -> ExitCode",
    "effects: io.stdout",
    "{",
    "    let mut rows: Vector<Row> = Vector<Row>.empty()",
    "    rows.push(x: Row { name: \"ann\" })",
    "    rows.push(x: Row { name: \"bob\" })",
    "    return show(rows: ref rows)",
    "}",
});

}  // namespace

TEST_CASE("every embedded template checks with no errors; each part body is exactly hole") {
    const std::vector<azri::Template>& catalog = azri::embedded_templates();
    REQUIRE(catalog.size() >= 3);
    for (const azri::Template& entry : catalog) {
        const azri::SourceFile source(entry.name + ".azr", entry.source);
        const azri::CheckResult checked = azri::check_source(source);
        CHECK_MESSAGE(!checked.has_errors(), entry.name);
        azri::DiagnosticSink sink;
        const std::vector<azri::Token> tokens = azri::lex(source, sink);
        const azri::ast::File tree = azri::parse(source, tokens, sink);
        std::string anchor;
        std::size_t placeholders = 0;
        std::size_t parts = 0;
        for (const azri::ast::Item& item : tree.items) {
            if (const auto* record = std::get_if<azri::ast::StructDecl>(&item.node)) {
                CHECK(record->name.name == "Item");
                ++placeholders;
            } else if (const auto* fn = std::get_if<azri::ast::FnDecl>(&item.node)) {
                if (anchor.empty()) {
                    anchor = fn->name.name;
                    continue;
                }
                ++parts;
                CHECK_MESSAGE(fn->name.name.starts_with(anchor + "_"), fn->name.name);
                CHECK_MESSAGE(source.slice(fn->body.span) == "{\n    hole\n}", fn->name.name);
            }
        }
        CHECK(placeholders <= 1);
        CHECK(parts >= 1);
    }
}

TEST_CASE("the embedded catalog is exactly the files of templates/") {
    const std::vector<azri::Template>& catalog = azri::embedded_templates();
    std::size_t files = 0;
    for (const fs::directory_entry& entry : fs::directory_iterator(AZRI_SOURCE_DIR "/templates")) {
        if (entry.path().extension() != ".azr") {
            continue;
        }
        ++files;
        const azri::Template* found = azri::find_template(catalog, entry.path().stem().string());
        REQUIRE(found != nullptr);
        CHECK(found->source == read_bytes(entry.path().string()));
    }
    CHECK(files == catalog.size());
}

TEST_CASE("--list prints each template with its shape; --show prints its source byte for byte") {
    const Outcome list = cli({"skeleton", "--list"});
    CHECK(list.code == 0);
    CHECK(list.err.empty());
    CHECK(list.out ==
          "parse_lines: (Ref<String>) -> Result<Vector<Item>, String>; effects: none\n"
          "read_file: (String) -> ExitCode; effects: io.stderr, io.fs\n"
          "report: (Ref<Vector<Item>>) -> ExitCode; effects: io.stdout\n");
    for (const char* name : {"parse_lines", "read_file", "report"}) {
        const Outcome shown = cli({"skeleton", "--show", name});
        CHECK(shown.code == 0);
        CHECK(shown.err.empty());
        CHECK(shown.out == read_bytes(std::string(AZRI_SOURCE_DIR "/templates/") + name + ".azr"));
    }
    const Outcome unknown = cli({"skeleton", "--show", "nope"});
    CHECK(unknown.code == 2);
    CHECK(contains(unknown.err, "unknown template 'nope'"));
    CHECK(cli({"skeleton", "--show"}).code == 2);
    CHECK(cli({"skeleton", "--list", "extra"}).code == 2);
    const Outcome bare = cli({"skeleton"});
    CHECK(bare.code == 2);
    CHECK(contains(bare.err, "usage: azri skeleton"));
}

TEST_CASE("parse_lines: inserted after FN, checked with one task, filled and run") {
    const Scratch scratch;
    const std::string file = scratch.write("prog.azr", kParseProgram);
    const Outcome inserted = cli({"skeleton", file, "load"});
    REQUIRE(inserted.code == 0);
    CHECK(inserted.err.empty());
    CHECK(inserted.out == "inserted template parse_lines: load_record\n");
    const std::string text = read_bytes(file);
    CHECK(contains(text, "let lines: Vector<String> = source.split(separator: \"\\n\")"));
    CHECK(contains(text, "let mut records: Vector<Entry> = Vector<Entry>.empty()"));
    CHECK(contains(text,
                   "fn load_record(records: Mut<Vector<Entry>>, line: Ref<String>, number: Int64) "
                   "-> Result<Unit, String>"));
    CHECK(contains(text, "try load_record(records: mut records, line: ref trimmed, number: number)"));
    CHECK_FALSE(contains(text, "push(x: move"));
    const std::size_t fn_at = text.find("\nfn load(");
    const std::size_t part_at = text.find("\nfn load_record(");
    const std::size_t entry_at = text.find("\nentry main(");
    REQUIRE(fn_at != std::string::npos);
    CHECK(fn_at < part_at);
    CHECK(part_at < entry_at);
    const Outcome checked = cli({"check", file});
    CHECK(checked.code == 0);
    CHECK(count(checked.err, "hole[AZ-H0001]") == 1);
    CHECK_FALSE(contains(checked.err, "error["));

    scratch.write("prog.azr",
                  fill_part(text, "load_record", "none",
                            "    records.push(x: Entry { number: number, text: line.clone() })\n"
                            "    return Ok(())\n"));
    const Outcome ran = cli({"run", file});
    CHECK(ran.code == 0);
    CHECK(ran.err.empty());
    CHECK(ran.out == "1:alpha\n3:beta\n5:gamma\n");
}

TEST_CASE("parse_lines: a copy user struct binds to Item too; filled, checked and run") {
    const Scratch scratch;
    const std::string file = scratch.write("prog.azr", kCopyParseProgram);
    const Outcome inserted = cli({"skeleton", file, "load"});
    REQUIRE(inserted.code == 0);
    CHECK(inserted.out == "inserted template parse_lines: load_record\n");
    const std::string text = read_bytes(file);
    const Outcome checked = cli({"check", file});
    CHECK(checked.code == 0);
    CHECK(count(checked.err, "hole[AZ-H0001]") == 1);
    CHECK_FALSE(contains(checked.err, "error["));

    scratch.write("prog.azr", fill_part(text, "load_record", "none",
                                        "    records.push(x: Entry { number: number })\n"
                                        "    return Ok(())\n"));
    const Outcome filled = cli({"check", file});
    CHECK(filled.code == 0);
    CHECK_FALSE(contains(filled.err, "error["));
    const Outcome ran = cli({"run", file});
    CHECK(ran.code == 0);
    CHECK(ran.err.empty());
    CHECK(ran.out == "1\n3\n5\n");
}

TEST_CASE("read_file: an FN with more effects than the anchor; parts get FN's effects; run") {
    const Scratch scratch;
    const std::string file = scratch.write("prog.azr", kReadProgram);
    const Outcome inserted = cli({"skeleton", file, "load"});
    REQUIRE(inserted.code == 0);
    CHECK(inserted.out == "inserted template read_file: load_text\n");
    const std::string text = read_bytes(file);
    CHECK(contains(text, "fn load_text(text: Ref<String>) -> ExitCode"));
    CHECK(count(text, "\neffects: io.stdout, io.stderr, io.fs\n") == 2);
    const Outcome checked = cli({"check", file});
    CHECK(checked.code == 0);
    CHECK(count(checked.err, "hole[AZ-H0001]") == 1);

    // Filling a part declares exactly the effects its body uses (AZ-E0502 names the extras):
    // this body only prints, while `load` itself still reads the file and reports to stderr.
    scratch.write("prog.azr", fill_part(text, "load_text", "io.stdout",
                                        "    print(text: text.clone())\n    return ExitCode.Success\n"));
    const std::string data = scratch.write("data.txt", "hello\nworld\n");
    const Outcome ran = cli({"run", file, data});
    CHECK(ran.code == 0);
    CHECK(ran.err.empty());
    CHECK(ran.out == "hello\nworld\n\n");
    const std::string missing = scratch.path("missing.txt");
    const Outcome failed = cli({"run", file, missing});
    CHECK(failed.code == 1);
    CHECK(failed.out.empty());
    CHECK(contains(failed.err, missing));
}

TEST_CASE("report: --template names it, --json reports it; the part is filled and run") {
    const Scratch scratch;
    const std::string file = scratch.write("prog.azr", kReportProgram);
    const Outcome inserted = cli({"skeleton", "--json", file, "show", "--template", "report"});
    REQUIRE(inserted.code == 0);
    CHECK(inserted.out == "{\"inserted\":true,\"template\":\"report\",\"parts\":[\"show_line\"]}\n");
    const std::string text = read_bytes(file);
    CHECK(contains(text, "fn show_line(item: Ref<Row>) -> String"));
    CHECK(contains(text, "for item: Ref<Row> in rows {"));
    CHECK(contains(text, "fn show_line(item: Ref<Row>) -> String\neffects: io.stdout\n"));
    // Filling a part declares exactly the effects its body uses (AZ-E0502 names the extras).
    scratch.write("prog.azr",
                  fill_part(text, "show_line", "none", "    return item.name.clone()\n"));
    const Outcome ran = cli({"run", file});
    CHECK(ran.code == 0);
    CHECK(ran.out == "ann\nbob\n");
}

TEST_CASE("refusals exit 1 and leave the file byte-identical") {
    const std::string read_shape = minimal("load(path: String) -> ExitCode", "io.stderr, io.fs");
    const std::string parse_shape =
        "module Prog\n\nstruct Entry { number: Int64 }\n\nfn load(records: Ref<String>) -> "
        "Result<Vector<Entry>, String>\neffects: none\n{\n    hole\n}\n";
    struct Case {
        std::string content;
        std::vector<std::string> words;
        int code;
        std::string message;
    };
    const std::vector<Case> cases = {
        {minimal("load(a: Int64) -> Int64", "none"), {"load"}, 1, "no template matches 'load'"},
        {read_shape, {"load", "--template", "report"}, 1, "template 'report' does not match 'load'"},
        {read_shape, {"load", "--template", "nope"}, 2, "unknown template 'nope'"},
        {read_shape, {"nope"}, 1, "no fn named 'nope'"},
        {minimal("load(path: String) -> ExitCode", "none", "return ExitCode.Success"),
         {"load"}, 1, "is not exactly `hole`"},
        {"module Prog\n\n\n" + read_shape.substr(13), {"load"}, 1, "the file has errors"},
        {"module Prog\n\nfn load_text(a: Int64) -> Int64\neffects: none\n{\n    return a\n}\n\n" +
             read_shape.substr(13),
         {"load"}, 1, "the part name 'load_text' is already declared"},
        {parse_shape, {"load"}, 1, "the parameter 'records' of 'load'"},
    };
    for (const Case& test : cases) {
        const Scratch scratch;
        const std::string file = scratch.write("prog.azr", test.content);
        std::vector<std::string> words = {"skeleton", file};
        words.insert(words.end(), test.words.begin(), test.words.end());
        const Outcome outcome = cli(words);
        CHECK_MESSAGE(outcome.code == test.code, test.message);
        CHECK_MESSAGE(contains(outcome.err, test.message), outcome.err);
        CHECK_MESSAGE(outcome.out.empty(), test.message);
        CHECK_MESSAGE(read_bytes(file) == test.content, test.message);
    }
}

TEST_CASE("no match lists the catalog; the refusal is one JSON object under --json") {
    const Scratch scratch;
    const std::string content = minimal("load(a: Int64) -> Int64", "none");
    const std::string file = scratch.write("prog.azr", content);
    const Outcome text = cli({"skeleton", file, "load"});
    CHECK(text.code == 1);
    CHECK(contains(text.err, "  read_file: (String) -> ExitCode; effects: io.stderr, io.fs\n"));
    const Outcome json = cli({"skeleton", "--json", file, "load"});
    CHECK(json.code == 1);
    CHECK(contains(json.err, "{\"refused\":\"no template matches 'load'\",\"candidates\":["));
    CHECK(read_bytes(file) == content);
}

TEST_CASE("a second skeleton on the same FN refuses") {
    const Scratch scratch;
    const std::string file = scratch.write("prog.azr", kReportProgram);
    REQUIRE(cli({"skeleton", file, "show"}).code == 0);
    const std::string after_first = read_bytes(file);
    const Outcome second = cli({"skeleton", file, "show"});
    CHECK(second.code == 1);
    CHECK(contains(second.err, "is not exactly `hole`"));
    CHECK(read_bytes(file) == after_first);
}

TEST_CASE("an FN missing an effect of the anchor does not match") {
    const Scratch scratch;
    const std::string content = minimal("load(path: String) -> ExitCode", "io.fs");
    const std::string file = scratch.write("prog.azr", content);
    const Outcome open = cli({"skeleton", file, "load"});
    CHECK(open.code == 1);
    CHECK(contains(open.err, "no template matches 'load'"));
    const Outcome named = cli({"skeleton", file, "load", "--template", "read_file"});
    CHECK(named.code == 1);
    CHECK(contains(named.err, "the function does not declare io.stderr"));
    CHECK(read_bytes(file) == content);
}

TEST_CASE("two templates of one shape are refused with both listed; a name picks one") {
    const Scratch scratch;
    const std::string file = scratch.write("prog.azr", kParseProgram);
    const azri::Template* parse = azri::find_template(azri::embedded_templates(), "parse_lines");
    REQUIRE(parse != nullptr);
    const std::vector<azri::Template> catalog = {{"first", parse->source}, {"second", parse->source}};
    const azri::SourceFile source(file, kParseProgram);
    const azri::SkeletonOutcome both = azri::insert_skeleton(source, "load", std::nullopt, catalog);
    CHECK_MESSAGE(!both.inserted, both.refusal);
    CHECK_MESSAGE(contains(both.refusal, "several templates match 'load'"), both.refusal);
    REQUIRE(both.candidates.size() == 2);
    CHECK(both.candidates[0].starts_with("first: "));
    CHECK(both.candidates[1].starts_with("second: "));
    CHECK(read_bytes(file) == kParseProgram);
    const azri::SkeletonOutcome picked =
        azri::insert_skeleton(source, "load", std::string_view("second"), catalog);
    CHECK(picked.inserted);
    CHECK(picked.template_name == "second");
    CHECK(read_bytes(file) == kParseProgram);
    const azri::SkeletonOutcome unknown =
        azri::insert_skeleton(source, "load", std::string_view("third"), catalog);
    CHECK_FALSE(unknown.inserted);
    CHECK(unknown.unknown_template);
}
