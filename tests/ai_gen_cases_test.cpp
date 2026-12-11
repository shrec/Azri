// Tests of `azri_ai_bench gen-cases` (bench/ai/gen_cases.hpp). The end-to-end cases run
// the fixture chain tests/ai_fixtures/gen_chain/ (project gen, a Python and a C++ program
// that differ on one command, `echo`; step 2 changes the output of `show`) and build both
// references of each step; the other cases need no build. Every case name starts with
// `gen-cases`, so tests/CMakeLists.txt runs them in a shard of their own, away from the
// measured azri_tests shard. Builds live under `.scratch/` of the source tree and are
// removed when the test ends.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "ai/cases.hpp"
#include "ai/chains.hpp"
#include "ai/files.hpp"
#include "ai/gen_cases.hpp"
#include "ai/lang.hpp"
#include "ai/process.hpp"
#include "ai/tasks.hpp"
#include "azri/json.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::Case;
using azri::ai::GenGrammar;

constexpr std::size_t case_count = 6;
constexpr std::size_t command_count = 5;
constexpr std::size_t step_count = 3;

fs::path fixture() {
    return azri::ai::utf8_path(AZRI_SOURCE_DIR "/tests/ai_fixtures/gen_chain");
}

fs::path step_dir(const fs::path& root, std::size_t step) {
    return root / "chains" / "gen-chain" / ("gen-chain-" + std::to_string(step));
}

std::string text_of(const fs::path& path) {
    const std::optional<std::string> text = azri::ai::read_corpus_text(path);
    REQUIRE_MESSAGE(text.has_value(), azri::ai::display_path(path));
    return *text;
}

GenGrammar grammar_at(const fs::path& path) {
    std::string error;
    const std::optional<GenGrammar> grammar = azri::ai::parse_grammar(text_of(path), &error);
    REQUIRE_MESSAGE(grammar.has_value(), error);
    return *grammar;
}

std::vector<Case> cases_of(const fs::path& path) {
    std::string error;
    const std::optional<std::vector<Case>> cases = azri::ai::load_case_file(path, &error);
    REQUIRE_MESSAGE(cases.has_value(), error);
    return *cases;
}

const Case* find_case(const std::vector<Case>& cases, const std::string& name) {
    for (const Case& item : cases) {
        if (item.name == name) {
            return &item;
        }
    }
    return nullptr;
}

std::vector<std::string> generated_names(const std::vector<Case>& cases) {
    std::vector<std::string> names;
    for (const Case& item : cases) {
        if (item.name.starts_with("gen-")) {
            names.push_back(item.name);
        }
    }
    return names;
}

std::vector<std::string> retired_names(const fs::path& path) {
    const std::optional<azri::Json> value = azri::parse_json(text_of(path));
    REQUIRE(value.has_value());
    std::vector<std::string> names;
    for (const azri::Json& item : value->items()) {
        names.emplace_back(*item.as_string());
    }
    return names;
}

// The lines of a case file that hold hand-written cases, as written (the commas cut off).
std::vector<std::string> hand_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    for (std::string line; std::getline(stream, line);) {
        if (line.starts_with("  {") && line.find("\"name\": \"gen-") == std::string::npos) {
            lines.push_back(line.ends_with(',') ? line.substr(0, line.size() - 1) : line);
        }
    }
    return lines;
}

bool has_echo(const std::string& script) {
    return script.find("echo ") != std::string::npos;
}

// The first seed whose step-1 scripts include one with `echo` (on which the two
// references disagree) and one without, so every outcome below is certain.
std::uint64_t mixed_seed(const GenGrammar& grammar) {
    for (std::uint64_t seed = 1; seed < 1000; ++seed) {
        std::size_t with = 0;
        for (std::size_t index = 0; index < case_count; ++index) {
            with += has_echo(azri::ai::generate_script(grammar, seed, 1, index, command_count)) ? 1 : 0;
        }
        if (with > 0 && with < case_count) {
            return seed;
        }
    }
    FAIL("no seed under 1000 mixes scripts with and without echo");
    return 0;
}

struct Outcome {
    int code = -1;
    std::string out;
};

Outcome generate(const fs::path& root, const fs::path& build, std::uint64_t seed) {
    azri::ai::GenOptions options;
    options.root = root;
    options.chain = "gen-chain";
    options.count = case_count;
    options.commands = command_count;
    options.seed = seed;
    options.tools = azri::ai::default_toolchain();
    options.scratch = build;
    std::ostringstream out;
    Outcome outcome;
    outcome.code = azri::ai::gen_cases_command(options, out);
    outcome.out = out.str();
    return outcome;
}

// A corpus under `folder`: the fixture project and chain, and the empty tasks directory
// the corpus loader needs (git keeps no empty directory).
fs::path copy_fixture(const azri_test::ScratchDir& scratch, const std::string& folder) {
    const fs::path root = scratch.path() / folder;
    fs::copy(fixture(), root, fs::copy_options::recursive);
    fs::create_directories(root / "tasks");
    return root;
}

// hidden.json and retire.json of every step, as bytes (`<absent>` for a missing file).
std::string snapshot(const fs::path& root) {
    std::string all;
    for (std::size_t step = 1; step <= step_count; ++step) {
        for (const char* file : {"hidden.json", "retire.json"}) {
            const fs::path path = step_dir(root, step) / file;
            all += std::string(file) + (fs::exists(path) ? text_of(path) : "<absent>\n");
        }
    }
    return all;
}

// One run of gen-cases on the fixture chain, made once and read by several cases.
struct Standard {
    azri_test::ScratchDir scratch{"ai_gen_cases_test"};
    GenGrammar grammar = grammar_at(fixture() / "chains" / "gen-chain" / "gen.json");
    std::uint64_t seed = mixed_seed(grammar);
    fs::path root = copy_fixture(scratch, "standard");
    Outcome outcome = generate(root, scratch.path() / "standard-build", seed);
};

const Standard& standard() {
    static const Standard run{};
    return run;
}

std::string case_name(std::uint64_t seed, std::size_t step, std::size_t index) {
    return "gen-" + std::to_string(seed) + "-" + std::to_string(step) + "-" +
           std::to_string(index);
}

}  // namespace

TEST_CASE("gen-cases generates a script from its arguments alone") {
    const GenGrammar grammar = grammar_at(fixture() / "chains" / "gen-chain" / "gen.json");
    const std::string script = azri::ai::generate_script(grammar, 5, 2, 3, 20);
    CHECK(script == azri::ai::generate_script(grammar, 5, 2, 3, 20));
    CHECK(script.starts_with("add 1\nshow\n"));
    CHECK(script.ends_with("\naudit\n"));
    CHECK(std::count(script.begin(), script.end(), '\n') == 2 + 20 + 1);
    bool other_seed_differs = false;
    for (std::size_t index = 0; index < case_count; ++index) {
        other_seed_differs = other_seed_differs ||
                             azri::ai::generate_script(grammar, 5, 2, index, 20) !=
                                 azri::ai::generate_script(grammar, 6, 2, index, 20);
    }
    CHECK(other_seed_differs);
    // A template is used from its step on: `twice` from step 1, `neg` from step 3.
    CHECK(azri::ai::generate_script(grammar, 1, 1, 0, 200).find("\nneg\n") == std::string::npos);
    CHECK(azri::ai::generate_script(grammar, 1, 2, 0, 200).find("\nneg\n") == std::string::npos);
    CHECK(azri::ai::generate_script(grammar, 1, 2, 0, 200).find("\ntwice\n") != std::string::npos);
    CHECK(azri::ai::generate_script(grammar, 1, 3, 0, 200).find("\nneg\n") != std::string::npos);
}

TEST_CASE("gen-cases: the exchange grammar adds the commands of each step at that step") {
    const GenGrammar grammar =
        grammar_at(azri::ai::utf8_path(AZRI_SOURCE_DIR "/bench/ai/chains/exchange-chain/gen.json"));
    // The first words the header and the step prompts give a command (and the setup lines);
    // `limit` and `interest` are the commands of the larger state 0 (S2-1b).
    const std::set<std::string> known{
        "instrument", "buy",    "sell",     "cancel",  "amend",   "clock",  "phase",
        "fees",       "owner",  "snapshot", "restore", "book",    "deposit", "withdraw",
        "borrow",     "repay",  "trades",   "portfolio", "order", "history", "audit",
        "account",    "limit",  "interest"};
    for (std::size_t step = 1; step <= 4; ++step) {
        const std::string script = azri::ai::generate_script(grammar, 11, step, 0, 400);
        CHECK(script.ends_with("\naudit\n"));
        CHECK((script.find("\nowner ") != std::string::npos) == (step >= 1));
        CHECK((script.find(" mtl") != std::string::npos) == (step >= 3));
        CHECK((script.find("\nhistory ") != std::string::npos) == (step >= 4));
        std::istringstream stream(script);
        for (std::string line; std::getline(stream, line);) {
            const std::string word = line.substr(0, line.find(' '));
            CHECK_MESSAGE(known.contains(word), line);
        }
    }
}

TEST_CASE("gen-cases refuses a malformed grammar and names the fault") {
    const struct {
        const char* json;
        const char* reason;
    } bad[] = {
        {R"({"setup": [], "pools": {}, "templates": [{"text": "x {nope}"}]})",
         "no pool named 'nope'"},
        {R"({"setup": [], "pools": {"a": []}, "templates": [{"text": "x"}]})", "pool 'a'"},
        {R"({"setup": [], "pools": {}, "templates": [{"text": "x", "weight": 0}]})", "template 1"},
        {R"({"setup": [], "pools": {"m": {"kind": "next_phase"}}, "templates": [{"text": "p {m}"}]})",
         "needs a pool named 'symbol'"},
        {R"({"setup": [], "pools": {}, "templates": [{"text": "x {"}]})", "template 1"},
        {"[]", "must be an object"},
        {"{", "invalid JSON"},
    };
    for (const auto& item : bad) {
        std::string error;
        CAPTURE(item.json);
        CHECK_FALSE(azri::ai::parse_grammar(item.json, &error).has_value());
        CHECK(error.find(item.reason) != std::string::npos);
    }
}

TEST_CASE("gen-cases names the first differing line of two outputs") {
    CHECK(azri::ai::first_difference("a\nb\n", "a\nb\n").empty());
    CHECK(azri::ai::first_difference("a\nb\n", "a\nc\n") == "line 2: python \"b\" cpp \"c\"");
    CHECK(azri::ai::first_difference("a\n", "a\nb\n") == "line 2: python \"\" cpp \"b\"");
    CHECK(azri::ai::first_difference("x", "x\ny") ==
          "line 2: python \"<end of output>\" cpp \"y\"");
}

TEST_CASE("gen-cases refuses a count or a number of commands out of range, and uses no library distribution") {
    azri::ai::GenOptions options;
    options.count = 0;
    options.commands = 5;
    std::ostringstream out;
    CHECK(azri::ai::gen_cases_command(options, out) == 2);
    CHECK(out.str().find("--count") != std::string::npos);
    options.count = 1;
    options.commands = azri::ai::max_gen_commands + 1;
    CHECK(azri::ai::gen_cases_command(options, out) == 2);
    const std::string source = text_of(azri::ai::utf8_path(AZRI_SOURCE_DIR "/bench/ai/gen_cases.cpp"));
    CHECK(source.find("uniform_") == std::string::npos);
    CHECK(source.find("mt19937_64") != std::string::npos);
}

TEST_CASE("gen-cases writes the same bytes for the same arguments, also on a rerun") {
    const Standard& first = standard();
    REQUIRE(first.outcome.code == 0);
    const azri_test::ScratchDir scratch("ai_gen_cases_test");
    const fs::path again = copy_fixture(scratch, "again");
    const Outcome second = generate(again, scratch.path() / "again-build", first.seed);
    CHECK(second.code == 0);
    CHECK(second.out == first.outcome.out);
    CHECK(snapshot(again) == snapshot(first.root));
    // A rerun over its own output replaces the generated cases and writes the same bytes.
    const Outcome rerun = generate(again, scratch.path() / "rerun-build", first.seed);
    CHECK(rerun.code == 0);
    CHECK(rerun.out == first.outcome.out);
    CHECK(snapshot(again) == snapshot(first.root));
}

TEST_CASE("gen-cases keeps hand-written cases byte for byte and ends every script in audit") {
    const Standard& run = standard();
    REQUIRE(run.outcome.code == 0);
    for (std::size_t step = 1; step <= step_count; ++step) {
        const fs::path before = step_dir(fixture(), step) / "hidden.json";
        const fs::path after = step_dir(run.root, step) / "hidden.json";
        CHECK(hand_lines(text_of(after)) == hand_lines(text_of(before)));
        std::size_t made = 0;
        for (const Case& item : cases_of(after)) {
            if (!item.name.starts_with("gen-")) {
                continue;
            }
            ++made;
            REQUIRE(item.files.size() == 1);
            CHECK(item.args == std::vector<std::string>{"script.txt"});
            CHECK(item.files.front().first == "script.txt");
            CHECK(item.files.front().second.ends_with("\naudit\n"));
            CHECK(item.stdout_text.ends_with("audit pass\n"));
            CHECK(item.exit_code == 0);
        }
        CHECK(made > 0);
    }
}

TEST_CASE("gen-cases skips a script on which the two references disagree and reports it") {
    const Standard& run = standard();
    REQUIRE(run.outcome.code == 0);
    std::size_t reported = 0;
    for (std::size_t step = 1; step <= step_count; ++step) {
        const std::vector<Case> hidden = cases_of(step_dir(run.root, step) / "hidden.json");
        for (std::size_t index = 1; index <= case_count; ++index) {
            const std::string name = case_name(run.seed, step, index);
            const bool echoes =
                has_echo(azri::ai::generate_script(run.grammar, run.seed, step, index - 1, command_count));
            CAPTURE(name);
            CHECK((find_case(hidden, name) == nullptr) == echoes);
            const bool printed = run.outcome.out.find("disagree " + name + ": line ") != std::string::npos;
            CHECK(printed == echoes);
            reported += printed ? 1 : 0;
        }
    }
    CHECK(reported > 0);
}

TEST_CASE("gen-cases retires a carried case whose output a step changes and adds it again") {
    const Standard& run = standard();
    REQUIRE(run.outcome.code == 0);
    const std::vector<Case> hidden1 = cases_of(step_dir(run.root, 1) / "hidden.json");
    const std::vector<Case> hidden2 = cases_of(step_dir(run.root, 2) / "hidden.json");
    const std::vector<Case> hidden3 = cases_of(step_dir(run.root, 3) / "hidden.json");
    const std::vector<std::string> made = generated_names(hidden1);
    REQUIRE_FALSE(made.empty());
    // Step 1 carries only hand-written cases; step 2 changes `show`, which every script
    // runs in its setup; step 3 changes no carried output.
    CHECK_FALSE(fs::exists(step_dir(run.root, 1) / "retire.json"));
    CHECK(retired_names(step_dir(run.root, 2) / "retire.json") == made);
    CHECK_FALSE(fs::exists(step_dir(run.root, 3) / "retire.json"));
    for (const std::string& name : made) {
        CAPTURE(name);
        const Case* old = find_case(hidden1, name);
        const Case* again = find_case(hidden2, name + "-s2");
        REQUIRE(old != nullptr);
        REQUIRE(again != nullptr);
        CHECK(find_case(hidden2, name) == nullptr);
        CHECK(old->stdout_text.find("total 1\n") != std::string::npos);
        CHECK(again->stdout_text.find("total=1\n") != std::string::npos);
        CHECK(again->files == old->files);
        CHECK(find_case(hidden3, name + "-s2") != nullptr);
    }
    // The cases generated at step 2 are carried to step 3 unchanged.
    for (const std::string& name : generated_names(hidden2)) {
        if (name.find("-s2") == std::string::npos) {
            CHECK(find_case(hidden3, name) != nullptr);
        }
    }
    // The files obey the chain format: every carried case is kept or retired (gate 8).
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(run.root, &errors);
    REQUIRE(corpus.has_value());
    const std::vector<azri::ai::Chain> chains = azri::ai::load_chains(run.root, *corpus, &errors);
    CHECK(errors.empty());
    CHECK(chains.size() == 1);
}
