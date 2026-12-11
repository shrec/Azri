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
#include "ai/commands.hpp"
#include "ai/files.hpp"
#include "ai/gen_cases.hpp"
#include "ai/lang.hpp"
#include "ai/lang_plan.hpp"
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

std::vector<std::string> names_of(const std::vector<Case>& cases) {
    std::vector<std::string> names;
    for (const Case& item : cases) {
        names.push_back(item.name);
    }
    return names;
}

std::vector<std::string> sorted(std::vector<std::string> names) {
    std::sort(names.begin(), names.end());
    return names;
}

// `base` followed by `more`.
std::vector<std::string> then(std::vector<std::string> base, const std::vector<std::string>& more) {
    base.insert(base.end(), more.begin(), more.end());
    return base;
}

// The name of the case on a line of a case file.
std::string name_of(const std::string& line) {
    std::string error;
    const std::optional<std::vector<Case>> parsed = azri::ai::parse_cases("[" + line + "]", &error);
    REQUIRE_MESSAGE(parsed.has_value(), error);
    return parsed->front().name;
}

// The chains of the corpus under `root`, loaded without a single error.
std::vector<azri::ai::Chain> loaded_chains(const fs::path& root) {
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(root, &errors);
    REQUIRE(corpus.has_value());
    std::vector<azri::ai::Chain> chains = azri::ai::load_chains(root, *corpus, &errors);
    CHECK(errors.empty());
    return chains;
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
    // `limit` and `interest` are the commands of the larger state 0 (S2-1b), `band` that of
    // step 5, `haircut` that of step 9, `reserved` that of step 10 and `group` that of step
    // 11; step 7 adds the option `trail=` to buy and sell, no command, and step 12 changes
    // a rule of `band`, no form.
    const std::set<std::string> known{
        "instrument", "buy",    "sell",     "cancel",  "amend",   "clock",  "phase",
        "fees",       "owner",  "snapshot", "restore", "book",    "deposit", "withdraw",
        "borrow",     "repay",  "trades",   "portfolio", "order", "history", "audit",
        "account",    "limit",  "interest", "band",    "haircut", "reserved", "group"};
    for (std::size_t step = 1; step <= 12; ++step) {
        const std::string script = azri::ai::generate_script(grammar, 11, step, 0, 400);
        CHECK(script.ends_with("\naudit\n"));
        CHECK((script.find("\nowner ") != std::string::npos) == (step >= 1));
        CHECK((script.find(" mtl") != std::string::npos) == (step >= 3));
        CHECK((script.find("\nhistory ") != std::string::npos) == (step >= 4));
        CHECK((script.find("\nband ") != std::string::npos) == (step >= 5));
        CHECK((script.find(" trail=") != std::string::npos) == (step >= 7));
        CHECK((script.find("\nhaircut ") != std::string::npos) == (step >= 9));
        CHECK((script.find("\nreserved ") != std::string::npos) == (step >= 10));
        CHECK((script.find("\ngroup ") != std::string::npos) == (step >= 11));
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
    // The fixture files repeat the carried cases; the command writes a step's own hand-written
    // cases only: the lines of the fixture file without the carried ones (the project's
    // cases.json for step 1, then every hand-written case of the step before).
    std::vector<std::string> carried = names_of(cases_of(fixture() / "projects" / "gen" / "cases.json"));
    for (std::size_t step = 1; step <= step_count; ++step) {
        const fs::path before = step_dir(fixture(), step) / "hidden.json";
        const fs::path after = step_dir(run.root, step) / "hidden.json";
        std::vector<std::string> own;
        for (const std::string& line : hand_lines(text_of(before))) {
            if (std::find(carried.begin(), carried.end(), name_of(line)) == carried.end()) {
                own.push_back(line);
            }
        }
        CHECK(own.size() < hand_lines(text_of(before)).size());
        CHECK(hand_lines(text_of(after)) == own);
        carried = then(carried, names_of(cases_of(before)));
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
    // The files obey the chain format; step 3 is read as the loader gives it: carried
    // cases are not in the file, so the full hidden set is the loaded one.
    const std::vector<azri::ai::Chain> chains = loaded_chains(run.root);
    REQUIRE(chains.size() == 1);
    const std::vector<Case> hidden1 = cases_of(step_dir(run.root, 1) / "hidden.json");
    const std::vector<Case> hidden2 = cases_of(step_dir(run.root, 2) / "hidden.json");
    const std::vector<Case>& hidden3 = chains.front().steps[2].task.hidden;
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
}

TEST_CASE("gen-cases writes only the step's own cases and the loaded sets are the explicit ones") {
    const Standard& run = standard();
    REQUIRE(run.outcome.code == 0);
    const std::vector<azri::ai::Chain> chains = loaded_chains(run.root);
    REQUIRE(chains.size() == 1);
    REQUIRE(chains.front().steps.size() == step_count);
    std::vector<std::string> explicit_gen;  // the generated cases of the step before
    for (std::size_t step = 1; step <= step_count; ++step) {
        CAPTURE(step);
        // New scripts the two references agree on (the others have `echo`), and the
        // carried generated cases that step 2 re-adds as `-s2` because it changes `show`.
        std::vector<std::string> own_gen;
        std::vector<std::string> carried_gen;
        for (const std::string& name : explicit_gen) {
            (step == 2 ? own_gen : carried_gen).push_back(step == 2 ? name + "-s2" : name);
        }
        for (std::size_t index = 1; index <= case_count; ++index) {
            const std::string script =
                azri::ai::generate_script(run.grammar, run.seed, step, index - 1, command_count);
            if (!has_echo(script)) {
                own_gen.push_back(case_name(run.seed, step, index));
            }
        }
        // The explicit form: every hand-written case of the fixture's file (it repeats the
        // carried ones) and every generated case of the step, own or carried.
        std::vector<std::string> expected = then(own_gen, carried_gen);
        for (const Case& item : cases_of(step_dir(fixture(), step) / "hidden.json")) {
            expected.push_back(item.name);
        }
        const azri::ai::ChainStep& loaded = chains.front().steps[step - 1];
        CHECK(sorted(names_of(loaded.task.hidden)) == sorted(expected));
        // The file holds the own cases only: no carried name, the own generated cases all.
        const std::vector<Case> file = cases_of(step_dir(run.root, step) / "hidden.json");
        for (const Case& item : file) {
            CAPTURE(item.name);
            CHECK(std::find(loaded.carried.begin(), loaded.carried.end(), item.name) ==
                  loaded.carried.end());
        }
        CHECK(sorted(generated_names(file)) == sorted(own_gen));
        explicit_gen = then(own_gen, carried_gen);
    }
}

// ---- The implicit carry of chains.hpp, on a chain `carry` over the project sum of
// tests/ai_fixtures/, written to the scratch directory (no build). A step's hidden.json
// holds its own cases; its first case is the visible one.

namespace {

fs::path sum_fixtures() {
    return azri::ai::utf8_path(AZRI_SOURCE_DIR "/tests/ai_fixtures");
}

std::string case_text(const std::string& name, const std::string& out = "x") {
    return "{\"name\": \"" + name + "\", \"args\": [\"" + name +
           "\"], \"files\": {}, \"stdout\": \"" + out + "\\n\", \"exit\": 0}";
}

std::string array_text(const std::vector<std::string>& cases) {
    std::string text = "[\n";
    for (std::size_t at = 0; at < cases.size(); ++at) {
        text += "  " + cases[at] + (at + 1 < cases.size() ? ",\n" : "\n");
    }
    return text + "]\n";
}

struct CarryStep {
    std::vector<std::string> hidden;  // the case texts of hidden.json
    std::string retire;               // the text of retire.json, "" for no file
};

// Step k with three own cases s<k>a, s<k>b, s<k>c.
CarryStep plain_step(std::size_t k) {
    const std::string name = "s" + std::to_string(k);
    return CarryStep{{case_text(name + "a"), case_text(name + "b"), case_text(name + "c")}, ""};
}

// The corpus root with the chain `carry` of `steps` steps.
fs::path carry_corpus(const azri_test::ScratchDir& scratch, const std::string& folder,
                      const std::vector<CarryStep>& steps) {
    const fs::path root = scratch.path() / folder;
    fs::create_directories(root / "tasks");
    fs::copy(sum_fixtures() / "projects", root / "projects", fs::copy_options::recursive);
    std::string ids;
    for (std::size_t k = 1; k <= steps.size(); ++k) {
        const std::string id = "carry-" + std::to_string(k);
        const fs::path dir = root / "chains/carry" / id;
        const CarryStep& step = steps[k - 1];
        fs::create_directories(dir / "ref");
        REQUIRE(azri::ai::write_file(dir / "task.json",
                                     "{\"id\": \"" + id + "\", \"kind\": \"brownfield\", "
                                     "\"project\": \"sum\", \"category\": \"feature\", "
                                     "\"prompt\": \"p\"}\n"));
        REQUIRE(azri::ai::write_file(dir / "visible.json", array_text({step.hidden.front()})));
        REQUIRE(azri::ai::write_file(dir / "hidden.json", array_text(step.hidden)));
        if (!step.retire.empty()) {
            REQUIRE(azri::ai::write_file(dir / "retire.json", step.retire));
        }
        for (const char* source : {"main.azr", "main.py", "main.cpp"}) {
            REQUIRE(azri::ai::write_file(dir / "ref" / (std::string(source) + ".edits"), "x\n"));
        }
        ids += (k == 1 ? "\"" : ", \"") + id + "\"";
    }
    REQUIRE(azri::ai::write_file(root / "chains/carry/chain.json",
                                 "{\"id\": \"carry\", \"project\": \"sum\", \"steps\": [" + ids +
                                     "]}\n"));
    return root;
}

struct Loaded {
    std::vector<azri::ai::Chain> chains;
    std::vector<std::string> errors;
};

Loaded load_carry(const fs::path& root) {
    Loaded loaded;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(root, &loaded.errors);
    REQUIRE(corpus.has_value());
    REQUIRE(loaded.errors.empty());
    loaded.chains = azri::ai::load_chains(root, *corpus, &loaded.errors);
    return loaded;
}

// The lines of the project's cases.json (carried_1), each one case, as written.
std::vector<std::string> project_lines() {
    std::vector<std::string> lines;
    std::istringstream stream(text_of(sum_fixtures() / "projects/sum/cases.json"));
    for (std::string line; std::getline(stream, line);) {
        if (line.starts_with("  {")) {
            lines.push_back(line.substr(2, line.size() - 2 - (line.ends_with(',') ? 1 : 0)));
        }
    }
    return lines;
}

std::vector<std::string> project_names() {
    std::vector<std::string> names;
    for (const std::string& line : project_lines()) {
        names.push_back(name_of(line));
    }
    return names;
}

// carry_corpus of three steps with "refs_through": <refs> (S2-4a) in chain.json, the azri
// references after step k removed, and an azri reference of step 1 that applies.
fs::path partial_corpus(const azri_test::ScratchDir& scratch, const std::string& folder,
                        const std::string& refs, std::size_t k) {
    const fs::path root =
        carry_corpus(scratch, folder, {plain_step(1), plain_step(2), plain_step(3)});
    std::string json = text_of(root / "chains/carry/chain.json");
    json.insert(json.rfind('}'), ", \"refs_through\": " + refs);
    REQUIRE(azri::ai::write_file(root / "chains/carry/chain.json", json));
    const std::string program = text_of(root / "projects/sum/main.azr");  // kept as it is
    REQUIRE(azri::ai::write_file(root / "chains/carry/carry-1/ref/main.azr.edits",
                                 "<<<<<<< FIND\n" + program + "=======\n" + program +
                                     ">>>>>>> REPLACE\n"));
    for (std::size_t step = k + 1; step <= 3; ++step) {
        fs::remove(root / "chains/carry" / ("carry-" + std::to_string(step)) / "ref/main.azr.edits");
    }
    return root;
}

}  // namespace

TEST_CASE("load_chains: a step whose hidden.json lists only its own cases carries the rest implicitly") {
    const azri_test::ScratchDir scratch("ai_gen_cases_test");
    std::vector<CarryStep> steps{plain_step(1), plain_step(2), plain_step(3)};
    // Step 3 retires s1b and adds it again with new content, after its other own cases.
    steps[2].hidden.push_back(case_text("s1b-s3", "y"));
    steps[2].retire = "[\"s1b\"]\n";
    const Loaded loaded = load_carry(carry_corpus(scratch, "carry-implicit", steps));
    CHECK(loaded.errors.empty());
    REQUIRE(loaded.chains.size() == 1);
    const std::vector<azri::ai::ChainStep>& chain = loaded.chains.front().steps;
    REQUIRE(chain.size() == 3);
    const std::vector<std::string> project = project_names();
    const std::vector<std::string> step1 = then(project, {"s1a", "s1b", "s1c"});
    const std::vector<std::string> step2 = then(step1, {"s2a", "s2b", "s2c"});
    // The carried order, without the retired s1b, then the file's own cases.
    const std::vector<std::string> step3 = then(
        then(project, {"s1a", "s1c", "s2a", "s2b", "s2c"}), {"s3a", "s3b", "s3c", "s1b-s3"});
    CHECK(names_of(chain[0].task.hidden) == step1);
    CHECK(names_of(chain[1].task.hidden) == step2);
    CHECK(names_of(chain[2].task.hidden) == step3);
    CHECK(chain[0].carried == project);
    CHECK(chain[1].carried == step1);
    CHECK(chain[2].carried == step2);  // carried_{k+1} is the full set of step k
    CHECK(chain[2].retire == std::vector<std::string>{"s1b"});
    CHECK(chain[2].task.hidden.back().stdout_text == "y\n");
    CHECK(chain[2].task.visible.size() == 1);
}

TEST_CASE("load_chains: an identical copy of a carried case is accepted and counted once") {
    const azri_test::ScratchDir scratch("ai_gen_cases_test");
    std::vector<CarryStep> steps{plain_step(1), plain_step(2), plain_step(3)};
    steps[1].hidden.push_back(case_text("s1b"));  // the explicit form of the carried case
    const Loaded loaded = load_carry(carry_corpus(scratch, "carry-copy", steps));
    CHECK(loaded.errors.empty());
    REQUIRE(loaded.chains.size() == 1);
    const std::vector<azri::ai::ChainStep>& chain = loaded.chains.front().steps;
    const std::vector<std::string> step2 =
        then(then(project_names(), {"s1a", "s1b", "s1c"}), {"s2a", "s2b", "s2c"});
    CHECK(names_of(chain[1].task.hidden) == step2);  // s1b once, at its carried place
    CHECK(chain[2].carried == step2);
}

TEST_CASE("load_chains: a file that lists every carried case (the form before the implicit carry) stays valid") {
    const azri_test::ScratchDir scratch("ai_gen_cases_test");
    // Step 2 repeats every non-retired case of carried_2 and re-adds the retired s1b under
    // its own name with new content, as the files written before the implicit carry do.
    std::vector<std::string> hidden{case_text("s2a")};
    for (const std::string& line : project_lines()) {
        hidden.push_back(line);
    }
    for (const std::string& line : {case_text("s1a"), case_text("s1c"), case_text("s2b"),
                                    case_text("s2c"), case_text("s1b", "re-added")}) {
        hidden.push_back(line);
    }
    std::vector<CarryStep> steps{plain_step(1), CarryStep{hidden, "[\"s1b\"]\n"}, plain_step(3)};
    const Loaded loaded = load_carry(carry_corpus(scratch, "carry-full", steps));
    CHECK(loaded.errors.empty());
    REQUIRE(loaded.chains.size() == 1);
    const std::vector<azri::ai::ChainStep>& chain = loaded.chains.front().steps;
    CHECK(names_of(chain[1].task.hidden) ==
          then(then(project_names(), {"s1a", "s1c"}), {"s2a", "s2b", "s2c", "s1b"}));
    CHECK(chain[1].task.hidden.back().stdout_text == "re-added\n");
}

TEST_CASE("load_chains reports a carried case that differs, a retired name in the file and an unknown retire") {
    const azri_test::ScratchDir scratch("ai_gen_cases_test");
    const struct {
        const char* folder;
        std::string retire;
        std::string line;
        const char* file;
        std::string reason;
    } bad[] = {
        {"carry-differs", "", case_text("s1b", "changed"), "hidden.json",
         "carried case 's1b' differs from the carried case and is not listed in retire.json"},
        {"carry-retired", "[\"s1b\"]\n", case_text("s1b"), "hidden.json",
         "case 's1b' is retired; add it again as 's1b-s2'"},
        {"carry-unknown", "[\"nope\"]\n", case_text("s2d"), "retire.json",
         "'nope' is not a case of the carried set"},
    };
    for (const auto& item : bad) {
        std::vector<CarryStep> steps{plain_step(1), plain_step(2), plain_step(3)};
        steps[1].hidden.push_back(item.line);
        steps[1].retire = item.retire;
        const fs::path root = carry_corpus(scratch, item.folder, steps);
        const Loaded loaded = load_carry(root);
        CAPTURE(item.folder);
        CHECK(loaded.chains.empty());
        CHECK(loaded.errors ==
              std::vector<std::string>{azri::ai::display_path(root / "chains/carry/carry-2" /
                                                              item.file) +
                                       ": " + item.reason});
    }
}

TEST_CASE("load_chains takes 11 and 12 steps and refuses 13") {
    const azri_test::ScratchDir scratch("ai_gen_cases_test");
    const std::size_t base = project_names().size();
    for (const std::size_t count : {11U, 12U, 13U}) {
        std::vector<CarryStep> steps;
        for (std::size_t k = 1; k <= count; ++k) {
            steps.push_back(plain_step(k));
        }
        const fs::path root = carry_corpus(scratch, "carry-" + std::to_string(count), steps);
        const Loaded loaded = load_carry(root);
        CAPTURE(count);
        if (count == 13) {
            CHECK(loaded.chains.empty());
            CHECK(loaded.errors ==
                  std::vector<std::string>{azri::ai::display_path(root / "chains/carry/chain.json") +
                                           ": steps has 13 ids, not 3 to 12"});
            continue;
        }
        CHECK(loaded.errors.empty());
        REQUIRE(loaded.chains.size() == 1);
        REQUIRE(loaded.chains.front().steps.size() == count);
        CHECK(loaded.chains.front().steps.back().task.hidden.size() == base + 3 * count);
    }
}

TEST_CASE("load_chains: refs_through {\"azri\": k} loads, gate 9 gets state_1..k, run refuses it") {
    const azri_test::ScratchDir scratch("ai_gen_cases_test");
    using azri::ai::Arm, azri::ai::Lang;
    for (const std::size_t k : {0U, 1U}) {
        const std::string at = std::to_string(k);
        const fs::path root = partial_corpus(scratch, "refs-" + at, "{\"azri\": " + at + "}", k);
        const Loaded loaded = load_carry(root);
        REQUIRE((loaded.errors.empty() && loaded.chains.size() == 1));
        const azri::ai::Chain& chain = loaded.chains.front();
        CHECK((chain.refs(Lang::azri) == k && chain.refs(Lang::cpp) == 3));
        std::vector<std::string> errors;
        std::optional<azri::ai::ApplyFailure> failure;  // none: step k + 1 is never tried
        CHECK(azri::ai::chain_states(chain, Lang::azri, errors, failure).value().size() == k);
        CHECK_FALSE(failure.has_value());
        const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(root, &errors);
        REQUIRE(corpus.has_value());
        std::ostringstream out, err;
        const auto announce = [&](const std::vector<Arm>& arms) {
            return azri::ai::announce_plan(azri::ai::plan_languages(
                azri::ai::schedule({"m"}, arms, {"carry"}, 1), *corpus, loaded.chains), out, err);
        };
        CHECK(announce({Arm::python, Arm::cpp}) == 0);
        CHECK((announce({Arm::python, Arm::azri_text}) == 1 && out.str().empty()));
        CHECK(err.str() == "refuse m/azri-text/carry: the azri references of chain carry " +
                               ("end at step " + at + " of 3 (refs_through)\n"));
    }
}

TEST_CASE("load_chains reports refs_through out of range or unlisted, and a reference after k") {
    const azri_test::ScratchDir scratch("ai_gen_cases_test");
    const std::string range = "refs_through 'azri' must be an integer from 0 to 2";
    const std::string unlisted = "refs_through names 'azri', not a language of the project 'sum'";
    const std::vector<std::vector<std::string>> bad{
        {"{\"azri\": 3}", range}, {"{\"azri\": -1}", range}, {"{\"azri\": true}", range},
        {"[1]", "refs_through must be an object {\"<lang>\": k}"},
        {"{\"go\": 1}", "refs_through names 'go', not a language of the project 'sum'"},
        {"{\"azri\": 1}", unlisted}};  // with languages.json ["python", "cpp"]
    for (std::size_t at = 0; at < bad.size(); ++at) {
        const fs::path root = partial_corpus(scratch, "bad-" + std::to_string(at), bad[at][0], 0);
        if (bad[at][1] == unlisted) {
            REQUIRE(azri::ai::write_file(root / "projects/sum/languages.json",
                                         "[\"python\", \"cpp\"]\n"));
            fs::remove(root / "projects/sum/main.azr");
        }
        CHECK(load_carry(root).errors ==
              std::vector<std::string>{azri::ai::display_path(root / "chains/carry/chain.json") +
                                       ": " + bad[at][1]});
    }
    const fs::path chain = partial_corpus(scratch, "late", "{\"azri\": 1}", 1) / "chains/carry";
    fs::create_directories(chain / "carry-2/ref/azri");  // a reference after k, in either form
    REQUIRE(azri::ai::write_file(chain / "carry-3/ref/main.azr.edits", "x\n"));
    const Loaded loaded = load_carry(chain.parent_path().parent_path());
    const std::string reason = ": azri has no reference after step 1 (refs_through)";
    const std::string step = azri::ai::display_path(chain) + "/carry-";
    CHECK(loaded.chains.empty());
    CHECK(loaded.errors == std::vector<std::string>{step + "2/ref/azri" + reason,
                                                    step + "3/ref/main.azr.edits" + reason});
}

TEST_CASE("gen-cases refuses a chain whose cpp references end early, before any build or write") {
    const azri_test::ScratchDir scratch("ai_gen_cases_test");
    const fs::path root = copy_fixture(scratch, "partial");
    const fs::path chain_json = root / "chains/gen-chain/chain.json";
    std::string json = text_of(chain_json);
    json.insert(json.rfind('}'), ", \"refs_through\": {\"cpp\": 1}");
    REQUIRE(azri::ai::write_file(chain_json, json));
    REQUIRE(fs::remove(step_dir(root, 2) / "ref/main.cpp.edits"));
    REQUIRE(fs::remove(step_dir(root, 3) / "ref/main.cpp.edits"));
    const std::string before = snapshot(root);
    const Outcome outcome = generate(root, scratch.path() / "partial-build", 1);
    CHECK(outcome.code == 1);  // the chain loads, but python is alone at steps 2 and 3
    CHECK(outcome.out == "invalid " + azri::ai::display_path(chain_json) + ": the cpp references" +
                             " of chain gen-chain end at step 1 of 3 (refs_through)\n");
    CHECK(snapshot(root) == before);
    CHECK_FALSE(fs::exists(scratch.path() / "partial-build"));
}
