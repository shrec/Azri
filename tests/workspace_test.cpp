// Tests of azri::Workspace (Docs/plans/2026-12-07-azri-p2a.md, "Workspace
// paths", "Edits", "Transactions", "Out-of-band changes", "Explain"). Every file
// a test writes lives under `.scratch/workspace_test/` of the source tree and is
// removed when the test ends. Expected hashes and diagnostics are computed with
// the same public functions a host would use, so every reply is compared as exact
// text.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/hash.hpp"
#include "azri/lexer.hpp"
#include "azri/outline.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/workspace.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kCalc = R"azr(module Calc

fn add(a: Int64, b: Int64) -> Int64
effects: none
{
    return a + b
}

fn twice(x: Int64) -> Int64
effects: none
{
    return add(a: x, b: x)
}

test add {
    case "adds":
        expect add(a: 1, b: 2) == 3
}

test twice {
    case "doubles":
        expect twice(x: 2) == 4
}
)azr";

constexpr std::string_view kExtra = R"azr(module Extra

fn one() -> Int64
effects: none
{
    return 1
}

test one {
    case "is one":
        expect one() == 1
}
)azr";

// `fn add` with its operands swapped, in canonical layout.
constexpr std::string_view kSwappedAdd =
    "fn add(a: Int64, b: Int64) -> Int64\neffects: none\n{\n    return b + a\n}";

// `fn add` with a type error: it returns a Bool.
constexpr std::string_view kBadAdd =
    "fn add(a: Int64, b: Int64) -> Int64\neffects: none\n{\n    return true\n}";

// A unique directory of the source tree's `.scratch/` per instance (scratch_dir.hpp),
// removed with its files.
class Scratch {
public:
    Scratch() : dir_("workspace_test") {}

    const fs::path& directory() const { return dir_.path(); }

    fs::path path(const std::string& name) const { return directory() / name; }

    bool exists(const std::string& name) const { return fs::exists(path(name)); }

    void write(const std::string& name, std::string_view content) const {
        const fs::path target = path(name);
        fs::create_directories(target.parent_path());
        std::ofstream file(target, std::ios::binary | std::ios::trunc);
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    std::string read(const std::string& name) const {
        std::ifstream in(path(name), std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

private:
    azri_test::ScratchDir dir_;
};

// The lex and parse result of `text` as the workspace file `name`.
struct Parsed {
    azri::SourceFile source;
    std::vector<azri::Diagnostic> diagnostics;
    std::vector<azri::OutlineItem> items;
    std::string formatted;  // empty when the text does not parse
};

Parsed parse_text(const std::string& name, const std::string& text) {
    Parsed parsed{azri::SourceFile(name, text), {}, {}, {}};
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(parsed.source, sink);
    const azri::ast::File tree = azri::parse(parsed.source, tokens, sink);
    parsed.diagnostics = sink.all();
    if (!sink.has_errors()) {
        parsed.items = azri::outline(parsed.source, tree);
        parsed.formatted = azri::format_file(parsed.source, tree);
    }
    return parsed;
}

std::string canonical(const std::string& name, const std::string& text) {
    const Parsed parsed = parse_text(name, text);
    REQUIRE_FALSE(parsed.formatted.empty());
    return parsed.formatted;
}

const azri::OutlineItem& item_of(const Parsed& parsed, std::string_view address) {
    const azri::OutlineItem* item = azri::find_item(parsed.items, address);
    REQUIRE(item != nullptr);
    return *item;
}

// `<address> <first>-<last> <hash16>` and LF, for the item of `text`.
std::string line_of(const std::string& name, const std::string& text, std::string_view address) {
    const Parsed parsed = parse_text(name, text);
    return azri::outline_line(item_of(parsed, address)) + "\n";
}

std::string hash_of(const std::string& name, const std::string& text, std::string_view address) {
    const Parsed parsed = parse_text(name, text);
    return item_of(parsed, address).hash;
}

std::string text_of(const std::string& name, const std::string& text, std::string_view address) {
    const Parsed parsed = parse_text(name, text);
    return std::string(parsed.source.slice(item_of(parsed, address).span));
}

std::size_t span_end(const std::string& name, const std::string& text, std::string_view address) {
    const Parsed parsed = parse_text(name, text);
    return item_of(parsed, address).span.end;
}

std::string outline_of(const std::string& name, const std::string& text) {
    const Parsed parsed = parse_text(name, text);
    return azri::render_outline(parsed.source, parsed.items);
}

// The rendered lex and parse diagnostics of a text that does not parse.
std::string parse_errors(const std::string& name, const std::string& text) {
    const Parsed parsed = parse_text(name, text);
    REQUIRE(parsed.formatted.empty());
    return azri::render_text(parsed.source, parsed.diagnostics);
}

// The rendered diagnostics of check_source.
std::string check_text(const std::string& name, const std::string& text) {
    const azri::SourceFile source(name, text);
    const azri::CheckResult checked = azri::check_source(source);
    return azri::render_text(source, checked.diagnostics);
}

std::size_t count_of(const std::string& name, const std::string& text, azri::Severity severity) {
    const azri::SourceFile source(name, text);
    const azri::CheckResult checked = azri::check_source(source);
    return static_cast<std::size_t>(
        std::count_if(checked.diagnostics.begin(), checked.diagnostics.end(),
                      [severity](const azri::Diagnostic& d) { return d.severity == severity; }));
}

std::string replaced(const std::string& text, std::string_view from, std::string_view to) {
    const std::size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    std::string out = text;
    out.replace(at, from.size(), to);
    return out;
}

azri::EditRequest request(std::string file, std::string op, std::string symbol,
                          std::string hash, std::string text) {
    azri::EditRequest out;
    out.file = std::move(file);
    out.op = std::move(op);
    out.symbol = std::move(symbol);
    out.hash = std::move(hash);
    out.text = std::move(text);
    return out;
}

// A workspace on the scratch directory holding `calc.azr` in canonical layout.
struct Fixture {
    Scratch scratch;
    std::string original = canonical("calc.azr", std::string(kCalc));
    azri::Workspace workspace{scratch.directory()};

    Fixture() { scratch.write("calc.azr", original); }

    std::string disk() const { return scratch.read("calc.azr"); }

    std::string hash(std::string_view address) const {
        return hash_of("calc.azr", original, address);
    }

    std::string item(std::string_view address) const {
        return text_of("calc.azr", original, address);
    }
};

}  // namespace

TEST_CASE("every invalid workspace path form is refused") {
    Fixture f;
    const auto refused = [&f](const std::string& path) {
        CAPTURE(path);
        const std::string expected = "refused: invalid path: " + path + "\n";
        const azri::Reply read = f.workspace.read(path, std::nullopt, std::nullopt);
        CHECK_FALSE(read.ok);
        CHECK(read.text == expected);
        const azri::Reply edit =
            f.workspace.edit(request(path, "create", "", "", std::string(kCalc)));
        CHECK_FALSE(edit.ok);
        CHECK(edit.text == expected);
        CHECK(f.workspace.check(path).text == expected);
        CHECK(f.workspace.explain(path, "fn add").text == expected);
    };
    SUBCASE("absolute") {
        refused("C:/calc.azr");
        refused("//server/calc.azr");
    }
    SUBCASE("leading slash") { refused("/calc.azr"); }
    SUBCASE("backslash") {
        refused("\\calc.azr");
        refused("sub\\calc.azr");
    }
    SUBCASE("colon") {
        refused(":calc.azr");
        refused("sub:calc.azr");
    }
    SUBCASE("empty segment") {
        refused("");
        refused("sub//calc.azr");
    }
    SUBCASE("dot segment") {
        refused("./calc.azr");
        refused("sub/./calc.azr");
    }
    SUBCASE("dot-dot segment") {
        refused("../calc.azr");
        refused("sub/../calc.azr");
        refused("../workspace_escape.azr");
    }
    SUBCASE("missing .azr suffix") {
        refused("calc");
        refused("calc.txt");
        refused("calc.azr/");
    }
    SUBCASE("a segment ending in a dot or a space") {
        refused("sub./calc.azr");
        refused(".. /calc.azr");
    }
    SUBCASE("a control byte, NUL included") {
        refused(std::string("a\0.azr", 6));
        refused("a\tb.azr");
        refused("a\x7f" "b.azr");
    }
    CHECK_FALSE(fs::exists(f.scratch.directory().parent_path() / "workspace_escape.azr"));
    CHECK(f.disk() == f.original);
}

TEST_CASE("read returns the outline, one item or a line range") {
    Fixture f;
    const azri::Reply outline = f.workspace.read("calc.azr", std::nullopt, std::nullopt);
    CHECK(outline.ok);
    CHECK(outline.text == outline_of("calc.azr", f.original));
    CHECK(outline.text.starts_with("calc.azr " + azri::hash16(f.original) + " "));

    const azri::Reply item = f.workspace.read("calc.azr", "fn add", std::nullopt);
    CHECK(item.ok);
    CHECK(item.text == line_of("calc.azr", f.original, "fn add") + f.item("fn add") + "\n");

    const azri::Reply lines = f.workspace.read("calc.azr", std::nullopt, "3-4");
    CHECK(lines.ok);
    CHECK(lines.text == "calc.azr " + azri::hash16(f.original) +
                            " 3-4\nfn add(a: Int64, b: Int64) -> Int64\neffects: none\n");
    for (const char* range_text : {"0-1", "4-3", "1-999", "x", "1-"}) {
        const std::string range = range_text;
        CAPTURE(range);
        const azri::Reply bad = f.workspace.read("calc.azr", std::nullopt, range);
        CHECK_FALSE(bad.ok);
        CHECK(bad.text == "refused: invalid lines: " + range + "\n");
    }

    CHECK(f.workspace.read("calc.azr", "fn ad", std::nullopt).text ==
          "refused: unknown symbol fn ad; did you mean fn add\n");
    CHECK(f.workspace.read("calc.azr", "fn zzzzzzz", std::nullopt).text ==
          "refused: unknown symbol fn zzzzzzz\n");
    const azri::Reply missing = f.workspace.read("nope.azr", std::nullopt, std::nullopt);
    CHECK_FALSE(missing.ok);
    CHECK(missing.text == "refused: no such file: nope.azr\n");
}

TEST_CASE("create commits a new file and is refused for an existing or non-parsing file") {
    Fixture f;
    const std::string after = canonical("extra.azr", std::string(kExtra));
    const azri::Reply created =
        f.workspace.edit(request("extra.azr", "create", "", "", std::string(kExtra)));
    CHECK(created.ok);
    CHECK(created.text == "committed r1\n" + line_of("extra.azr", after, "module Extra") +
                              line_of("extra.azr", after, "fn one") +
                              line_of("extra.azr", after, "test one") + "file extra.azr " +
                              azri::hash16(after) + "\n" + check_text("extra.azr", after));
    CHECK(f.scratch.read("extra.azr") == after);
    CHECK_FALSE(f.scratch.exists("extra.azr.azri-tmp"));

    const azri::Reply exists =
        f.workspace.edit(request("calc.azr", "create", "", "", std::string(kCalc)));
    CHECK_FALSE(exists.ok);
    CHECK(exists.text == "refused: file exists\n");
    CHECK(f.disk() == f.original);

    const std::string broken = "module Broken\n\nfn broken(\n";
    const azri::Reply unparsed = f.workspace.edit(request("broken.azr", "create", "", "", broken));
    CHECK_FALSE(unparsed.ok);
    CHECK(unparsed.text == "refused: does not parse\n" + parse_errors("broken.azr", broken));
    CHECK_FALSE(f.scratch.exists("broken.azr"));

    // A file staged in the open transaction exists too.
    REQUIRE(f.workspace.begin("tester", std::nullopt).ok);
    const std::string staged_text = canonical("sub/staged.azr", "module Staged\n");
    const azri::Reply staged =
        f.workspace.edit(request("sub/staged.azr", "create", "", "", "module Staged\n"));
    CHECK(staged.ok);
    CHECK(staged.text == "staged\n" + line_of("sub/staged.azr", staged_text, "module Staged") +
                             "file sub/staged.azr " + azri::hash16(staged_text) + "\n" +
                             check_text("sub/staged.azr", staged_text));
    const azri::Reply again =
        f.workspace.edit(request("sub/staged.azr", "create", "", "", "module Staged\n"));
    CHECK_FALSE(again.ok);
    CHECK(again.text == "refused: file exists\n");
    CHECK(f.workspace.rollback().ok);
    CHECK_FALSE(f.scratch.exists("sub/staged.azr"));
}

TEST_CASE("replace commits with the current hash; the old hash is stale afterwards") {
    Fixture f;
    const std::string after = replaced(f.original, f.item("fn add"), kSwappedAdd);
    const azri::EditRequest swap =
        request("calc.azr", "replace", "fn add", f.hash("fn add"), std::string(kSwappedAdd));
    const azri::Reply reply = f.workspace.edit(swap);
    CHECK(reply.ok);
    CHECK(reply.text == "committed r1\n" + line_of("calc.azr", after, "fn add") +
                            "file calc.azr " + azri::hash16(after) + "\n" +
                            check_text("calc.azr", after));
    CHECK(f.disk() == after);

    const azri::Reply stale = f.workspace.edit(swap);
    CHECK_FALSE(stale.ok);
    CHECK(stale.text == "refused: stale: fn add changed\n" + line_of("calc.azr", after, "fn add") +
                            std::string(kSwappedAdd) + "\n");
    CHECK(f.disk() == after);
}

TEST_CASE("insert_after puts the items after the anchor") {
    Fixture f;
    const std::string added = "test add {\n    case \"zero\":\n        expect add(a: 0, b: 0) == 0\n}";
    const std::size_t end = span_end("calc.azr", f.original, "test twice");
    const std::string after = canonical(
        "calc.azr", f.original.substr(0, end) + "\n\n" + added + f.original.substr(end));
    const azri::Reply reply = f.workspace.edit(
        request("calc.azr", "insert_after", "test twice", f.hash("test twice"), added));
    CHECK(reply.ok);
    CHECK(reply.text == "committed r1\n" + line_of("calc.azr", after, "test add#2") +
                            "file calc.azr " + azri::hash16(after) + "\n" +
                            check_text("calc.azr", after));
    CHECK(f.disk() == after);
}

TEST_CASE("delete removes the item") {
    Fixture f;
    const std::string after = canonical("calc.azr", replaced(f.original, f.item("test add"), ""));
    const azri::Reply reply =
        f.workspace.edit(request("calc.azr", "delete", "test add", f.hash("test add"), ""));
    CHECK(reply.ok);
    CHECK(reply.text == "committed r1\nfile calc.azr " + azri::hash16(after) + "\n" +
                            check_text("calc.azr", after));
    CHECK(f.disk() == after);
    const azri::Reply gone = f.workspace.read("calc.azr", "test add", std::nullopt);
    CHECK_FALSE(gone.ok);
    CHECK(gone.text == "refused: unknown symbol test add\n");
}

TEST_CASE("replace, insert_after and delete refuse a stale or missing hash, an unknown symbol "
          "and a result that does not parse") {
    for (const char* op_name : {"replace", "insert_after", "delete"}) {
        const std::string op = op_name;
        CAPTURE(op);
        Fixture f;
        const std::string text = op == "delete" ? "" : "fn broken(";

        const azri::Reply stale =
            f.workspace.edit(request("calc.azr", op, "fn add", "0000000000000000", text));
        CHECK_FALSE(stale.ok);
        CHECK(stale.text == "refused: stale: fn add changed\n" +
                                line_of("calc.azr", f.original, "fn add") + f.item("fn add") +
                                "\n");

        const azri::Reply missing = f.workspace.edit(request("calc.azr", op, "fn add", "", text));
        CHECK_FALSE(missing.ok);
        CHECK(missing.text == "refused: hash required\n");

        const azri::Reply suggested =
            f.workspace.edit(request("calc.azr", op, "fn twise", f.hash("fn twice"), text));
        CHECK_FALSE(suggested.ok);
        CHECK(suggested.text == "refused: unknown symbol fn twise; did you mean fn twice\n");

        const azri::Reply unknown =
            f.workspace.edit(request("calc.azr", op, "struct Nothing", "0000000000000000", text));
        CHECK_FALSE(unknown.ok);
        CHECK(unknown.text == "refused: unknown symbol struct Nothing\n");

        // replace and insert_after splice a broken item in; delete drops the
        // module line. Either way the file no longer parses.
        std::string spliced;
        azri::EditRequest broken =
            request("calc.azr", op, "fn add", f.hash("fn add"), text);
        if (op == "replace") {
            spliced = replaced(f.original, f.item("fn add"), text);
        } else if (op == "insert_after") {
            const std::size_t end = span_end("calc.azr", f.original, "fn add");
            spliced = f.original.substr(0, end) + "\n\n" + text + f.original.substr(end);
        } else {
            broken = request("calc.azr", op, "module Calc", f.hash("module Calc"), "");
            spliced = replaced(f.original, f.item("module Calc"), "");
        }
        const azri::Reply unparsed = f.workspace.edit(broken);
        CHECK_FALSE(unparsed.ok);
        CHECK(unparsed.text == "refused: does not parse\n" + parse_errors("calc.azr", spliced));
        CHECK(f.disk() == f.original);
    }
}

TEST_CASE("a type error is refused outside a transaction and staged inside one") {
    Fixture f;
    const std::string after = replaced(f.original, f.item("fn add"), kBadAdd);
    const std::string errors = check_text("calc.azr", after);
    REQUIRE(count_of("calc.azr", after, azri::Severity::error) > 0);
    const azri::EditRequest bad =
        request("calc.azr", "replace", "fn add", f.hash("fn add"), std::string(kBadAdd));

    const azri::Reply refused = f.workspace.edit(bad);
    CHECK_FALSE(refused.ok);
    CHECK(refused.text == "refused: has errors\n" + errors);
    CHECK(f.disk() == f.original);

    REQUIRE(f.workspace.begin("tester", "P2a-03").ok);
    const azri::Reply staged = f.workspace.edit(bad);
    CHECK(staged.ok);
    CHECK(staged.text == "staged\n" + line_of("calc.azr", after, "fn add") + "file calc.azr " +
                             azri::hash16(after) + "\n" + errors);
    CHECK(f.disk() == f.original);

    // check reads the staged text during the transaction.
    CHECK(f.workspace.check("calc.azr").text == errors);

    // A staged file with an error fails commit; the transaction stays open.
    const azri::Reply commit = f.workspace.commit();
    CHECK_FALSE(commit.ok);
    CHECK(commit.text == "refused: errors in calc.azr\n" + errors);
    CHECK(f.workspace.in_transaction());
    CHECK(f.disk() == f.original);
    CHECK_FALSE(f.scratch.exists("calc.azr.azri-tmp"));

    // rollback restores the cached view.
    CHECK(f.workspace.rollback().text == "rolled back\n");
    CHECK_FALSE(f.workspace.in_transaction());
    CHECK(f.workspace.check("calc.azr").text == "ok\n");
    CHECK(f.workspace.read("calc.azr", std::nullopt, std::nullopt).text ==
          outline_of("calc.azr", f.original));
}

TEST_CASE("a misformatted replacement is committed in canonical layout") {
    Fixture f;
    const std::string messy = "fn   add(a:Int64,b:Int64)->Int64\neffects:none\n{\n        return   b+a\n}";
    const std::string after = replaced(f.original, f.item("fn add"), kSwappedAdd);
    const azri::Reply reply =
        f.workspace.edit(request("calc.azr", "replace", "fn add", f.hash("fn add"), messy));
    CHECK(reply.ok);
    CHECK(reply.text == "committed r1\n" + line_of("calc.azr", after, "fn add") +
                            "file calc.azr " + azri::hash16(after) + "\n" +
                            check_text("calc.azr", after));
    CHECK(f.disk() == after);
}

TEST_CASE("transactions: one at a time, staged edits, commit writes every file") {
    Fixture f;
    CHECK(f.workspace.commit().text == "refused: no transaction\n");
    CHECK(f.workspace.rollback().text == "refused: no transaction\n");
    const azri::Reply begun = f.workspace.begin("tester", "P2a-03");
    CHECK(begun.ok);
    CHECK(begun.text == "begun\n");
    CHECK(f.workspace.in_transaction());
    const azri::Reply second = f.workspace.begin("tester", std::nullopt);
    CHECK_FALSE(second.ok);
    CHECK(second.text == "refused: transaction open\n");
    CHECK(f.workspace.commit().text == "refused: nothing staged\n");

    const std::string after = replaced(f.original, f.item("fn add"), kSwappedAdd);
    CHECK(f.workspace.edit(request("calc.azr", "replace", "fn add", f.hash("fn add"),
                                   std::string(kSwappedAdd)))
              .text.starts_with("staged\n"));
    CHECK(f.workspace.read("calc.azr", std::nullopt, std::nullopt).text ==
          outline_of("calc.azr", after));
    // A second edit of the staged file uses the staged hash.
    const std::string twice = f.item("fn twice");
    const std::string twice_hash = hash_of("calc.azr", after, "fn twice");
    const std::string new_twice = replaced(twice, "add(a: x, b: x)", "add(a: x, b: x + 0)");
    const std::string final_text = replaced(after, twice, new_twice);
    CHECK(f.workspace.edit(request("calc.azr", "replace", "fn twice", twice_hash, new_twice))
              .text.starts_with("staged\n"));
    CHECK(f.workspace.edit(request("extra.azr", "create", "", "", std::string(kExtra)))
              .text.starts_with("staged\n"));
    CHECK(f.disk() == f.original);
    CHECK_FALSE(f.scratch.exists("extra.azr"));

    const azri::Reply commit = f.workspace.commit();
    CHECK(commit.ok);
    CHECK(commit.text == "committed r1\n");
    CHECK_FALSE(f.workspace.in_transaction());
    CHECK(f.disk() == final_text);
    CHECK(f.scratch.read("extra.azr") == canonical("extra.azr", std::string(kExtra)));
    CHECK_FALSE(f.scratch.exists("calc.azr.azri-tmp"));
    CHECK_FALSE(f.scratch.exists("extra.azr.azri-tmp"));
}

TEST_CASE("a file changed on disk after begin fails commit") {
    Fixture f;
    REQUIRE(f.workspace.begin("tester", std::nullopt).ok);
    REQUIRE(f.workspace
                .edit(request("calc.azr", "replace", "fn add", f.hash("fn add"),
                              std::string(kSwappedAdd)))
                .ok);
    const std::string outside = f.original + "\n";
    f.scratch.write("calc.azr", outside);
    const azri::Reply commit = f.workspace.commit();
    CHECK_FALSE(commit.ok);
    CHECK(commit.text == "reloaded calc.azr\nrefused: changed on disk: calc.azr\n");
    CHECK(f.workspace.in_transaction());
    CHECK(f.disk() == outside);
    CHECK(f.workspace.rollback().ok);
}

TEST_CASE("a write failure in phase 1 leaves every file unchanged") {
    Fixture f;
    REQUIRE(f.workspace.begin("tester", std::nullopt).ok);
    REQUIRE(f.workspace
                .edit(request("calc.azr", "replace", "fn add", f.hash("fn add"),
                              std::string(kSwappedAdd)))
                .ok);
    REQUIRE(f.workspace.edit(request("zeta.azr", "create", "", "", "module Zeta\n")).ok);
    // A directory where zeta.azr's temporary copy goes makes its write fail
    // after calc.azr's temporary copy was written.
    fs::create_directories(f.scratch.path("zeta.azr.azri-tmp"));
    const azri::Reply failed = f.workspace.commit();
    CHECK_FALSE(failed.ok);
    CHECK(failed.text == "refused: write failed: zeta.azr\n");
    CHECK(f.workspace.in_transaction());
    CHECK(f.disk() == f.original);
    CHECK_FALSE(f.scratch.exists("calc.azr.azri-tmp"));
    CHECK_FALSE(f.scratch.exists("zeta.azr"));

    fs::remove(f.scratch.path("zeta.azr.azri-tmp"));
    const azri::Reply commit = f.workspace.commit();
    CHECK(commit.text == "committed r1\n");
    CHECK(f.disk() == replaced(f.original, f.item("fn add"), kSwappedAdd));
    CHECK(f.scratch.read("zeta.azr") == canonical("zeta.azr", "module Zeta\n"));
}

// Variant used: a directory named `z.azr` made on disk after `z.azr` was staged
// by create. The "changed on disk" check lets it through, since a directory is
// no file, just as before. So phase 1 writes every temporary copy, phase 2
// renames `a.azr` and `extra.azr` (the staged map orders a.azr < extra.azr <
// z.azr), and the rename onto the directory fails on Windows and on Linux. Both
// renamed files are put back: the created `a.azr` is removed and the replaced
// `extra.azr` gets its old bytes.
TEST_CASE("a rename failure in phase 2 restores every file already renamed") {
    Fixture f;
    const auto temporary_left = [&f] {
        for (const fs::directory_entry& entry :
             fs::recursive_directory_iterator(f.scratch.directory())) {
            if (entry.path().extension() == ".azri-tmp") {
                return true;
            }
        }
        return false;
    };
    const std::string old_extra = canonical("extra.azr", std::string(kExtra));
    f.scratch.write("extra.azr", old_extra);
    const std::string new_one = "fn one() -> Int64\neffects: none\n{\n    return 1 + 0\n}";
    REQUIRE(f.workspace.begin("tester", std::nullopt).ok);
    REQUIRE(f.workspace.edit(request("a.azr", "create", "", "", "module A\n")).ok);
    REQUIRE(f.workspace
                .edit(request("extra.azr", "replace", "fn one",
                              hash_of("extra.azr", old_extra, "fn one"), new_one))
                .ok);
    REQUIRE(f.workspace.edit(request("z.azr", "create", "", "", "module Z\n")).ok);
    fs::create_directories(f.scratch.path("z.azr"));

    const azri::Reply failed = f.workspace.commit();
    CHECK_FALSE(failed.ok);
    CHECK(failed.text == "refused: rename failed: z.azr\n");
    CHECK(f.workspace.in_transaction());
    CHECK_FALSE(f.scratch.exists("a.azr"));
    CHECK(f.scratch.read("extra.azr") == old_extra);
    CHECK(f.disk() == f.original);
    CHECK_FALSE(temporary_left());

    // The cache still holds the disk view: once the directory is gone the same
    // transaction commits, with no `reloaded` line.
    fs::remove(f.scratch.path("z.azr"));
    CHECK(f.workspace.commit().text == "committed r1\n");
    CHECK(f.scratch.read("a.azr") == canonical("a.azr", "module A\n"));
    CHECK(f.scratch.read("extra.azr") ==
          canonical("extra.azr",
                    replaced(old_extra, text_of("extra.azr", old_extra, "fn one"), new_one)));
    CHECK(f.scratch.read("z.azr") == canonical("z.azr", "module Z\n"));
    CHECK_FALSE(temporary_left());
}

// Regression for a transient Windows rename refusal: another thread holds the
// commit target open through a std::ifstream (no FILE_SHARE_DELETE) for 150 ms,
// so the first renames over it fail with access denied and only the bounded
// retry in `rename_with_retry` lets the commit through. On POSIX, rename over an
// open file succeeds at once, so this test is a no-op there and passes trivially.
TEST_CASE("commit retries a phase-2 rename while another reader holds the target open") {
    Fixture f;
    const std::string old_extra = canonical("extra.azr", std::string(kExtra));
    f.scratch.write("extra.azr", old_extra);
    const std::string new_one = "fn one() -> Int64\neffects: none\n{\n    return 1 + 0\n}";
    REQUIRE(f.workspace.begin("tester", std::nullopt).ok);
    REQUIRE(f.workspace
                .edit(request("extra.azr", "replace", "fn one",
                              hash_of("extra.azr", old_extra, "fn one"), new_one))
                .ok);

    std::ifstream holder(f.scratch.path("extra.azr"), std::ios::binary);
    REQUIRE(holder.is_open());
    // std::jthread joins on scope exit, so a throw from commit() cannot leave a
    // joinable thread behind and abort the whole test binary.
    std::jthread releaser([held = std::move(holder)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        held.close();
    });

    const azri::Reply committed = f.workspace.commit();
    releaser.join();
    CHECK(committed.ok);
    CHECK(f.scratch.read("extra.azr") ==
          canonical("extra.azr",
                    replaced(old_extra, text_of("extra.azr", old_extra, "fn one"), new_one)));
}

// read_disk: only a status lookup that reports "not found", or a path naming no
// regular file, is no file; any other lookup error is `refused: cannot read
// <file>`. That error branch has no portable fixture: permission bits need
// chmod, which the test sandbox denies and Windows ACLs ignore, and an over-long
// name is an error on Linux but "not found" on Windows. So this case covers the
// boundary the fix moved: a missing file, a missing parent directory and a
// directory at the path stay `no such file`, never `cannot read`, and create
// still writes a file into a new directory.
TEST_CASE("a path that names no file is no such file, not unreadable") {
    Fixture f;
    fs::create_directories(f.scratch.path("dir.azr"));
    for (const char* name : {"absent.azr", "nowhere/absent.azr", "dir.azr"}) {
        const std::string file = name;
        CAPTURE(file);
        const azri::Reply reply = f.workspace.read(file, std::nullopt, std::nullopt);
        CHECK_FALSE(reply.ok);
        CHECK(reply.text == "refused: no such file: " + file + "\n");
    }
    const azri::Reply created =
        f.workspace.edit(request("nowhere/new.azr", "create", "", "", "module New\n"));
    CHECK(created.ok);
    CHECK(created.text.starts_with("committed r1\n"));
    CHECK(f.scratch.read("nowhere/new.azr") == canonical("nowhere/new.azr", "module New\n"));
}

TEST_CASE("a file changed on disk between calls is reloaded") {
    Fixture f;
    CHECK(f.workspace.read("calc.azr", std::nullopt, std::nullopt).text ==
          outline_of("calc.azr", f.original));
    const std::string outside = replaced(f.original, "return a + b", "return b + a");
    f.scratch.write("calc.azr", outside);
    CHECK(f.workspace.read("calc.azr", std::nullopt, std::nullopt).text ==
          "reloaded calc.azr\n" + outline_of("calc.azr", outside));
    CHECK(f.workspace.read("calc.azr", std::nullopt, std::nullopt).text ==
          outline_of("calc.azr", outside));

    // An edit with the hash read before an out-of-band change is stale.
    f.scratch.write("calc.azr", f.original);
    const azri::Reply stale = f.workspace.edit(request(
        "calc.azr", "replace", "fn add", hash_of("calc.azr", outside, "fn add"), f.item("fn add")));
    CHECK_FALSE(stale.ok);
    CHECK(stale.text == "reloaded calc.azr\nrefused: stale: fn add changed\n" +
                            line_of("calc.azr", f.original, "fn add") + f.item("fn add") + "\n");
    CHECK(f.disk() == f.original);

    fs::remove(f.scratch.path("calc.azr"));
    CHECK(f.workspace.check("calc.azr").text ==
          "reloaded calc.azr\nrefused: no such file: calc.azr\n");
}

TEST_CASE("check without a file covers subdirectories and skips dot-directories") {
    Fixture f;
    const std::string broken =
        "module B\n\nfn broken() -> Int64\neffects: none\n{\n    return true\n}\n";
    f.scratch.write("sub/deep/b.azr", broken);
    f.scratch.write(".azri/hidden.azr", "this is not azri\n");
    f.scratch.write("notes.txt", "not a source file\n");
    const std::size_t errors = count_of("calc.azr", f.original, azri::Severity::error) +
                               count_of("sub/deep/b.azr", broken, azri::Severity::error);
    const std::size_t warnings = count_of("calc.azr", f.original, azri::Severity::warning) +
                                 count_of("sub/deep/b.azr", broken, azri::Severity::warning);
    REQUIRE(errors > 0);
    const std::string listed = check_text("calc.azr", f.original) +
                               check_text("sub/deep/b.azr", broken);
    const azri::Reply all = f.workspace.check(std::nullopt);
    CHECK(all.ok);
    CHECK(all.text == listed + "2 files, " + std::to_string(errors) + " errors, " +
                          std::to_string(warnings) + " warnings\n");
    CHECK(all.text.find(".azri") == std::string::npos);
    CHECK(f.workspace.check("calc.azr").text == "ok\n");

    // During a transaction a file staged by create is checked too.
    REQUIRE(f.workspace.begin("tester", std::nullopt).ok);
    REQUIRE(f.workspace.edit(request("sub/fresh.azr", "create", "", "", "module Fresh\n")).ok);
    CHECK(f.workspace.check(std::nullopt).text.ends_with(
        "3 files, " + std::to_string(errors) + " errors, " +
        std::to_string(warnings + count_of("sub/fresh.azr", "module Fresh\n",
                                           azri::Severity::warning)) +
        " warnings\n"));
    CHECK(f.workspace.rollback().ok);
}

TEST_CASE("explain follows the Explain contract and needs a file without errors") {
    Fixture f;
    const azri::Reply add = f.workspace.explain("calc.azr", "fn add");
    CHECK(add.ok);
    CHECK(add.text == line_of("calc.azr", f.original, "fn add") +
                          "signature: fn add(a: Int64, b: Int64) -> Int64\n"
                          "effects: none\n"
                          "called by: fn twice, test add\n");
    // A test block has no symbol entry: its outline line only.
    CHECK(f.workspace.explain("calc.azr", "test add").text ==
          line_of("calc.azr", f.original, "test add"));
    CHECK(f.workspace.explain("calc.azr", "fn ad").text ==
          "refused: unknown symbol fn ad; did you mean fn add\n");

    const std::string bad = replaced(f.original, f.item("fn add"), kBadAdd);
    f.scratch.write("calc.azr", bad);
    const azri::Reply refused = f.workspace.explain("calc.azr", "fn twice");
    CHECK_FALSE(refused.ok);
    CHECK(refused.text == "reloaded calc.azr\nrefused: explain needs a file without errors\n" +
                              check_text("calc.azr", bad));
}
