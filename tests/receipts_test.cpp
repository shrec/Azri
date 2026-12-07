// Tests of edit receipts (Docs/plans/2026-12-07-azri-p2a.md, "Receipts" and
// AZ-W0002): unified_diff, append_receipt, receipt_warning, the receipt a
// Workspace commit appends and the AZ-W0002 warning of Workspace::check. Every file
// a test writes lives under `.scratch/receipts_test/` of the source tree and is
// removed when the test ends.

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/hash.hpp"
#include "azri/json.hpp"
#include "azri/lexer.hpp"
#include "azri/outline.hpp"
#include "azri/parser.hpp"
#include "azri/receipts.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/workspace.hpp"

namespace {

namespace fs = std::filesystem;

// Each fixture's module line is the stem of the file it is written to (§5.1).
constexpr std::string_view kCalc =
    "module Calc\n\nfn one() -> Int64\neffects: none\n{\n    return 1\n}\n\n"
    "test one {\n    case \"is one\":\n        expect one() == 1\n}\n";

constexpr std::string_view kExtra =
    "module Extra\n\nfn two() -> Int64\neffects: none\n{\n    return 2\n}\n\n"
    "test two {\n    case \"is two\":\n        expect two() == 2\n}\n";

constexpr std::string_view kOneReturnsTwo =
    "fn one() -> Int64\neffects: none\n{\n    return 2\n}";

// `fn one` with a type error: it returns a Bool.
constexpr std::string_view kOneIsBad = "fn one() -> Int64\neffects: none\n{\n    return true\n}";

// A directory of the source tree's `.scratch/`, removed with its files.
class Scratch {
public:
    Scratch() {
        std::error_code ignored;
        fs::remove_all(directory(), ignored);
        fs::create_directories(directory());
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(directory(), ignored);
    }

    static fs::path directory() { return fs::path(AZRI_SOURCE_DIR "/.scratch/receipts_test"); }

    fs::path path(const std::string& name) const { return directory() / name; }

    bool exists(const std::string& name) const { return fs::exists(path(name)); }

    void write(const std::string& name, std::string_view content) const {
        const fs::path target = path(name);
        fs::create_directories(target.parent_path());
        std::ofstream file(target, std::ios::binary | std::ios::trunc);
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    // The bytes of the file, empty when there is none.
    std::string read(const std::string& name) const {
        std::ifstream in(path(name), std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
};

// A workspace on the scratch directory, committing as the author `tester`.
struct Fixture {
    Scratch scratch;
    azri::Workspace workspace{Scratch::directory(), "tester"};

    std::string receipts() const { return scratch.read(".azri/receipts.jsonl"); }
};

azri::EditRequest request(std::string file, std::string op, std::string symbol, std::string hash,
                          std::string text) {
    azri::EditRequest out;
    out.file = std::move(file);
    out.op = std::move(op);
    out.symbol = std::move(symbol);
    out.hash = std::move(hash);
    out.text = std::move(text);
    return out;
}

azri::EditRequest create(std::string file, std::string_view text) {
    return request(std::move(file), "create", "", "", std::string(text));
}

// The hash of the item `address` of `text`, as the workspace outline reports it.
std::string item_hash(const std::string& name, const std::string& text, std::string_view address) {
    const azri::SourceFile source(name, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    const std::vector<azri::OutlineItem> items = azri::outline(source, tree);
    const azri::OutlineItem* item = azri::find_item(items, address);
    REQUIRE(item != nullptr);
    return item->hash;
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = text.find('\n', start);
        REQUIRE(end != std::string::npos);  // every line ends in LF
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

std::string string_value(const azri::Json& value) {
    REQUIRE(value.is_string());
    return std::string(*value.as_string());
}

std::string string_member(const azri::Json& object, std::string_view key) {
    const azri::Json* value = object.find(key);
    REQUIRE(value != nullptr);
    return string_value(*value);
}

std::vector<std::string> strings_member(const azri::Json& object, std::string_view key) {
    const azri::Json* value = object.find(key);
    REQUIRE(value != nullptr);
    REQUIRE(value->is_array());
    std::vector<std::string> out;
    for (const azri::Json& item : value->items()) {
        out.push_back(string_value(item));
    }
    return out;
}

std::vector<std::string> keys_of(const azri::Json& object) {
    REQUIRE(object.is_object());
    std::vector<std::string> keys;
    for (const azri::Json::Member& member : object.members()) {
        keys.push_back(member.first);
    }
    return keys;
}

// `YYYY-MM-DDTHH:MM:SSZ`.
bool is_utc_seconds(std::string_view time) {
    constexpr std::string_view pattern = "dddd-dd-ddTdd:dd:ddZ";
    if (time.size() != pattern.size()) {
        return false;
    }
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const bool digit = time[i] >= '0' && time[i] <= '9';
        if (pattern[i] == 'd' ? !digit : time[i] != pattern[i]) {
            return false;
        }
    }
    return true;
}

struct ExpectedFile {
    std::string path;
    std::optional<std::string> before;
    std::string after;
    std::vector<std::string> added, changed, removed;
};

struct Expected {
    std::string id, author;
    std::optional<std::string> task;
    std::vector<ExpectedFile> files;
    std::string diff;
};

// Parses one receipt line back and asserts every field.
void check_receipt(const std::string& line, const Expected& want) {
    std::string error;
    const std::optional<azri::Json> parsed = azri::parse_json(line, &error);
    REQUIRE_MESSAGE(parsed.has_value(), (error));
    const azri::Json& receipt = *parsed;
    const std::vector<std::string> receipt_keys = {"id", "time", "author", "task", "files", "diff"};
    CHECK(keys_of(receipt) == receipt_keys);
    CHECK(azri::to_json(receipt) == line);
    CHECK(string_member(receipt, "id") == want.id);
    CHECK(is_utc_seconds(string_member(receipt, "time")));
    CHECK(string_member(receipt, "author") == want.author);
    const azri::Json* task = receipt.find("task");
    REQUIRE(task != nullptr);
    if (want.task) {
        CHECK(string_value(*task) == *want.task);
    } else {
        CHECK(task->is_null());
    }
    CHECK(string_member(receipt, "diff") == want.diff);

    const azri::Json* files = receipt.find("files");
    REQUIRE(files != nullptr);
    REQUIRE(files->is_array());
    REQUIRE(files->items().size() == want.files.size());
    const std::vector<std::string> file_keys = {"path",  "before",  "after",
                                                "added", "changed", "removed"};
    for (std::size_t i = 0; i < want.files.size(); ++i) {
        const azri::Json& file = files->items()[i];
        const ExpectedFile& expected = want.files[i];
        CHECK(keys_of(file) == file_keys);
        CHECK(string_member(file, "path") == expected.path);
        const azri::Json* before = file.find("before");
        REQUIRE(before != nullptr);
        if (expected.before) {
            CHECK(string_value(*before) == *expected.before);
        } else {
            CHECK(before->is_null());
        }
        CHECK(string_member(file, "after") == expected.after);
        CHECK(strings_member(file, "added") == expected.added);
        CHECK(strings_member(file, "changed") == expected.changed);
        CHECK(strings_member(file, "removed") == expected.removed);
    }
}

}  // namespace

TEST_CASE("unified_diff of a one-line change is the exact unified diff") {
    CHECK(azri::unified_diff("src/x.azr", "a\nb\nc\nd\ne\nf\ng\nh\n", "a\nb\nc\nD\ne\nf\ng\nh\n") ==
          "--- a/src/x.azr\n"
          "+++ b/src/x.azr\n"
          "@@ -1,7 +1,7 @@\n"
          " a\n"
          " b\n"
          " c\n"
          "-d\n"
          "+D\n"
          " e\n"
          " f\n"
          " g\n");
    // Three lines of context on both sides of a change deep inside the file.
    CHECK(azri::unified_diff("m.azr", "1\n2\n3\n4\n5\n6\n7\n8\n9\n", "1\n2\n3\n4\nX\n6\n7\n8\n9\n") ==
          "--- a/m.azr\n"
          "+++ b/m.azr\n"
          "@@ -2,7 +2,7 @@\n"
          " 2\n"
          " 3\n"
          " 4\n"
          "-5\n"
          "+X\n"
          " 6\n"
          " 7\n"
          " 8\n");
    // The last line changes: no context after it.
    CHECK(azri::unified_diff("e.azr", "a\nb\n", "a\nB\n") ==
          "--- a/e.azr\n+++ b/e.azr\n@@ -1,2 +1,2 @@\n a\n-b\n+B\n");
    // A pure insertion.
    CHECK(azri::unified_diff("i.azr", "a\nc\n", "a\nb\nc\n") ==
          "--- a/i.azr\n+++ b/i.azr\n@@ -1,2 +1,3 @@\n a\n+b\n c\n");
    CHECK(azri::unified_diff("same.azr", "a\nb\n", "a\nb\n").empty());
}

TEST_CASE("unified_diff of a new file and of a deletion are valid unified diffs") {
    CHECK(azri::unified_diff("n.azr", "", "x\ny\n") ==
          "--- a/n.azr\n+++ b/n.azr\n@@ -0,0 +1,2 @@\n+x\n+y\n");
    CHECK(azri::unified_diff("d.azr", "x\ny\n", "") ==
          "--- a/d.azr\n+++ b/d.azr\n@@ -1,2 +0,0 @@\n-x\n-y\n");
    CHECK(azri::unified_diff("none.azr", "", "").empty());
}

TEST_CASE("unified_diff marks a last line without LF") {
    CHECK(azri::unified_diff("f.azr", "a", "a\n") ==
          "--- a/f.azr\n+++ b/f.azr\n@@ -1,1 +1,1 @@\n-a\n\\ No newline at end of file\n+a\n");
    CHECK(azri::unified_diff("f.azr", "a\nb", "a\nB") ==
          "--- a/f.azr\n+++ b/f.azr\n@@ -1,2 +1,2 @@\n a\n-b\n\\ No newline at end of file\n+B\n"
          "\\ No newline at end of file\n");
}

TEST_CASE("append_receipt assigns the id first and keeps the receipt's own members") {
    const Scratch scratch;
    azri::Json::Object members;
    members.emplace_back("author", azri::Json::make_string("tester"));
    members.emplace_back("time", azri::Json::make_string("2026-12-07T10:20:30Z"));
    members.emplace_back("id", azri::Json::make_string("ignored"));
    const azri::Json receipt = azri::Json::make_object(members);
    azri::append_receipt(Scratch::directory(), receipt);
    azri::append_receipt(Scratch::directory(), receipt);
    const std::vector<std::string> lines = lines_of(scratch.read(".azri/receipts.jsonl"));
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "{\"id\":\"r1\",\"author\":\"tester\",\"time\":\"2026-12-07T10:20:30Z\"}");
    CHECK(lines[1] == "{\"id\":\"r2\",\"author\":\"tester\",\"time\":\"2026-12-07T10:20:30Z\"}");
    CHECK(scratch.read(".azri/receipts.jsonl").find('\r') == std::string::npos);
    // A receipt without a time gets the current UTC time.
    azri::append_receipt(Scratch::directory(),
                         azri::Json::make_object({{"author", azri::Json::make_string("tester")}}));
    const std::vector<std::string> now = lines_of(scratch.read(".azri/receipts.jsonl"));
    REQUIRE(now.size() == 3);
    const std::optional<azri::Json> third = azri::parse_json(now[2]);
    REQUIRE(third.has_value());
    CHECK(string_member(*third, "id") == "r3");
    CHECK(is_utc_seconds(string_member(*third, "time")));
    CHECK_THROWS_AS(azri::append_receipt(Scratch::directory(), azri::Json::make_array()),
                    std::invalid_argument);
}

TEST_CASE("append_receipt returns the id it wrote") {
    const Scratch scratch;
    const azri::Json receipt =
        azri::Json::make_object({{"author", azri::Json::make_string("tester")}});
    CHECK(azri::append_receipt(Scratch::directory(), receipt) == "r1");
    CHECK(azri::append_receipt(Scratch::directory(), receipt) == "r2");
}

TEST_CASE("append_receipt after a last line without LF numbers and separates the new line") {
    const Scratch scratch;
    scratch.write(".azri/receipts.jsonl", "{\"id\":\"r1\"}");
    const azri::Json receipt =
        azri::Json::make_object({{"author", azri::Json::make_string("tester")}});
    CHECK(azri::append_receipt(Scratch::directory(), receipt) == "r2");
    const std::vector<std::string> lines = lines_of(scratch.read(".azri/receipts.jsonl"));
    REQUIRE(lines.size() == 2);
    for (const std::string& line : lines) {
        const std::optional<azri::Json> parsed = azri::parse_json(line);
        REQUIRE(parsed.has_value());
        CHECK(parsed->is_object());
    }
    CHECK(lines[0] == "{\"id\":\"r1\"}");
    CHECK(string_member(*azri::parse_json(lines[1]), "id") == "r2");
}

TEST_CASE("two commits append r1 then r2, each one JSON object with every field") {
    Fixture f;
    const azri::Reply first = f.workspace.edit(create("calc.azr", kCalc));
    REQUIRE(first.ok);
    CHECK(first.text.starts_with("committed r1\n"));
    const std::string calc1 = f.scratch.read("calc.azr");
    const std::vector<std::string> after_first = lines_of(f.receipts());
    REQUIRE(after_first.size() == 1);
    check_receipt(after_first[0],
                  Expected{"r1",
                           "tester",
                           std::nullopt,
                           {ExpectedFile{"calc.azr",
                                         std::nullopt,
                                         azri::hash16(calc1),
                                         {"module Calc", "fn one", "test one"},
                                         {},
                                         {}}},
                           azri::unified_diff("calc.azr", "", calc1)});

    REQUIRE(f.workspace.begin("alice", std::string("T-7")).ok);
    REQUIRE(f.workspace
                .edit(request("calc.azr", "replace", "fn one", item_hash("calc.azr", calc1, "fn one"),
                              std::string(kOneReturnsTwo)))
                .ok);
    REQUIRE(f.workspace.edit(create("extra.azr", kExtra)).ok);
    const azri::Reply second = f.workspace.commit();
    CHECK(second.ok);
    CHECK(second.text == "committed r2\n");
    const std::string calc2 = f.scratch.read("calc.azr");
    const std::string extra = f.scratch.read("extra.azr");
    REQUIRE(calc2 != calc1);

    const std::vector<std::string> after_second = lines_of(f.receipts());
    REQUIRE(after_second.size() == 2);
    CHECK(after_second[0] == after_first[0]);
    check_receipt(after_second[1],
                  Expected{"r2",
                           "alice",
                           std::string("T-7"),
                           {ExpectedFile{"calc.azr",
                                         azri::hash16(calc1),
                                         azri::hash16(calc2),
                                         {},
                                         {"fn one"},
                                         {}},
                            ExpectedFile{"extra.azr",
                                         std::nullopt,
                                         azri::hash16(extra),
                                         {"module Extra", "fn two", "test two"},
                                         {},
                                         {}}},
                           azri::unified_diff("calc.azr", calc1, calc2) +
                               azri::unified_diff("extra.azr", "", extra)});
}

TEST_CASE("a refused commit leaves receipts.jsonl and every file byte-identical") {
    Fixture f;
    REQUIRE(f.workspace.edit(create("calc.azr", kCalc)).ok);
    const std::string receipts = f.receipts();
    const std::string calc = f.scratch.read("calc.azr");
    const std::string hash = item_hash("calc.azr", calc, "fn one");

    // Outside a transaction an edit with a type error is refused.
    const azri::Reply direct =
        f.workspace.edit(request("calc.azr", "replace", "fn one", hash, std::string(kOneIsBad)));
    CHECK_FALSE(direct.ok);
    CHECK(f.receipts() == receipts);
    CHECK(f.scratch.read("calc.azr") == calc);

    // Inside one it is staged, and the commit of the erroneous file is refused.
    REQUIRE(f.workspace.begin("tester", std::nullopt).ok);
    REQUIRE(f.workspace
                .edit(request("calc.azr", "replace", "fn one", hash, std::string(kOneIsBad)))
                .ok);
    const azri::Reply refused = f.workspace.commit();
    CHECK_FALSE(refused.ok);
    CHECK(refused.text.starts_with("refused: errors in calc.azr\n"));
    CHECK(f.receipts() == receipts);
    CHECK(f.scratch.read("calc.azr") == calc);
    CHECK(f.workspace.rollback().ok);

    // The next commit is still r2: the refusals consumed no id.
    const azri::Reply next = f.workspace.edit(
        request("calc.azr", "replace", "fn one", hash, std::string(kOneReturnsTwo)));
    CHECK(next.text.starts_with("committed r2\n"));
    CHECK(lines_of(f.receipts()).size() == 2);
}

TEST_CASE("a commit that fails before the last rename appends no receipt") {
    Fixture f;
    REQUIRE(f.workspace.begin("tester", std::nullopt).ok);
    REQUIRE(f.workspace.edit(create("a.azr", "module A\n")).ok);
    REQUIRE(f.workspace.edit(create("z.azr", "module Z\n")).ok);
    // A directory where z.azr goes makes the second rename fail after a.azr's.
    fs::create_directories(f.scratch.path("z.azr"));
    const azri::Reply failed = f.workspace.commit();
    CHECK_FALSE(failed.ok);
    CHECK(failed.text == "refused: rename failed: z.azr\n");
    CHECK_FALSE(f.scratch.exists(".azri/receipts.jsonl"));
    CHECK_FALSE(f.scratch.exists("a.azr"));

    fs::remove(f.scratch.path("z.azr"));
    CHECK(f.workspace.commit().text == "committed r1\n");
    CHECK(lines_of(f.receipts()).size() == 1);
}

TEST_CASE("AZ-W0002 receipt_warning fires after an out-of-band change, not before") {
    Fixture f;
    REQUIRE(f.workspace.edit(create("calc.azr", kCalc)).ok);
    REQUIRE(f.workspace.edit(create("sub/deep.azr", "module Deep\n")).ok);
    const fs::path calc = f.scratch.path("calc.azr");
    const fs::path deep = f.scratch.path("sub/deep.azr");
    const std::string original = f.scratch.read("calc.azr");
    CHECK_FALSE(azri::receipt_warning(calc).has_value());
    CHECK_FALSE(azri::receipt_warning(deep).has_value());

    // The last receipt listing the file decides: r3 replaces r1's `after`.
    REQUIRE(f.workspace
                .edit(request("calc.azr", "replace", "fn one",
                              item_hash("calc.azr", original, "fn one"),
                              std::string(kOneReturnsTwo)))
                .text.starts_with("committed r3\n"));
    CHECK_FALSE(azri::receipt_warning(calc).has_value());

    const std::string committed = f.scratch.read("calc.azr");
    std::string changed = committed;
    changed.replace(changed.find("return 2"), 8, "return 5");
    f.scratch.write("calc.azr", changed);
    const std::optional<azri::Diagnostic> warning = azri::receipt_warning(calc);
    REQUIRE(warning.has_value());
    CHECK(warning->code == "AZ-W0002");
    CHECK(warning->severity == azri::Severity::warning);
    CHECK(warning->message == "file changed outside the edit API since receipt r3");
    CHECK(warning->span.start == 0);
    CHECK(warning->span.end == 0);
    CHECK(warning->notes.empty());
    CHECK_FALSE(warning->fix.has_value());
    CHECK_FALSE(azri::receipt_warning(deep).has_value());

    f.scratch.write("calc.azr", committed);
    CHECK_FALSE(azri::receipt_warning(calc).has_value());

    // A file in a subdirectory is listed by its path relative to the receipts' directory.
    f.scratch.write("sub/deep.azr", "module Deep\n// edited outside\n");
    const std::optional<azri::Diagnostic> nested = azri::receipt_warning(deep);
    REQUIRE(nested.has_value());
    CHECK(nested->message == "file changed outside the edit API since receipt r2");
}

TEST_CASE("AZ-W0002 receipt_warning is silent for an unlisted or unreadable file") {
    Fixture f;
    REQUIRE(f.workspace.edit(create("calc.azr", kCalc)).ok);
    f.scratch.write("unlisted.azr", "module Unlisted\n");
    CHECK_FALSE(azri::receipt_warning(f.scratch.path("unlisted.azr")).has_value());
    CHECK_FALSE(azri::receipt_warning(f.scratch.path("absent.azr")).has_value());
}

TEST_CASE("AZ-W0002 receipt_warning is silent without .azri/receipts.jsonl in any ancestor") {
    const Scratch scratch;
    scratch.write("lonely.azr", "module Lonely\n");
    CHECK_FALSE(azri::receipt_warning(scratch.path("lonely.azr")).has_value());
}

TEST_CASE("AZ-W0002 Workspace check reports the warning for one file and for all files") {
    Fixture f;
    REQUIRE(f.workspace.edit(create("calc.azr", kCalc)).ok);
    REQUIRE(f.workspace.edit(create("extra.azr", kExtra)).ok);
    CHECK(f.workspace.check("calc.azr").text == "ok\n");
    CHECK(f.workspace.check(std::nullopt).text == "2 files, 0 errors, 0 warnings\n");

    std::string changed = f.scratch.read("calc.azr");
    changed.replace(changed.find("return 1"), 8, "return 5");
    f.scratch.write("calc.azr", changed);
    const std::optional<azri::Diagnostic> warning = azri::receipt_warning(f.scratch.path("calc.azr"));
    REQUIRE(warning.has_value());
    const std::string rendered = azri::render_text(azri::SourceFile("calc.azr", changed), {*warning});

    // A fresh workspace has no cached view, so no `reloaded` line comes first.
    azri::Workspace fresh(Scratch::directory(), "tester");
    const azri::Reply one = fresh.check("calc.azr");
    CHECK(one.ok);
    CHECK(one.text == rendered);
    CHECK(one.text.find("AZ-W0002") != std::string::npos);
    const azri::Reply all = fresh.check(std::nullopt);
    CHECK(all.ok);
    CHECK(all.text == rendered + "2 files, 0 errors, 1 warnings\n");
    CHECK(fresh.check("extra.azr").text == "ok\n");
}
