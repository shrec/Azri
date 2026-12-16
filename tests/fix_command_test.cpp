// Tests of `azri fix [--json] <file.azr>` (toolchain reference §8.1), in-process
// through run_cli like tests/cli_test.cpp. Files a test writes live under
// `.scratch/fix_command_test-*` of the source tree and are removed when the test
// ends. Every fixture is in `azri fmt` layout, so AZ-E0007 never joins in.

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/cli.hpp"
#include "azri/json.hpp"
#include "azri/source.hpp"
#include "scratch_dir.hpp"

namespace {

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

// A unique directory of the source tree's `.scratch/` per instance, removed
// with its files.
class Scratch {
public:
    Scratch() : dir_("fix_command_test") {}

    std::string path(const std::string& name) const {
        return dir_.path().generic_string() + "/" + name;
    }

    std::string write(const std::string& name, const std::string& content) const {
        const std::string target = path(name);
        std::ofstream file(target, std::ios::binary | std::ios::trunc);
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
        return target;
    }

private:
    azri_test::ScratchDir dir_;
};

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        lines.push_back(line);
    }
    return lines;
}

// `path:<line>:` of the first byte of `needle` in `text`, the start of a fix line.
std::string at_line(const std::string& path, const std::string& text, std::string_view needle) {
    const std::size_t offset = text.find(needle);
    REQUIRE(offset != std::string::npos);
    const azri::LineColumn at =
        azri::SourceFile(path, text).location(static_cast<std::uint32_t>(offset));
    return path + ":" + std::to_string(at.line) + ":";
}

// `text` with the first `from` replaced by `to`.
std::string replaced(std::string text, std::string_view from, std::string_view to) {
    const std::size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
    return text;
}

// The error diagnostics of `azri check --json` on `path`.
std::size_t error_count(const std::string& path) {
    const Outcome check = cli({"check", "--json", path});
    std::size_t count = 0;
    for (const std::string& line : lines_of(check.err)) {
        count += line.find("\"severity\":\"error\"") != std::string::npos ? 1U : 0U;
    }
    return count;
}

// `s` is used by value twice: the first use is not its last (`.clone()`), the
// second is (`move `).
const std::string kOwner = program({
    "module Owner",
    "",
    "entry main() -> ExitCode",
    "effects: none",
    "{",
    "    let s: String = \"a\"",
    "    let t: String = s",
    "    let u: String = s",
    "    return ExitCode.Success",
    "}",
});

const std::string kOrder = program({
    "module Order",
    "",
    "fn add(a: Int64, b: Int64) -> Int64",
    "effects: none",
    "{",
    "    return a + b",
    "}",
    "",
    "entry main() -> ExitCode",
    "effects: none",
    "{",
    "    let total: Int64 = add(b: 2, a: 1)",
    "    return ExitCode.Success",
    "}",
});

}  // namespace

TEST_CASE("fix (a): a String gets .clone() before a later use and move at its last use") {
    const Scratch scratch;
    const std::string path = scratch.write("owner.azr", kOwner);
    const Outcome fixed = cli({"fix", path});
    CHECK(fixed.code == 0);
    CHECK(fixed.err.empty());
    std::string expected = replaced(kOwner, "let t: String = s", "let t: String = s.clone()");
    expected = replaced(expected, "let u: String = s", "let u: String = move s");
    CHECK(read_bytes(path) == expected);
    const std::vector<std::string> lines = lines_of(fixed.out);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].starts_with(at_line(path, kOwner, "let t")));
    CHECK(lines[1].starts_with(at_line(path, kOwner, "let u")));
    for (const std::string& line : lines) {
        CHECK(line.find(": fixed AZ-E0602 (") != std::string::npos);
        CHECK(line.back() == ')');
    }
    const Outcome check = cli({"check", path});
    CHECK(check.code == 0);
    CHECK(check.err.empty());
    // A second run finds nothing to fix.
    const Outcome again = cli({"fix", path});
    CHECK(again.code == 0);
    CHECK(again.out.empty());
    CHECK(read_bytes(path) == expected);
}

TEST_CASE("fix (b): an unused use line of a module other than the root is deleted") {
    const Scratch scratch;
    const std::string main_text = program({
        "module Main",
        "",
        "use Ledger",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    print(text: Ledger.zero().to_string())",
        "    return ExitCode.Success",
        "}",
    });
    const std::string ledger_text = program({
        "module Ledger",
        "",
        "use Pricing",
        "",
        "pub fn zero() -> Int64",
        "effects: none",
        "{",
        "    return 0",
        "}",
    });
    const std::string pricing_text = program({
        "module Pricing",
        "",
        "pub fn one() -> Int64",
        "effects: none",
        "{",
        "    return 1",
        "}",
    });
    const std::string root = scratch.write("main.azr", main_text);
    const std::string ledger = scratch.write("ledger.azr", ledger_text);
    const std::string pricing = scratch.write("pricing.azr", pricing_text);
    const Outcome fixed = cli({"fix", root});
    CHECK(fixed.code == 0);
    CHECK(fixed.err.empty());
    const std::vector<std::string> lines = lines_of(fixed.out);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].starts_with(ledger + ":3:1: fixed AZ-E0210 ("));
    CHECK(read_bytes(ledger) == replaced(ledger_text, "use Pricing\n\n", ""));
    CHECK(read_bytes(root) == main_text);
    CHECK(read_bytes(pricing) == pricing_text);
    CHECK(cli({"check", root}).code == 0);
}

TEST_CASE("fix (c): named arguments out of order are reordered (AZ-E0108)") {
    const Scratch scratch;
    const std::string path = scratch.write("order.azr", kOrder);
    const Outcome fixed = cli({"fix", path});
    CHECK(fixed.code == 0);
    CHECK(fixed.err.empty());
    const std::vector<std::string> lines = lines_of(fixed.out);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].starts_with(at_line(path, kOrder, "let total")));
    CHECK(lines[0].find(": fixed AZ-E0108 (") != std::string::npos);
    CHECK(read_bytes(path) == replaced(kOrder, "add(b: 2, a: 1)", "add(a: 1, b: 2)"));
    CHECK(cli({"check", path}).code == 0);
}

TEST_CASE("fix (d): a guess fix (AZ-E0201, AZ-E0207) or a warning's fix is never applied") {
    const Scratch scratch;
    // `amout` has the single near name `amount`: AZ-E0201 offers it as a fix.
    const std::string typo = program({
        "module Typo",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let amount: Int64 = 1",
        "    let total: Int64 = amout + 1",
        "    return ExitCode.Success",
        "}",
    });
    const std::string path = scratch.write("typo.azr", typo);
    const Outcome json = cli({"check", "--json", path});
    REQUIRE(json.err.find("\"code\":\"AZ-E0201\"") != std::string::npos);
    REQUIRE(json.err.find("\"fix\":") != std::string::npos);
    const Outcome check = cli({"check", path});
    const Outcome fixed = cli({"fix", path});
    CHECK(fixed.code == check.code);
    CHECK(fixed.code == 3);
    CHECK(fixed.out.empty());
    CHECK(fixed.err == check.err);
    CHECK(read_bytes(path) == typo);

    // `use Ledgr` beside ledger.azr: AZ-E0207 offers the near file as a fix.
    const Scratch modules;
    const std::string root_text = program({
        "module Main",
        "",
        "use Ledgr",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    print(text: Ledgr.zero().to_string())",
        "    return ExitCode.Success",
        "}",
    });
    const std::string root = modules.write("main.azr", root_text);
    modules.write("ledger.azr", program({"module Ledger", "", "pub fn zero() -> Int64",
                                         "effects: none", "{", "    return 0", "}"}));
    const Outcome loaded = cli({"check", "--json", root});
    REQUIRE(loaded.err.find("\"code\":\"AZ-E0207\"") != std::string::npos);
    REQUIRE(loaded.err.find("\"fix\":") != std::string::npos);
    const Outcome unresolved = cli({"fix", root});
    CHECK(unresolved.code == 3);
    CHECK(unresolved.out.empty());
    CHECK(unresolved.err.find("AZ-E0207") != std::string::npos);
    CHECK(read_bytes(root) == root_text);

    // AZ-W0001 would delete the function: a warning is never fixed.
    const std::string spare = program({
        "module Spare",
        "",
        "fn spare() -> Int64",
        "effects: none",
        "{",
        "    return 1",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    return ExitCode.Success",
        "}",
    });
    const std::string spare_path = scratch.write("spare.azr", spare);
    const Outcome warned = cli({"fix", spare_path});
    CHECK(warned.code == 0);
    CHECK(warned.out.empty());
    CHECK(warned.err.find("AZ-W0001") != std::string::npos);
    CHECK(read_bytes(spare_path) == spare);
}

TEST_CASE("fix (e): fixes of two stages take two rounds") {
    const Scratch scratch;
    const std::string text = program({
        "module Stages",
        "",
        "fn add(a: Int64, b: Int64) -> Int64",
        "effects: none",
        "{",
        "    return a + b",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let total: Int64 = add(b: 2, a: 1)",
        "    let s: String = \"a\"",
        "    let t: String = s",
        "    return ExitCode.Success",
        "}",
    });
    const std::string path = scratch.write("stages.azr", text);
    // The ownership stage runs only once the type stage is clean.
    const Outcome before = cli({"check", path});
    REQUIRE(before.err.find("AZ-E0108") != std::string::npos);
    REQUIRE(before.err.find("AZ-E0602") == std::string::npos);
    const Outcome fixed = cli({"fix", path});
    CHECK(fixed.code == 0);
    CHECK(fixed.err.empty());
    const std::vector<std::string> lines = lines_of(fixed.out);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].starts_with(at_line(path, text, "let total")));
    CHECK(lines[0].find(": fixed AZ-E0108 (") != std::string::npos);
    CHECK(lines[1].starts_with(at_line(path, text, "let t: String")));
    CHECK(lines[1].find(": fixed AZ-E0602 (") != std::string::npos);
    std::string expected = replaced(text, "add(b: 2, a: 1)", "add(a: 1, b: 2)");
    expected = replaced(expected, "let t: String = s", "let t: String = move s");
    CHECK(read_bytes(path) == expected);
}

TEST_CASE("fix (f, g): a clean file and a lexical error without a fix stay byte-identical") {
    const Scratch scratch;
    const std::string clean = program({
        "module Clean",
        "",
        "entry main() -> ExitCode",
        "effects: io.stdout",
        "{",
        "    print(text: \"hello\")",
        "    return ExitCode.Success",
        "}",
    });
    const std::string clean_path = scratch.write("clean.azr", clean);
    const Outcome untouched = cli({"fix", clean_path});
    CHECK(untouched.code == 0);
    CHECK(untouched.out.empty());
    CHECK(untouched.err.empty());
    CHECK(read_bytes(clean_path) == clean);

    const std::string lexical = program({
        "module Lexical",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let value: Int64 = 007",
        "    return ExitCode.Success",
        "}",
    });
    const std::string lexical_path = scratch.write("lexical.azr", lexical);
    const Outcome refused = cli({"fix", lexical_path});
    CHECK(refused.code == 3);
    CHECK(refused.out.empty());
    CHECK(refused.err.find("AZ-E0005") != std::string::npos);
    CHECK(refused.err == cli({"check", lexical_path}).err);
    CHECK(read_bytes(lexical_path) == lexical);
}

TEST_CASE("fix (h): --json prints one object per applied fix") {
    const Scratch scratch;
    const std::string path = scratch.write("owner.azr", kOwner);
    const Outcome fixed = cli({"fix", "--json", path});
    CHECK(fixed.code == 0);
    CHECK(fixed.err.empty());
    const std::vector<std::string> lines = lines_of(fixed.out);
    REQUIRE(lines.size() == 2);
    const std::vector<std::string> needles{"let t", "let u"};
    for (std::size_t index = 0; index < lines.size(); ++index) {
        CAPTURE(lines[index]);
        const std::optional<azri::Json> object = azri::parse_json(lines[index]);
        REQUIRE(object.has_value());
        REQUIRE(object->is_object());
        CHECK(object->members().size() == 5);
        const azri::Json* file = object->find("file");
        const azri::Json* line = object->find("line");
        const azri::Json* column = object->find("column");
        const azri::Json* code = object->find("code");
        const azri::Json* title = object->find("title");
        REQUIRE(file != nullptr);
        REQUIRE(line != nullptr);
        REQUIRE(column != nullptr);
        REQUIRE(code != nullptr);
        REQUIRE(title != nullptr);
        CHECK(file->as_string() == std::optional<std::string_view>(path));
        const std::string expected_line = at_line(path, kOwner, needles[index]);
        CHECK(path + ":" + std::to_string(line->as_int64().value_or(0)) + ":" == expected_line);
        CHECK(column->as_int64().value_or(0) > 0);
        CHECK(code->as_string() == std::optional<std::string_view>("AZ-E0602"));
        REQUIRE(title->as_string().has_value());
        CHECK_FALSE(title->as_string()->empty());
    }
    CHECK(cli({"check", path}).code == 0);
}

TEST_CASE("fix (i): a round that raises the error count is retried one fix at a time") {
    // Each AZ-E0108 fix alone leaves the other, one error fewer. Both together
    // clear the type stage, and the ownership stage then reports three AZ-E0601
    // (no fix): more errors than before, so the round is undone. One at a time,
    // the first fix is kept and the second, which would raise the count from 1
    // to 3, is not.
    const Scratch scratch;
    const std::string text = program({
        "module Fallback",
        "",
        "fn add(a: Int64, b: Int64) -> Int64",
        "effects: none",
        "{",
        "    return a + b",
        "}",
        "",
        "fn take(s: String) -> Unit",
        "effects: none",
        "{",
        "    let n: Int64 = s.length()",
        "}",
        "",
        "entry main() -> ExitCode",
        "effects: none",
        "{",
        "    let first: Int64 = add(b: 2, a: 1)",
        "    let second: Int64 = add(b: 4, a: 3)",
        "    let x: String = \"x\"",
        "    take(s: move x)",
        "    take(s: move x)",
        "    let y: String = \"y\"",
        "    take(s: move y)",
        "    take(s: move y)",
        "    let z: String = \"z\"",
        "    take(s: move z)",
        "    take(s: move z)",
        "    return ExitCode.Success",
        "}",
    });
    const std::string path = scratch.write("fallback.azr", text);
    const std::size_t before = error_count(path);
    REQUIRE(before == 2);
    // Together the two fixes raise the count (the reason the round is undone).
    const std::string both = replaced(replaced(text, "add(b: 2, a: 1)", "add(a: 1, b: 2)"),
                                      "add(b: 4, a: 3)", "add(a: 3, b: 4)");
    const Scratch probe;
    REQUIRE(error_count(probe.write("fallback.azr", both)) > before);

    const Outcome fixed = cli({"fix", path});
    CHECK(fixed.code == 3);
    const std::vector<std::string> lines = lines_of(fixed.out);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].starts_with(at_line(path, text, "let first")));
    CHECK(lines[0].find(": fixed AZ-E0108 (") != std::string::npos);
    CHECK(read_bytes(path) == replaced(text, "add(b: 2, a: 1)", "add(a: 1, b: 2)"));
    CHECK(fixed.err.find("AZ-E0108") != std::string::npos);
    CHECK(fixed.err.find("AZ-E0601") == std::string::npos);
    CHECK(error_count(path) <= before);
}

TEST_CASE("fix without a file, or with a second file, is a usage error") {
    const Scratch scratch;
    const std::string path = scratch.write("order.azr", kOrder);
    const std::string usage = cli({}).err;
    REQUIRE(usage.find("       azri fix [--json] <file.azr>\n") != std::string::npos);
    const Outcome missing = cli({"fix"});
    CHECK(missing.code == 2);
    CHECK(missing.out.empty());
    CHECK(missing.err == "azri: missing file argument\n" + usage);
    const Outcome json_only = cli({"fix", "--json"});
    CHECK(json_only.code == 2);
    CHECK(json_only.err == "azri: missing file argument\n" + usage);
    const std::string other = scratch.write("other.azr", kOrder);
    const Outcome extra = cli({"fix", path, other});
    CHECK(extra.code == 2);
    CHECK(extra.out.empty());
    CHECK(extra.err == "azri: unexpected argument '" + other + "'\n" + usage);
    CHECK(read_bytes(path) == kOrder);
    CHECK(read_bytes(other) == kOrder);
}
