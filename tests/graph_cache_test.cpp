// The module graph cache (M1-6, D12 of Docs/specs/2026-12-08-azri-modules-m1.md;
// contract: Docs/reference/azri-toolchain.md §8.6). Every program and every cache
// lives in a scratch directory of the repository's `.scratch/`, never in the tree.
// The counters of azri::CacheStats say how many modules a run parsed, checked in
// full, and only resolved and typed (their verdict cached).

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <doctest.h>

#include "azri/ast.hpp"
#include "azri/cli.hpp"
#include "azri/diag.hpp"
#include "azri/format.hpp"
#include "azri/graph_cache.hpp"
#include "azri/image_codec.hpp"
#include "azri/lexer.hpp"
#include "azri/lower.hpp"
#include "azri/parser.hpp"
#include "azri/program.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"

namespace {

namespace fs = std::filesystem;

// A directory under `.scratch/azri_graph_cache/`, emptied before and after the test.
class Scratch {
public:
    explicit Scratch(const std::string& name)
        : root_(fs::path(AZRI_SOURCE_DIR) / ".scratch" / "azri_graph_cache" / name) {
        std::error_code ignored;
        fs::remove_all(root_, ignored);
        fs::create_directories(root_, ignored);
    }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(root_, ignored);
    }

    const fs::path& root() const { return root_; }
    fs::path file(const std::string& name) const { return root_ / name; }

private:
    fs::path root_;
};

void write_file(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string replace(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}

// The canonical layout of `text` (reference §1.8), so a program written here is never
// rejected for its layout; unchanged when it does not parse.
std::string canonical(const std::string& text) {
    const azri::SourceFile source("main.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    return sink.has_errors() ? text : azri::format_file(source, tree);
}

// Four modules: Main uses Mid and Tally, Mid uses Base. Main prints
// Tally.bump(Mid.quad(5)), which is 21.
const std::string base_text =
    "module Base\n\npub fn twice(amount: Int64) -> Int64\neffects: none\n{\n"
    "    return amount + amount\n}\n";
const std::string mid_text =
    "module Mid\n\nuse Base\n\npub fn quad(amount: Int64) -> Int64\neffects: none\n{\n"
    "    return Base.twice(amount: Base.twice(amount: amount))\n}\n";
const std::string tally_text =
    "module Tally\n\npub fn bump(amount: Int64) -> Int64\neffects: none\n{\n"
    "    return amount + 1\n}\n";
const std::string main_text =
    "module Main\n\nuse Mid\nuse Tally\n\nentry main() -> ExitCode\neffects: io.stdout\n{\n"
    "    let total: Int64 = Tally.bump(amount: Mid.quad(amount: 5))\n"
    "    print(text: total.to_string())\n    return ExitCode.Success\n}\n";

// A new `pub` item of Base: a change of its `pub` interface.
const std::string pub_addition =
    "\npub fn zero() -> Int64\neffects: none\n{\n    return 0\n}\n";

void write_program(const Scratch& dir) {
    write_file(dir.file("base.azr"), base_text);
    write_file(dir.file("mid.azr"), mid_text);
    write_file(dir.file("tally.azr"), tally_text);
    write_file(dir.file("main.azr"), main_text);
}

struct Outcome {
    int code = 0;
    std::string out;
    std::string err;
    azri::CacheStats stats;
};

// One `azri <command> main.azr` of the program in `dir`, through the cache or not.
// `infer` is the value of AZRI_INFER (null: unset, so a test needs no environment).
Outcome run(const std::string& command, const Scratch& dir, bool cached,
            const std::string& build_id = std::string(), const char* infer = nullptr) {
    Outcome outcome;
    std::ostringstream out;
    std::ostringstream err;
    azri::CacheConfig cache;
    cache.enabled = cached;
    cache.build_id = build_id;
    cache.stats = &outcome.stats;
    const std::string path = dir.file("main.azr").generic_string();
    const std::vector<std::string_view> args{command, path};
    outcome.code = azri::run_cli(args, out, err, infer, cache);
    outcome.out = out.str();
    outcome.err = err.str();
    return outcome;
}

// The same output and exit code: what a cache must never change.
void same_result(const Outcome& actual, const Outcome& expected) {
    CHECK(actual.code == expected.code);
    CHECK(actual.out == expected.out);
    CHECK(actual.err == expected.err);
}

// A run through a damaged cache is the full check: every module parsed and checked.
void full_check(const Outcome& outcome, std::size_t modules) {
    CHECK_FALSE(outcome.stats.hit);
    CHECK(outcome.stats.parsed == modules);
    CHECK(outcome.stats.checked == modules);
    CHECK(outcome.stats.context == 0);
}

}  // namespace

TEST_CASE("graph cache: a second run of an unchanged program parses and checks no module") {
    const Scratch dir("unchanged");
    write_program(dir);
    const Outcome plain = run("run", dir, false);
    CHECK(plain.code == 0);
    CHECK(plain.out == "21\n");
    CHECK_FALSE(fs::exists(dir.file(".azri")));  // the command line without a cache writes none

    const Outcome cold = run("run", dir, true);
    same_result(cold, plain);
    full_check(cold, 4);
    CHECK(cold.stats.lowered == 4);
    CHECK(cold.stats.written);
    CHECK(fs::exists(dir.file(".azri") / "cache" / "graph"));

    const Outcome warm = run("run", dir, true);
    same_result(warm, plain);
    CHECK(warm.stats.hit);
    CHECK(warm.stats.parsed == 0);
    CHECK(warm.stats.checked == 0);
    CHECK(warm.stats.context == 0);
    CHECK(warm.stats.lowered == 0);
    CHECK_FALSE(warm.stats.written);
}

TEST_CASE("graph cache: check, run and test share one cache and print what they print without it") {
    const Scratch dir("commands");
    write_program(dir);
    const Outcome plain_check = run("check", dir, false);
    const Outcome plain_run = run("run", dir, false);
    const Outcome plain_test = run("test", dir, false);

    const Outcome check = run("check", dir, true);
    same_result(check, plain_check);
    full_check(check, 4);
    CHECK(check.stats.written);
    for (const char* command : {"check", "run", "test"}) {
        CAPTURE(command);
        const Outcome warm = run(command, dir, true);
        same_result(warm, std::string_view(command) == "check" ? plain_check
                          : std::string_view(command) == "run" ? plain_run
                                                               : plain_test);
        CHECK(warm.stats.hit);
        CHECK(warm.stats.parsed == 0);
        CHECK(warm.stats.checked == 0);
    }
}

TEST_CASE("graph cache: an edit inside a private body checks only its module") {
    const Scratch dir("private_edit");
    write_program(dir);
    REQUIRE(run("run", dir, true).stats.written);

    write_file(dir.file("base.azr"), replace(base_text, "amount + amount", "amount * 3"));
    const Outcome plain = run("run", dir, false);
    CHECK(plain.out == "46\n");
    const Outcome edited = run("run", dir, true);
    same_result(edited, plain);
    CHECK_FALSE(edited.stats.hit);
    CHECK(edited.stats.parsed == 4);
    CHECK(edited.stats.checked == 1);  // Base alone
    CHECK(edited.stats.context == 3);  // Mid, Tally and Main keep their verdicts
    CHECK(edited.stats.written);

    const Outcome warm = run("run", dir, true);
    same_result(warm, plain);
    CHECK(warm.stats.hit);
    CHECK(warm.stats.parsed == 0);
}

TEST_CASE("graph cache: an edit to a pub signature also checks the modules that reach it") {
    const Scratch dir("pub_edit");
    write_program(dir);
    REQUIRE(run("run", dir, true).stats.written);

    write_file(dir.file("base.azr"), base_text + pub_addition);
    const Outcome plain = run("run", dir, false);
    const Outcome edited = run("run", dir, true);
    same_result(edited, plain);
    CHECK(edited.stats.parsed == 4);
    CHECK(edited.stats.checked == 3);  // Base, Mid (uses it), Main (reaches it through Mid)
    CHECK(edited.stats.context == 1);  // Tally does not reach Base

    // An edit to the leaf `Tally` (private body) is again its own module only.
    write_file(dir.file("tally.azr"), replace(tally_text, "amount + 1", "amount + 2"));
    const Outcome second = run("run", dir, true);
    same_result(second, run("run", dir, false));
    CHECK(second.stats.checked == 1);
    CHECK(second.stats.context == 3);
}

TEST_CASE("graph cache: a corrupt cache runs the full check with the same output") {
    const Scratch dir("corrupt");
    write_program(dir);
    const Outcome plain = run("run", dir, false);
    const fs::path graph = dir.file(".azri") / "cache" / "graph";
    const fs::path image = dir.file(".azri") / "cache" / "image";

    REQUIRE(run("run", dir, true).stats.written);
    write_file(graph, "this is not a graph\n");
    Outcome outcome = run("run", dir, true);
    same_result(outcome, plain);
    full_check(outcome, 4);

    REQUIRE(run("run", dir, true).stats.hit);  // the full run rewrote a good cache
    std::string text = read_file(graph);
    write_file(graph, text.substr(0, text.size() / 2));  // truncated
    outcome = run("run", dir, true);
    same_result(outcome, plain);
    full_check(outcome, 4);

    REQUIRE(run("run", dir, true).stats.hit);
    text = read_file(graph);
    text[text.find("module")] = 'M';  // a changed byte: the trailing hash no longer matches
    write_file(graph, text);
    outcome = run("run", dir, true);
    same_result(outcome, plain);
    full_check(outcome, 4);

    REQUIRE(run("run", dir, true).stats.hit);
    text = read_file(image);
    text[text.size() / 2] = static_cast<char>(text[text.size() / 2] ^ 0x5a);
    write_file(image, text);
    outcome = run("run", dir, true);
    same_result(outcome, plain);
    full_check(outcome, 4);

    REQUIRE(run("run", dir, true).stats.hit);
    fs::remove(image);
    outcome = run("run", dir, true);
    same_result(outcome, plain);
    full_check(outcome, 4);
}

TEST_CASE("graph cache: a cache of another build is never read") {
    const Scratch dir("foreign");
    write_program(dir);
    const Outcome plain = run("run", dir, false);

    const Outcome foreign = run("run", dir, true, "0123456789abcdef");
    same_result(foreign, plain);
    REQUIRE(foreign.stats.written);
    REQUIRE(run("run", dir, true, "0123456789abcdef").stats.hit);  // its own build reads it

    const Outcome ours = run("run", dir, true);  // this build
    same_result(ours, plain);
    full_check(ours, 4);
    CHECK(run("run", dir, true).stats.hit);  // and rewrote it under its own id
}

TEST_CASE("graph cache: a directory that cannot be written runs without a cache") {
    const Scratch dir("unwritable");
    write_program(dir);
    write_file(dir.file(".azri"), "a file where the cache directory belongs\n");
    const Outcome plain = run("run", dir, false);
    for (int round = 0; round < 2; ++round) {
        const Outcome outcome = run("run", dir, true);
        same_result(outcome, plain);
        full_check(outcome, 4);
        CHECK_FALSE(outcome.stats.written);
    }
}

TEST_CASE("graph cache: diagnostics never depend on the cache") {
    const Scratch dir("diagnostics");
    write_program(dir);
    REQUIRE(run("run", dir, true).stats.written);

    // A type error in Mid: the output is the uncached output and no cache is written.
    write_file(dir.file("mid.azr"), replace(mid_text, "-> Int64", "-> String"));
    for (const char* command : {"check", "run", "test"}) {
        CAPTURE(command);
        const Outcome plain = run(command, dir, false);
        const Outcome cached = run(command, dir, true);
        same_result(cached, plain);
        CHECK(cached.code == 3);
        CHECK_FALSE(cached.stats.written);
    }

    // Back to the cached text: the cache of the clean program is still good.
    write_file(dir.file("mid.azr"), mid_text);
    const Outcome back = run("run", dir, true);
    CHECK(back.stats.hit);
    CHECK(back.out == "21\n");

    // A module file that vanished is AZ-E0207, as without a cache.
    fs::remove(dir.file("tally.azr"));
    const Outcome plain_missing = run("run", dir, false);
    const Outcome missing = run("run", dir, true);
    same_result(missing, plain_missing);
    CHECK(missing.code == 3);
    CHECK_FALSE(missing.stats.hit);
}

TEST_CASE("graph cache: a root without entry main still reports AZ-E0701 on a cached run") {
    const Scratch dir("no_entry");
    write_file(dir.file("main.azr"),
               "module Main\n\nfn helper() -> Int64\neffects: none\n{\n    return 1\n}\n");
    const Outcome plain = run("run", dir, false);
    CHECK(plain.code == 3);
    const Outcome check = run("check", dir, true);  // may write a cache
    same_result(check, run("check", dir, false));
    const Outcome cached = run("run", dir, true);
    same_result(cached, plain);
    CHECK_FALSE(cached.stats.hit);
}

TEST_CASE("graph cache: a program of one module uses the cache and prints the same") {
    const Scratch dir("one_file");
    write_file(dir.file("main.azr"),
               "module Main\n\nentry main() -> ExitCode\neffects: io.stdout\n{\n"
               "    print(text: \"hello\")\n    return ExitCode.Success\n}\n");
    const Outcome plain = run("run", dir, false);
    CHECK(plain.out == "hello\n");
    same_result(run("run", dir, true), plain);
    const Outcome warm = run("run", dir, true);
    same_result(warm, plain);
    CHECK(warm.stats.hit);
    CHECK(warm.stats.parsed == 0);
}

TEST_CASE("graph cache: the image codec round-trips a linked program and refuses damaged bytes") {
    const Scratch dir("codec");
    write_program(dir);
    const std::string path = dir.file("main.azr").generic_string();
    const azri::SourceFile root(path, read_file(dir.file("main.azr")));
    const azri::Program program = azri::check_program(root, azri::CheckMode::run);
    REQUIRE_FALSE(program.has_errors());
    const azri::ir::Module module = azri::lower_program(program);
    const std::string bytes = azri::encode_image(module);

    const std::optional<azri::ir::Module> decoded = azri::decode_image(bytes);
    REQUIRE(decoded.has_value());
    CHECK(azri::encode_image(*decoded) == bytes);
    CHECK(decoded->functions.size() == module.functions.size());
    CHECK(decoded->files.size() == module.files.size());

    CHECK_FALSE(azri::decode_image(bytes.substr(0, bytes.size() - 1)).has_value());
    CHECK_FALSE(azri::decode_image(bytes + "x").has_value());
    CHECK_FALSE(azri::decode_image("").has_value());
    CHECK_FALSE(azri::decode_image("AZRIIMG1").has_value());
    std::string flipped = bytes;
    flipped[0] = 'X';
    CHECK_FALSE(azri::decode_image(flipped).has_value());
}

namespace {

// A `fn` that is not `pub` and omits its `effects:` clause: valid under AZRI_INFER=on,
// AZ-E0102 under the reference rule (`off`).
std::string omitted_effects_text() {
    return canonical(
        "module Main\n\nfn helper(amount: Int64) -> Int64\n{\n    return amount + 1\n}\n\n"
        "entry main() -> ExitCode\neffects: io.stdout\n{\n"
        "    let total: Int64 = helper(amount: 4)\n"
        "    print(text: total.to_string())\n    return ExitCode.Success\n}\n");
}

}  // namespace

TEST_CASE("graph cache: a run under AZRI_INFER=on neither reads nor writes the cache") {
    // (a) A cached run with infer on writes nothing; a cached run with infer off is the
    // uncached off run (AZ-E0102), whatever the on run did.
    const Scratch dir("infer_on_first");
    write_file(dir.file("main.azr"), omitted_effects_text());
    const Outcome plain_on = run("run", dir, false, std::string(), "on");
    const Outcome plain_off = run("run", dir, false);
    CHECK(plain_on.code == 0);
    CHECK(plain_on.out == "5\n");
    CHECK(plain_off.code == 3);

    const Outcome on = run("run", dir, true, std::string(), "on");
    same_result(on, plain_on);
    CHECK_FALSE(on.stats.hit);
    CHECK_FALSE(on.stats.written);
    CHECK_FALSE(fs::exists(dir.file(".azri")));

    const Outcome off = run("run", dir, true);
    same_result(off, plain_off);
    CHECK_FALSE(off.stats.hit);
    CHECK_FALSE(off.stats.written);
    CHECK_FALSE(fs::exists(dir.file(".azri")));
}

TEST_CASE("graph cache: a cache written under the default options is not read under infer on") {
    // (b) The reverse: a clean cached off run writes the cache, then a cached on run does
    // not hit it and prints what the uncached on run prints.
    const Scratch dir("infer_on_second");
    write_program(dir);  // valid under both rules
    const Outcome plain_on = run("run", dir, false, std::string(), "on");
    CHECK(plain_on.code == 0);
    CHECK(plain_on.out == "21\n");

    REQUIRE(run("run", dir, true).stats.written);
    const Outcome on = run("run", dir, true, std::string(), "on");
    same_result(on, plain_on);
    CHECK_FALSE(on.stats.hit);
    CHECK_FALSE(on.stats.written);
    full_check(on, 4);

    const Outcome off = run("run", dir, true);  // the cache is as the off run left it
    CHECK(off.stats.hit);
    CHECK(off.out == "21\n");
}

TEST_CASE("graph cache: the report of a non-root module names its file as without a cache") {
    // A run after an edit that breaks a non-root module: the cached run reports the
    // diagnostic with its `file:line:column`, byte for byte as the uncached run does.
    const Scratch dir("located_diagnostic");
    write_program(dir);
    REQUIRE(run("run", dir, true).stats.written);
    write_file(dir.file("mid.azr"), replace(mid_text, "-> Int64", "-> String"));
    const Outcome plain = run("check", dir, false);
    const Outcome cached = run("check", dir, true);
    same_result(cached, plain);
    CHECK(cached.code == 3);
    CHECK(cached.err.find("mid.azr:") != std::string::npos);
    CHECK_FALSE(cached.stats.written);
}

namespace {

// The four modules of write_program with a test case in three of them; the one of Mid
// fails on purpose (Mid.quad(1) is 4), so the report holds a located line.
void write_tested_program(const Scratch& dir) {
    write_file(dir.file("base.azr"),
               base_text +
                   "\ntest twice {\n    case \"doubles\":\n        expect twice(amount: 4) == 8\n}\n");
    write_file(dir.file("mid.azr"),
               mid_text + "\ntest quad {\n    case \"wrong on purpose\":\n"
                          "        expect quad(amount: 1) == 5\n}\n");
    write_file(dir.file("tally.azr"),
               tally_text +
                   "\ntest bump {\n    case \"adds one\":\n        expect bump(amount: 1) == 2\n}\n");
    write_file(dir.file("main.azr"), main_text);
}

}  // namespace

TEST_CASE("graph cache: azri test over several modules prints the same report warm") {
    const Scratch dir("tested");
    write_tested_program(dir);
    const Outcome plain = run("test", dir, false);
    CHECK(plain.code == 1);  // the case of Mid fails
    CHECK(plain.out.find("pass ") != std::string::npos);
    CHECK(plain.out.find("\"doubles\"") != std::string::npos);
    CHECK(plain.out.find("\"adds one\"") != std::string::npos);
    CHECK(plain.out.find("\"wrong on purpose\" at ") != std::string::npos);
    CHECK(plain.out.find("mid.azr:") != std::string::npos);  // the located line of the failed case
    CHECK(plain.out.find("test result: 2 passed, 1 failed, 3 executed") != std::string::npos);

    const Outcome cold = run("test", dir, true);
    same_result(cold, plain);
    CHECK(cold.stats.written);
    const Outcome warm = run("test", dir, true);
    same_result(warm, plain);
    CHECK(warm.stats.hit);
    CHECK(warm.stats.parsed == 0);
    CHECK(warm.stats.checked == 0);
}
