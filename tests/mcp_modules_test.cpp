// The MCP workspace across modules (M1-4, Docs/specs/2026-12-08-azri-modules-m1.md
// D6, D8, D9, D10 and "Incremental checking"; Docs/reference/azri-mcp.md §9). Every
// case works on a copy of tests/modules/three (main.azr uses Books and Ledger,
// books.azr uses Ledger) or of tests/modules/chain (top.azr uses Middle,
// middle.azr uses Count) in its own scratch directory, removed at the end.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/workspace.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void write_file(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

// A scratch workspace holding a copy of the files `names` of tests/modules/<fixture>.
class Copied {
public:
    Copied(const char* fixture, std::initializer_list<const char*> names)
        : dir_("mcp_modules_test") {
        for (const char* name : names) {
            const std::string text =
                read_file(fs::path(AZRI_SOURCE_DIR) / "tests" / "modules" / fixture / name);
            REQUIRE_FALSE(text.empty());
            write_file(dir_.path() / name, text);
        }
    }

    const fs::path& directory() const { return dir_.path(); }
    std::string read(const std::string& name) const { return read_file(directory() / name); }
    void write(const std::string& name, const std::string& text) const {
        write_file(directory() / name, text);
    }

private:
    azri_test::ScratchDir dir_;
};

// main.azr, books.azr and ledger.azr of tests/modules/three.
class Three : public Copied {
public:
    Three() : Copied("three", {"main.azr", "books.azr", "ledger.azr"}) {}
};

// More than kMaxFileBytes (8 MiB): a file the workspace cannot check.
std::string too_large_text() { return std::string(8u * 1024u * 1024u + 1u, ' '); }

// The hash16 ending the outline line that `read` with `symbol` answers.
std::string item_hash(azri::Workspace& workspace, const std::string& file,
                      const std::string& symbol) {
    const azri::Reply reply = workspace.read(file, std::string_view(symbol), std::nullopt);
    REQUIRE(reply.ok);
    const std::string line = reply.text.substr(0, reply.text.find('\n'));
    return line.substr(line.rfind(' ') + 1);
}

azri::Reply edit(azri::Workspace& workspace, const std::string& file, const std::string& op,
                 const std::string& symbol, const std::string& text) {
    azri::EditRequest request;
    request.file = file;
    request.op = op;
    request.symbol = symbol;
    request.hash = item_hash(workspace, file, symbol);
    request.text = text;
    return workspace.edit(request);
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = text.find('\n', start);
        lines.push_back(text.substr(start, end - start));
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return lines;
}

std::vector<std::string> lines_starting(const std::string& text, std::string_view head) {
    std::vector<std::string> out;
    for (const std::string& line : lines_of(text)) {
        if (line.starts_with(head)) {
            out.push_back(line);
        }
    }
    return out;
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// `fn signed` of ledger.azr with its two match arms swapped: a body edit only.
constexpr std::string_view kSignedSwapped =
    "pub fn signed(item: Entry) -> Int64\neffects: none\n{\n    let kind: Kind = item.kind\n"
    "    match kind {\n        Kind.Income => return -item.amount.raw()\n"
    "        Kind.Expense => return item.amount.raw()\n    }\n}";

// A new pub fn of ledger.azr: its pub interface changes, its callers stay valid.
constexpr std::string_view kZero = "pub fn zero() -> Int64\neffects: none\n{\n    return 0\n}";

}  // namespace

TEST_CASE("mcp modules: an edit that breaks a caller in another file is refused with its diagnostic") {
    const Three three;
    azri::Workspace workspace(three.directory());
    const std::string books = three.read("books.azr");
    // `Books.sale_entry` now returns a `Ledger.Amount`; main.azr:19 binds it to a
    // `Ledger.Entry`.
    const azri::Reply reply =
        edit(workspace, "books.azr", "replace", "fn sale_entry",
             "pub fn sale_entry(sale: Ref<Sale>) -> Ledger.Amount\neffects: none\n{\n"
             "    return Ledger.Amount.from(x: sale.price)\n}");
    CAPTURE(reply.text);
    CHECK_FALSE(reply.ok);
    CHECK(reply.text.starts_with("refused: breaks main.azr\n"));
    // D10: the caller's diagnostic at the use site, and the definition's file:line.
    CHECK(contains(reply.text, "main.azr:19:"));
    CHECK(contains(reply.text, "  at main.azr:19: Books.sale_entry is defined at books.azr:7\n"));
    CHECK(three.read("books.azr") == books);
    CHECK_FALSE(fs::exists(three.directory() / ".azri" / "receipts.jsonl"));

    // Inside a transaction the edit is staged, and the commit is refused alike.
    REQUIRE(workspace.begin("tester", std::nullopt).ok);
    const azri::Reply staged =
        edit(workspace, "books.azr", "replace", "fn sale_entry",
             "pub fn sale_entry(sale: Ref<Sale>) -> Ledger.Amount\neffects: none\n{\n"
             "    return Ledger.Amount.from(x: sale.price)\n}");
    CHECK(staged.ok);
    const azri::Reply commit = workspace.commit();
    CAPTURE(commit.text);
    CHECK_FALSE(commit.ok);
    CHECK(commit.text.starts_with("refused: breaks main.azr\n"));
    CHECK(three.read("books.azr") == books);
    CHECK(workspace.rollback().ok);

    // The program is untouched and still checks clean from its root.
    CHECK(workspace.check("main.azr").text == "ok\n");
}

TEST_CASE("mcp modules: explain lists exactly the use sites of a pub item, this file only for a private one") {
    const Three three;
    azri::Workspace workspace(three.directory());

    const azri::Reply kind = workspace.explain("ledger.azr", "enum Kind");
    CAPTURE(kind.text);
    REQUIRE(kind.ok);
    CHECK(lines_starting(kind.text, "used: ") ==
          std::vector<std::string>{"used: books.azr:11", "used: main.azr:6", "used: main.azr:10",
                                   "used: main.azr:11"});
    const azri::Reply entry = workspace.explain("ledger.azr", "fn make_entry");
    CHECK(lines_starting(entry.text, "used: ") == std::vector<std::string>{"used: books.azr:11"});
    // `Ledger.Amount` twice on books.azr:10: one line.
    const azri::Reply amount = workspace.explain("ledger.azr", "type Amount");
    CHECK(lines_starting(amount.text, "used: ") == std::vector<std::string>{"used: books.azr:10"});

    const azri::Reply added = edit(workspace, "ledger.azr", "insert_after", "fn signed",
                                   "fn double(x: Int64) -> Int64\neffects: none\n{\n"
                                   "    return x + x\n}");
    CAPTURE(added.text);
    REQUIRE(added.ok);
    const azri::Reply helper = workspace.explain("ledger.azr", "fn double");
    CAPTURE(helper.text);
    CHECK(lines_starting(helper.text, "used: ") == std::vector<std::string>{"used: this file only"});

    // `M.x` follows into the defining file.
    const azri::Reply followed = workspace.explain("main.azr", "fn Ledger.signed");
    CAPTURE(followed.text);
    REQUIRE(followed.ok);
    CHECK(followed.text.starts_with("file ledger.azr\nfn signed 15-23 "));
    CHECK(lines_starting(followed.text, "used: ") == std::vector<std::string>{"used: main.azr:21"});
    CHECK_FALSE(workspace.explain("books.azr", "fn Main.describe").ok);  // books.azr has no `use Main`

    // A private item of a used module is not reachable as `M.x`: refused with
    // AZ-E0208's wording, and its body is not shown.
    const azri::Reply hidden = workspace.explain("main.azr", "fn Ledger.double");
    CAPTURE(hidden.text);
    CHECK_FALSE(hidden.ok);
    CHECK(hidden.text == "refused: `Ledger.double` is not `pub`: module `Ledger` keeps `double` "
                         "private; it is declared at ledger.azr:25\n");

    // ledger.azr changed on disk (its two arms swapped, same layout): its
    // `reloaded` line comes first, before `file ledger.azr`.
    std::string ledger = three.read("ledger.azr");
    const std::string arms = "Kind.Income => return item.amount.raw()\n"
                             "        Kind.Expense => return -item.amount.raw()";
    const std::size_t at = ledger.find(arms);
    REQUIRE(at != std::string::npos);
    ledger.replace(at, arms.size(),
                   "Kind.Income => return -item.amount.raw()\n"
                   "        Kind.Expense => return item.amount.raw()");
    three.write("ledger.azr", ledger);
    const azri::Reply reloaded = workspace.explain("main.azr", "fn Ledger.signed");
    CAPTURE(reloaded.text);
    REQUIRE(reloaded.ok);
    CHECK(reloaded.text.starts_with("reloaded ledger.azr\nfile ledger.azr\nfn signed 15-23 "));
}

TEST_CASE("mcp modules: read view pub gives the pub items with their contracts and no body text") {
    const Three three;
    azri::Workspace workspace(three.directory());
    const azri::Reply view =
        workspace.read("ledger.azr", std::nullopt, std::nullopt, std::string_view("pub"));
    CAPTURE(view.text);
    REQUIRE(view.ok);
    const std::vector<std::string> lines = lines_of(view.text);
    REQUIRE(lines.size() == 16);
    // The header is the outline's.
    const azri::Reply outline = workspace.read("ledger.azr", std::nullopt, std::nullopt);
    REQUIRE(outline.ok);
    CHECK(lines[0].starts_with("ledger.azr "));
    CHECK(lines[0] == lines_of(outline.text).front());
    const std::vector<std::string> addresses{
        "module Ledger 1-1 ", "type Amount 3-3 ", "enum Kind 5-5 ", "struct Entry 7-7 ",
        "fn make_entry 9-13 ", "fn signed 15-23 "};
    const std::vector<std::size_t> at{1, 2, 4, 7, 10, 13};
    for (std::size_t i = 0; i < addresses.size(); ++i) {
        CAPTURE(addresses[i]);
        CHECK(lines[at[i]].starts_with(addresses[i]));
    }
    CHECK(lines[3] == "semantic: Int64");
    CHECK(lines[5] == "variant: Income");
    CHECK(lines[6] == "variant: Expense");
    CHECK(lines[8] == "field: kind: Kind");
    CHECK(lines[9] == "field: amount: Amount");
    CHECK(lines[11] == "signature: fn make_entry(kind: Kind, amount: Amount) -> Entry");
    CHECK(lines[12] == "effects: none");
    CHECK(lines[14] == "signature: fn signed(item: Entry) -> Int64");
    CHECK(lines[15] == "effects: none");
    for (const std::string_view body : {"return", "match", "let ", "raw()", "{"}) {
        CAPTURE(body);
        CHECK_FALSE(contains(view.text, body));
    }

    const azri::Reply books =
        workspace.read("books.azr", std::nullopt, std::nullopt, std::string_view("pub"));
    CHECK(contains(books.text, "\nfield: price: Int64\n"));
    CHECK(contains(books.text, "\nsignature: fn sale_entry(sale: Ref<Sale>) -> Ledger.Entry\n"));
    CHECK_FALSE(contains(books.text, "Ledger.make_entry"));

    const azri::Reply both = workspace.read("ledger.azr", std::string_view("fn signed"),
                                            std::nullopt, std::string_view("pub"));
    CHECK_FALSE(both.ok);
    CHECK(both.text == "refused: give view without symbol and lines\n");
}

TEST_CASE("mcp modules: a body edit re-checks only its module, a pub signature edit also its dependents") {
    const Three three;
    azri::Workspace workspace(three.directory());
    REQUIRE(workspace.check("main.azr").text == "ok\n");
    CHECK(workspace.module_checks() == 3);  // main, books and ledger: nothing kept yet
    REQUIRE(workspace.check("main.azr").text == "ok\n");
    CHECK(workspace.module_checks() == 3);  // nothing changed: every module kept

    // A body edit leaves the pub interface of Ledger as it was: books.azr and
    // main.azr keep their results, only ledger.azr is checked again.
    const std::uint64_t before_body = workspace.module_checks();
    const azri::Reply body =
        edit(workspace, "ledger.azr", "replace", "fn signed", std::string(kSignedSwapped));
    CAPTURE(body.text);
    REQUIRE(body.ok);
    CHECK(body.text.starts_with("committed r1\n"));
    CHECK(workspace.module_checks() == before_body + 1);

    // A new pub fn changes it: ledger.azr and both of its dependents are checked again.
    const std::uint64_t before_signature = workspace.module_checks();
    const azri::Reply signature =
        edit(workspace, "ledger.azr", "insert_after", "fn signed", std::string(kZero));
    CAPTURE(signature.text);
    REQUIRE(signature.ok);
    CHECK(workspace.module_checks() == before_signature + 3);

    // Nothing changed since: the root check reuses every module.
    const std::uint64_t settled = workspace.module_checks();
    CHECK(workspace.check("main.azr").text == "ok\n");
    CHECK(workspace.module_checks() == settled);
}

TEST_CASE("mcp modules: a break on a line naming no edited item names the edited module and its changed pub items") {
    const Three three;
    azri::Workspace workspace(three.directory());
    const std::string ledger = three.read("ledger.azr");
    // The field `kind` of `Ledger.Entry` becomes `flow`, and ledger.azr's own
    // readers follow, so ledger.azr stays clean. main.azr:20 reads `posted.kind`
    // and names no `Ledger.` item on that line.
    REQUIRE(workspace.begin("tester", std::nullopt).ok);
    REQUIRE(edit(workspace, "ledger.azr", "replace", "struct Entry",
                 "pub struct Entry { flow: Kind, amount: Amount }")
                .ok);
    REQUIRE(edit(workspace, "ledger.azr", "replace", "fn make_entry",
                 "pub fn make_entry(kind: Kind, amount: Amount) -> Entry\neffects: none\n{\n"
                 "    return Entry { flow: kind, amount: amount }\n}")
                .ok);
    REQUIRE(edit(workspace, "ledger.azr", "replace", "fn signed",
                 "pub fn signed(item: Entry) -> Int64\neffects: none\n{\n"
                 "    let kind: Kind = item.flow\n    match kind {\n"
                 "        Kind.Income => return item.amount.raw()\n"
                 "        Kind.Expense => return -item.amount.raw()\n    }\n}")
                .ok);
    const azri::Reply commit = workspace.commit();
    CAPTURE(commit.text);
    CHECK_FALSE(commit.ok);
    CHECK(commit.text.starts_with("refused: breaks main.azr\n"));
    CHECK(contains(commit.text, "main.azr:20:"));
    // Only `Entry` changed its interface; `make_entry` and `signed` changed bodies only.
    CHECK(contains(commit.text, "  at main.azr:20: reaches ledger.azr through main.azr -> "
                                "ledger.azr; Ledger.Entry is defined at ledger.azr:7\n"));
    CHECK(workspace.rollback().ok);
    CHECK(three.read("ledger.azr") == ledger);
}

TEST_CASE("mcp modules: a transitive break names the edited module through the use chain") {
    // top.azr uses Middle only; middle.azr uses Count and returns a `Count.Pair`,
    // whose field top.azr:8 reads.
    const Copied chain("chain", {"top.azr", "middle.azr", "count.azr"});
    azri::Workspace workspace(chain.directory());
    CHECK(workspace.check("top.azr").text == "ok\n");
    const std::string count = chain.read("count.azr");
    REQUIRE(workspace.begin("tester", std::nullopt).ok);
    REQUIRE(edit(workspace, "count.azr", "replace", "struct Pair",
                 "pub struct Pair { first: Int64, right: Int64 }")
                .ok);
    REQUIRE(edit(workspace, "count.azr", "replace", "fn make_pair",
                 "pub fn make_pair(left: Int64, right: Int64) -> Pair\neffects: none\n{\n"
                 "    return Pair { first: left, right: right }\n}")
                .ok);
    const azri::Reply commit = workspace.commit();
    CAPTURE(commit.text);
    CHECK_FALSE(commit.ok);
    CHECK(commit.text.starts_with("refused: breaks top.azr\n"));
    CHECK(contains(commit.text, "  at top.azr:8: reaches count.azr through top.azr -> middle.azr "
                                "-> count.azr; Count.Pair is defined at count.azr:3\n"));
    CHECK(workspace.rollback().ok);
    CHECK(chain.read("count.azr") == count);
}

TEST_CASE("mcp modules: a file of the directory that cannot be checked refuses the edit (fail closed)") {
    const Three three;
    three.write("huge.azr", too_large_text());
    azri::Workspace workspace(three.directory());
    const std::string ledger = three.read("ledger.azr");
    const azri::Reply reply =
        edit(workspace, "ledger.azr", "replace", "fn signed", std::string(kSignedSwapped));
    CAPTURE(reply.text);
    CHECK_FALSE(reply.ok);
    CHECK(reply.text == "refused: huge.azr is larger than 8388608 bytes\n");
    CHECK(three.read("ledger.azr") == ledger);
    CHECK_FALSE(fs::exists(three.directory() / ".azri" / "receipts.jsonl"));
}

TEST_CASE("mcp modules: an edit no other file can depend on lists no directory, as before M1") {
    // No `use` line and no `pub` item: the directory is not listed, so the file
    // that cannot be checked beside it does not matter.
    azri_test::ScratchDir dir("mcp_modules_solo");
    write_file(dir.path() / "solo.azr",
               "module Solo\n\nfn twice(x: Int64) -> Int64\neffects: none\n{\n    return x + x\n}\n");
    write_file(dir.path() / "huge.azr", too_large_text());
    azri::Workspace workspace(dir.path());
    const azri::Reply reply = edit(workspace, "solo.azr", "replace", "fn twice",
                                   "fn twice(x: Int64) -> Int64\neffects: none\n{\n"
                                   "    return x * 2\n}");
    CAPTURE(reply.text);
    CHECK(reply.ok);
    CHECK(reply.text.starts_with("committed r1\n"));
}

TEST_CASE("mcp modules: explain says when a file it cannot read may hide a use site") {
    const Three three;
    three.write("huge.azr", too_large_text());
    azri::Workspace workspace(three.directory());
    const azri::Reply entry = workspace.explain("ledger.azr", "fn make_entry");
    CAPTURE(entry.text);
    REQUIRE(entry.ok);
    CHECK(lines_starting(entry.text, "used: ") ==
          std::vector<std::string>{"used: books.azr:11",
                                   "used: unknown: huge.azr is larger than 8388608 bytes"});
}
