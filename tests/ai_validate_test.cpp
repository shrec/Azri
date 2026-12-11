// Tests of `azri_ai_bench validate` (bench/ai/commands.hpp) on the fixture corpus
// tests/ai_fixtures/: the program "sum" in AZRI, Python and C++, the valid tasks
// sum-count and green-reverse, and the invalid sum-base-passes (its base already
// passes) and green-ref-fails (its reference fails a case). The chain gates 7-9 use the
// chains of tests/ai_fixtures/chain_fixtures/ over sum: sum-chain (valid),
// bad-chain-json, bad-step-order, bad-carried (gate 8) and bad-states (gate 9). The
// directory form of B1 and languages.json (with the skip of `run`) are tested on
// tests/ai_fixtures/multifile/ (project split, task split-count, chain split-chain).
// `test` and run_cases are in tests/ai_test_command_test.cpp. Builds live under
// `.scratch/ai_validate_test/` of the source tree and are removed when the test ends.

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <doctest.h>

#include "ai/chain_run.hpp"
#include "ai/chains.hpp"
#include "ai/commands.hpp"
#include "ai/files.hpp"
#include "ai/lang.hpp"
#include "ai/lang_plan.hpp"
#include "ai/process.hpp"
#include "ai/program.hpp"
#include "ai/tasks.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using azri::ai::Lang;

fs::path fixtures() {
    return azri::ai::utf8_path(AZRI_SOURCE_DIR "/tests/ai_fixtures");
}

// A unique directory of the source tree's `.scratch/` per instance (scratch_dir.hpp).
class Scratch {
public:
    Scratch() : dir_("ai_validate_test", azri::ai::utf8_path(AZRI_SOURCE_DIR)) {}

    const fs::path& directory() const { return dir_.path(); }

private:
    azri_test::ScratchDir dir_;
};

struct Outcome {
    int code = -1;
    std::string out;
};

// `jobs` 0 is the core-derived default the other tests and the ctest use.
Outcome validate(const Scratch& scratch, const fs::path& root, std::size_t min_tasks = 0,
                 std::size_t jobs = 0, azri::ai::ValidatePart part = azri::ai::ValidatePart::all,
                 std::size_t max_azri_lines = azri::ai::max_azri_state_lines,
                 std::optional<azri::ai::ValidateShard> shard = std::nullopt) {
    azri::ai::ValidateOptions options;
    options.root = root;
    options.min_lines = 1;
    options.min_tasks = min_tasks;
    options.max_azri_lines = max_azri_lines;
    options.part = part;
    options.shard = shard;
    options.tools = azri::ai::default_toolchain();
    options.scratch = scratch.directory() / "build";
    options.jobs = jobs;
    std::ostringstream out;
    Outcome outcome;
    outcome.code = azri::ai::validate_command(options, out);
    outcome.out = out.str();
    return outcome;
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        lines.push_back(line);
    }
    return lines;
}

// A corpus under `folder` of the scratch directory: the fixture project `sum`, no
// tasks, and the named chains of tests/ai_fixtures/chain_fixtures copied to
// <corpus>/chains (kept apart from the fixture root so the task tests above never
// see them).
fs::path chain_corpus(const Scratch& scratch, const std::string& folder,
                      const std::vector<std::string>& chains) {
    const fs::path corpus = scratch.directory() / folder;
    fs::create_directories(corpus / "tasks");
    fs::create_directories(corpus / "chains");
    fs::copy(fixtures() / "projects", corpus / "projects", fs::copy_options::recursive);
    for (const std::string& chain : chains) {
        fs::copy(fixtures() / "chain_fixtures" / chain, corpus / "chains" / chain,
                 fs::copy_options::recursive);
    }
    return corpus;
}

std::string invalid_line(const fs::path& path, const std::string& reason) {
    return "invalid " + azri::ai::display_path(path) + ": " + reason + "\n";
}

}  // namespace

TEST_CASE("load_corpus reads the fixture corpus in name order") {
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(fixtures(), &errors);
    REQUIRE(corpus.has_value());
    CHECK(errors.empty());
    REQUIRE(corpus->projects.size() == 1);
    CHECK(corpus->projects.front().name == "sum");
    REQUIRE(corpus->tasks.size() == 4);
    CHECK(corpus->tasks[0].id == "green-ref-fails");
    CHECK(corpus->tasks[1].id == "green-reverse");
    CHECK(corpus->tasks[2].id == "sum-base-passes");
    const azri::ai::Task& count = corpus->tasks[3];
    CHECK(count.id == "sum-count");
    CHECK(count.project == std::optional<std::string>("sum"));
    CHECK(count.visible.size() == 1);
    CHECK(count.hidden.size() == 3);
    std::string error;
    const std::optional<std::string> reference =
        azri::ai::reference_source(*corpus, count, Lang::azri, &error);
    REQUIRE_MESSAGE(reference.has_value(), error);
    CHECK(reference->find("    if command == \"count\" {\n") != std::string::npos);
    CHECK(azri::ai::base_source(*corpus, count, Lang::python).has_value());
    CHECK_FALSE(azri::ai::base_source(*corpus, corpus->tasks[1], Lang::python).has_value());
    const Scratch scratch;
    CHECK_FALSE(azri::ai::load_corpus(scratch.directory() / "absent", &errors).has_value());
}

// validate reports exactly the two deliberately invalid fixture tasks, the same way on
// one worker and on four.
TEST_CASE("validate prints the same output and exit code on one worker and on four") {
    const Scratch scratch;
    const Outcome one = validate(scratch, fixtures(), 0, 1);
    const Outcome four = validate(scratch, fixtures(), 0, 4);
    CHECK(four.out == one.out);
    CHECK(four.code == one.code);
    // The one-worker output is the sequential one: the two invalid tasks in corpus
    // order, one line per language in the order azri, python, cpp.
    CHECK(one.code == 1);
    const std::vector<std::string> lines = lines_of(one.out);
    REQUIRE(lines.size() == 6);
    const std::vector<std::string> langs{"azri", "python", "cpp"};
    const std::vector<std::string> sources{"main.azr", "main.py", "main.cpp"};
    for (std::size_t index = 0; index < langs.size(); ++index) {
        const std::string reference = lines.at(index);
        CAPTURE(reference);
        CHECK(reference.starts_with("invalid "));
        CHECK(reference.find("/tasks/green-ref-fails/ref/" + sources[index] +
                             ": the reference fails hidden cases: ") != std::string::npos);
        CHECK((index != 0 || reference.ends_with(": zero (stdout differs)")));
        const std::string base = lines.at(langs.size() + index);
        CAPTURE(base);
        CHECK(base.starts_with("invalid "));
        CHECK(base.find("/tasks/sum-base-passes") != std::string::npos);
        CHECK(base.find(": the base " + langs[index] +
                        " program already passes every hidden case") != std::string::npos);
    }
    CHECK_FALSE(fs::exists(scratch.directory() / "build"));
}

TEST_CASE("validate passes an empty corpus and fails it below --min-tasks") {
    const Scratch scratch;
    const fs::path corpus = scratch.directory() / "empty";
    fs::create_directories(corpus / "projects");
    fs::create_directories(corpus / "tasks");
    const Outcome empty = validate(scratch, corpus);
    CHECK(empty.out == "0 projects, 0 tasks, 0 chains valid\n");
    CHECK(empty.code == 0);
    const Outcome too_few = validate(scratch, corpus, 1);
    CHECK(too_few.out ==
          "invalid " + azri::ai::display_path(corpus / "tasks") +
              ": 0 valid tasks, fewer than --min-tasks 1\n");
    CHECK(too_few.code == 1);
    const Outcome missing = validate(scratch, scratch.directory() / "absent");
    CHECK(missing.out.starts_with("invalid "));
    CHECK(missing.code == 1);
}

TEST_CASE("load_chains reads the valid fixture chain and a missing chains directory is zero chains") {
    const Scratch scratch;
    const fs::path root = chain_corpus(scratch, "loaded", {"sum-chain"});
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(root, &errors);
    REQUIRE(corpus.has_value());
    REQUIRE(errors.empty());
    const std::vector<azri::ai::Chain> chains = azri::ai::load_chains(root, *corpus, &errors);
    CHECK(errors.empty());
    REQUIRE(chains.size() == 1);
    const azri::ai::Chain& chain = chains.front();
    CHECK(chain.id == "sum-chain");
    CHECK(chain.project == "sum");
    REQUIRE(chain.steps.size() == 3);
    CHECK(chain.steps[0].task.id == "sum-chain-1");
    CHECK(chain.steps[1].task.id == "sum-chain-2");
    CHECK(chain.steps[2].task.id == "sum-chain-3");
    CHECK(chain.steps[0].task.visible.size() == 1);
    CHECK(chain.steps[0].task.hidden.size() == 9);
    CHECK(chain.steps[1].task.hidden.size() == 12);
    CHECK(chain.steps[2].task.hidden.size() == 14);
    // carried_1 is the project's cases.json, carried_k the hidden cases of step k-1.
    CHECK(chain.steps[0].carried.size() == 6);
    CHECK(chain.steps[1].carried.size() == 9);
    CHECK(chain.steps[2].carried.size() == 12);
    CHECK(chain.steps[0].retire.empty());
    CHECK(chain.steps[1].retire.empty());
    CHECK(chain.steps[2].retire == std::vector<std::string>{"count-none"});
    for (const azri::ai::ChainStep& step : chain.steps) {
        for (const Lang lang : {Lang::azri, Lang::python, Lang::cpp}) {
            CHECK_FALSE(step.edits_for(lang).empty());
        }
    }
    // A step's edits apply to the state before it, never to the project program:
    // step 2 anchors on the `count` block that step 1 added.
    const std::optional<std::string> base =
        azri::ai::base_source(*corpus, chain.steps[0].task, Lang::python);
    REQUIRE(base.has_value());
    std::string error;
    CHECK_FALSE(azri::ai::apply_step(*base, chain.steps[1], Lang::python, &error).has_value());
    CHECK_FALSE(error.empty());
    const std::optional<std::string> state1 =
        azri::ai::apply_step(*base, chain.steps[0], Lang::python, &error);
    REQUIRE_MESSAGE(state1.has_value(), error);
    const std::optional<std::string> state2 =
        azri::ai::apply_step(*state1, chain.steps[1], Lang::python, &error);
    REQUIRE_MESSAGE(state2.has_value(), error);
    CHECK(state2->find("    if command == \"first\":\n") != std::string::npos);
    const std::optional<std::string> state3 =
        azri::ai::apply_step(*state2, chain.steps[2], Lang::python, &error);
    REQUIRE_MESSAGE(state3.has_value(), error);
    CHECK(state3->find("            print(\"none\")\n") != std::string::npos);

    // The fixture root has no chains directory: zero chains, no error.
    errors.clear();
    const std::optional<azri::ai::Corpus> plain = azri::ai::load_corpus(fixtures(), &errors);
    REQUIRE(plain.has_value());
    CHECK(azri::ai::load_chains(fixtures(), *plain, &errors).empty());
    CHECK(errors.empty());
}

TEST_CASE("load_chains reports each chain.json rule") {
    const Scratch scratch;
    const fs::path root = chain_corpus(scratch, "json", {});
    const struct {
        const char* name;
        const char* json;
    } chains[] = {
        {"not-object", "[]"},
        {"too-few", R"({"id": "too-few", "project": "sum", "steps": ["too-few-1", "too-few-2"]})"},
        {"too-many", R"({"id": "too-many", "project": "sum", "steps": ["too-many-1", "too-many-2", "too-many-3", "too-many-4", "too-many-5", "too-many-6", "too-many-7", "too-many-8", "too-many-9", "too-many-10", "too-many-11", "too-many-12", "too-many-13"]})"},
        {"unknown-key", R"({"id": "unknown-key", "project": "sum", "extra": 1, "steps": []})"},
        {"wrong-id", R"({"id": "other", "project": "sum", "steps": []})"},
    };
    for (const auto& chain : chains) {
        fs::create_directories(root / "chains" / chain.name);
        REQUIRE(azri::ai::write_file(root / "chains" / chain.name / "chain.json", chain.json));
    }
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(root, &errors);
    REQUIRE(corpus.has_value());
    CHECK(azri::ai::load_chains(root, *corpus, &errors).empty());
    const fs::path dir = root / "chains";
    const std::vector<std::string> expected{
        azri::ai::display_path(dir / "not-object/chain.json") + ": chain.json must be an object",
        azri::ai::display_path(dir / "too-few/chain.json") + ": steps has 2 ids, not 3 to 12",
        azri::ai::display_path(dir / "too-many/chain.json") + ": steps has 13 ids, not 3 to 12",
        azri::ai::display_path(dir / "unknown-key/chain.json") + ": unknown key 'extra'",
        azri::ai::display_path(dir / "wrong-id/chain.json") +
            ": id must be the directory name 'wrong-id'",
    };
    CHECK(errors == expected);
}

TEST_CASE("validate reports each chain gate failure, the same on one worker and on four") {
    const Scratch scratch;
    const fs::path corpus = chain_corpus(
        scratch, "gates",
        {"bad-carried", "bad-chain-json", "bad-states", "bad-step-order", "sum-chain"});
    const fs::path chains = corpus / "chains";
    // Gates 7 and 8 first, in chain order and step order; then gate 9 per chain and
    // language (azri, python, cpp), each unit's steps in order. sum-chain is valid.
    std::string expected;
    expected += invalid_line(chains / "bad-carried/bad-carried-2/retire.json",
                             "'no-such-case' is not a case of the carried set");
    expected += invalid_line(chains / "bad-carried/bad-carried-3/hidden.json",
                             "carried case 'count-none' differs from the carried case and is "
                             "not listed in retire.json");
    expected += invalid_line(chains / "bad-chain-json/chain.json",
                             "project must name an existing valid project");
    expected += invalid_line(chains / "bad-step-order/chain.json",
                             "step 2 must be 'bad-step-order-2'");
    const std::vector<std::pair<std::string, std::string>> languages{
        {"azri", "main.azr"}, {"python", "main.py"}, {"cpp", "main.cpp"}};
    for (const auto& [lang, source] : languages) {
        expected += invalid_line(chains / "bad-states/bad-states-2",
                                 "the step is a no-op: the " + lang +
                                     " state before it already passes every hidden case");
        expected += invalid_line(chains / "bad-states/bad-states-3/ref" / (source + ".edits"),
                                 "the reference fails hidden cases: div-ok (exit 1, want 0)");
    }
    const Outcome one = validate(scratch, corpus, 0, 1);
    const Outcome four = validate(scratch, corpus, 0, 4);
    CHECK(one.out == expected);
    CHECK(one.code == 1);
    CHECK(four.out == one.out);
    CHECK(four.code == one.code);
    CHECK_FALSE(fs::exists(scratch.directory() / "build"));
}

namespace {

// The edits file of step `k` of the chain sum-chain in the language of `source`.
fs::path step_edits(const fs::path& root, std::size_t k, const std::string& source) {
    return root / "chains/sum-chain" / ("sum-chain-" + std::to_string(k)) / "ref" /
           (source + ".edits");
}

// state_1.. of the only chain of `root` in `lang`, up to the first step whose edit
// blocks do not apply (then `error` is the reason).
std::vector<std::string> chain_states(const fs::path& root, Lang lang, std::string& error) {
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(root, &errors);
    REQUIRE(corpus.has_value());
    const std::vector<azri::ai::Chain> chains = azri::ai::load_chains(root, *corpus, &errors);
    REQUIRE(chains.size() == 1);
    std::optional<std::string> state =
        azri::ai::base_source(*corpus, chains.front().steps.front().task, lang);
    REQUIRE(state.has_value());
    std::vector<std::string> states;
    for (const azri::ai::ChainStep& step : chains.front().steps) {
        state = azri::ai::apply_step(*state, step, lang, &error);
        if (!state) {
            break;
        }
        states.push_back(*state);
    }
    return states;
}

const std::vector<std::pair<Lang, std::string>> chain_languages{
    {Lang::azri, "main.azr"}, {Lang::python, "main.py"}, {Lang::cpp, "main.cpp"}};

}  // namespace

TEST_CASE("validate ends a chain at the step whose edits do not apply") {
    const Scratch scratch;
    const fs::path corpus = chain_corpus(scratch, "apply", {"sum-chain"});
    std::string expected;
    for (const auto& [lang, source] : chain_languages) {
        REQUIRE(azri::ai::write_file(step_edits(corpus, 2, source),
                                     "<<<<<<< FIND\nno such text\n=======\nx\n>>>>>>> REPLACE\n"));
        std::string reason;
        CHECK(chain_states(corpus, lang, reason).size() == 1);
        expected += invalid_line(step_edits(corpus, 2, source), reason);
    }
    const Outcome outcome = validate(scratch, corpus);
    CHECK(outcome.out == expected);
    CHECK(outcome.code == 1);
}

TEST_CASE("validate reports a state that does not build at every step it reaches") {
    const Scratch scratch;
    const fs::path corpus = chain_corpus(scratch, "broken", {"sum-chain"});
    for (const auto& [lang, source] : chain_languages) {
        const fs::path path = step_edits(corpus, 1, source);
        std::string text = azri::ai::read_corpus_text(path).value_or("");
        const std::size_t end = text.rfind(">>>>>>> REPLACE");
        REQUIRE(end != std::string::npos);
        text.insert(end, "@@ not code @@\n");
        REQUIRE(azri::ai::write_file(path, text));
    }
    const Outcome outcome = validate(scratch, corpus);
    CHECK(outcome.code == 1);
    // Per language, steps 1-3 in order: the edits still apply, no state builds, and
    // no step has a no-op line because no state before it built.
    const std::vector<std::string> lines = lines_of(outcome.out);
    REQUIRE(lines.size() == 9);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const std::string prefix =
            invalid_line(step_edits(corpus, index % 3 + 1, chain_languages[index / 3].second),
                         "the reference does not build: ");
        CAPTURE(lines[index]);
        CHECK(lines[index].starts_with(prefix.substr(0, prefix.size() - 1)));
    }
}

TEST_CASE("validate reports a state over the AZRI line limit against the step's edits path") {
    const Scratch scratch;
    const fs::path corpus = chain_corpus(scratch, "lines", {"sum-chain"});
    std::string reason;
    const std::vector<std::string> states = chain_states(corpus, Lang::azri, reason);
    REQUIRE(states.size() == 3);
    std::string expected;
    for (std::size_t k = 1; k <= states.size(); ++k) {
        expected += invalid_line(step_edits(corpus, k, "main.azr"),
                                 "state_" + std::to_string(k) + " main.azr has " +
                                     std::to_string(azri::ai::count_lines(states[k - 1])) +
                                     " lines, more than 1");
    }
    const Outcome limited = validate(scratch, corpus, 0, 0, azri::ai::ValidatePart::all, 1);
    CHECK(limited.out == expected);
    CHECK(limited.code == 1);
}

TEST_CASE("validate --part runs the gates of its part and prints its own success line") {
    using azri::ai::ValidatePart;
    const Scratch scratch;
    // One task and the chain: `tasks` does not check the chain, `chains` does not
    // count the task.
    const fs::path corpus = chain_corpus(scratch, "parts", {"sum-chain"});
    fs::copy(fixtures() / "tasks/sum-count", corpus / "tasks/sum-count", fs::copy_options::recursive);
    const Outcome tasks = validate(scratch, corpus, 0, 0, ValidatePart::tasks);
    CHECK(tasks.out == "1 projects, 1 tasks valid\n");
    CHECK(tasks.code == 0);
    // --min-tasks belongs to the tasks part only.
    const Outcome chains = validate(scratch, corpus, 5, 0, ValidatePart::chains);
    CHECK(chains.out == "1 projects, 1 chains valid\n");
    CHECK(chains.code == 0);

    // A broken chain is not the tasks part's business, and is the chains part's only.
    const fs::path broken = chain_corpus(scratch, "parts-bad", {"bad-chain-json"});
    fs::copy(fixtures() / "tasks/sum-count", broken / "tasks/sum-count", fs::copy_options::recursive);
    CHECK(validate(scratch, broken, 0, 0, ValidatePart::tasks).out == "1 projects, 1 tasks valid\n");
    const Outcome bad = validate(scratch, broken, 0, 0, ValidatePart::chains);
    CHECK(bad.out == invalid_line(broken / "chains/bad-chain-json/chain.json",
                                  "project must name an existing valid project"));
    CHECK(bad.code == 1);
}

TEST_CASE("parse_validate_part accepts tasks and chains only") {
    CHECK(azri::ai::parse_validate_part("tasks") == azri::ai::ValidatePart::tasks);
    CHECK(azri::ai::parse_validate_part("chains") == azri::ai::ValidatePart::chains);
    for (const char* other : {"", "all", "task", "Tasks", "tasks,chains", "everything"}) {
        CHECK_FALSE(azri::ai::parse_validate_part(other).has_value());
    }
}

namespace {

using azri::ai::ValidatePart;
using azri::ai::ValidateShard;

// Shard `index` of `count` of the tasks part over `root`.
Outcome run_shard(const Scratch& scratch, const fs::path& root, std::size_t index,
                  std::size_t count, ValidatePart part = ValidatePart::tasks,
                  std::size_t min_tasks = 0) {
    return validate(scratch, root, min_tasks, 0, part, azri::ai::max_azri_state_lines,
                    ValidateShard{index, count});
}

// The lines of `part` occur in `full` in the same relative order.
bool in_order(const std::vector<std::string>& part, const std::vector<std::string>& full) {
    auto next = full.begin();
    for (const std::string& line : part) {
        next = std::find(next, full.end(), line);
        if (next == full.end()) {
            return false;
        }
        ++next;
    }
    return true;
}

// The shards 1/count .. count/count over `root`, a corpus the full tasks part
// reports on: their lines (the `shard K/N:` success lines aside) are the full part's
// lines each exactly once, and every shard keeps the full order. Returns the shard
// outputs, index 1 first, so a caller checks facts without running a shard again.
std::vector<Outcome> check_shards(const Scratch& scratch, const fs::path& root,
                                  std::size_t count) {
    const std::vector<std::string> full =
        lines_of(validate(scratch, root, 0, 0, ValidatePart::tasks).out);
    std::vector<std::string> united;
    std::vector<Outcome> outcomes;
    for (std::size_t index = 1; index <= count; ++index) {
        outcomes.push_back(run_shard(scratch, root, index, count));
        const Outcome& shard = outcomes.back();
        std::vector<std::string> lines;
        for (const std::string& line : lines_of(shard.out)) {
            if (!line.starts_with("shard ")) {
                lines.push_back(line);
            }
        }
        CAPTURE(index);
        CHECK(in_order(lines, full));
        CHECK(shard.code == (lines.empty() ? 0 : 1));
        united.insert(united.end(), lines.begin(), lines.end());
    }
    std::vector<std::string> sorted = full;
    std::sort(sorted.begin(), sorted.end());
    std::sort(united.begin(), united.end());
    CHECK(united == sorted);  // the same lines, so each exactly once
    return outcomes;
}

}  // namespace

// Three shards over the fixtures (one full run and three shard runs). Two shards stay
// covered by the concurrent run over the small corpus below.
TEST_CASE("validate --shard: the shards print the full tasks part's lines once each, in order") {
    const Scratch scratch;
    const std::vector<Outcome> shards = check_shards(scratch, fixtures(), 3);
    REQUIRE(shards.size() == 3);
    // Shard 3 of 3 owns sum-base-passes but not the project sum: it builds the base
    // it needs and reports the three base lines. Shard 2 owns only green-reverse.
    const Outcome& third = shards[2];
    CHECK(lines_of(third.out).size() == 3);
    CHECK(third.out.find("/tasks/sum-base-passes") != std::string::npos);
    const Outcome& second = shards[1];
    CHECK(second.out == "shard 2/3: 0 projects, 1 tasks valid\n");
    CHECK(second.code == 0);
    CHECK_FALSE(fs::exists(scratch.directory() / "build"));
}

TEST_CASE("--shard K/N: every invalid form is a usage error") {
    for (const char* text : {"", "2", "2/", "/3", "a/3", "2/b", "2/3/4", "0/3", "1/0", "4/3", "1/9",
                             "9/9", "-1/3", "+1/3", " 1/3", "1/3 ", "1.5/3", "1\\3", "1/-3"}) {
        CAPTURE(text);
        CHECK_FALSE(azri::ai::parse_validate_shard(text).has_value());
    }
    const std::optional<ValidateShard> last = azri::ai::parse_validate_shard("8/8");
    REQUIRE(last.has_value());
    CHECK((last->index == 8 && last->count == 8));
    // Only with --part tasks, and never with --min-tasks (even `--min-tasks 0`).
    ValidateShard shard;
    CHECK_FALSE(azri::ai::parse_shard_option("2/3", ValidatePart::tasks, false, shard).has_value());
    CHECK(shard.index == 2);
    for (const std::optional<ValidatePart> part :
         {std::optional<ValidatePart>(), std::optional<ValidatePart>(ValidatePart::chains)}) {
        CHECK(azri::ai::parse_shard_option("2/3", part, false, shard).has_value());
    }
    CHECK(azri::ai::parse_shard_option("2/3", ValidatePart::tasks, true, shard).has_value());
    CHECK(azri::ai::parse_shard_option("4/3", ValidatePart::tasks, false, shard).has_value());
    // validate_command refuses the same combinations with exit 2 and runs nothing.
    const Scratch scratch;
    for (const ValidatePart part : {ValidatePart::all, ValidatePart::chains}) {
        const Outcome refused = run_shard(scratch, fixtures(), 1, 2, part);
        CHECK(refused.code == 2);
        CHECK(refused.out.starts_with("--shard needs --part tasks"));
    }
    CHECK(run_shard(scratch, fixtures(), 1, 2, ValidatePart::tasks, 1).code == 2);
}

TEST_CASE("validate runs of different parts and shards use their own scratch directories") {
    azri::ai::ValidateOptions options;
    options.scratch = "s";
    std::set<fs::path> directories;
    for (const ValidatePart part : {ValidatePart::all, ValidatePart::tasks, ValidatePart::chains}) {
        options.part = part;
        directories.insert(azri::ai::validate_scratch(options));
    }
    options.part = ValidatePart::tasks;
    for (const ValidateShard shard : {ValidateShard{1, 3}, ValidateShard{2, 3}, ValidateShard{1, 2}}) {
        options.shard = shard;
        directories.insert(azri::ai::validate_scratch(options));
    }
    CHECK(directories.size() == 6);
    for (const fs::path& directory : directories) {
        CHECK(directory.parent_path() == fs::path("s"));
    }
    CHECK(azri::ai::validate_scratch(options) == fs::path("s") / "tasks-1-of-2");

    // A run never touches another's directory: a file in the chains directory
    // survives a tasks run, and four runs at once over one root all succeed.
    const Scratch scratch;
    const fs::path corpus = chain_corpus(scratch, "scratch-parts", {"sum-chain"});
    fs::copy(fixtures() / "tasks/sum-count", corpus / "tasks/sum-count", fs::copy_options::recursive);
    const fs::path other = scratch.directory() / "build" / "chains";
    fs::create_directories(other);
    REQUIRE(azri::ai::write_file(other / "marker", "x"));
    CHECK(validate(scratch, corpus, 0, 0, ValidatePart::tasks).out == "1 projects, 1 tasks valid\n");
    CHECK(fs::exists(other / "marker"));
    CHECK_FALSE(fs::exists(scratch.directory() / "build" / "tasks"));
    fs::remove_all(other);
    std::vector<Outcome> outcomes(4);
    {
        std::vector<std::jthread> runs;
        runs.emplace_back([&] { outcomes[0] = validate(scratch, corpus, 0, 0, ValidatePart::tasks); });
        runs.emplace_back([&] { outcomes[1] = validate(scratch, corpus, 0, 0, ValidatePart::chains); });
        runs.emplace_back([&] { outcomes[2] = run_shard(scratch, corpus, 1, 2); });
        runs.emplace_back([&] { outcomes[3] = run_shard(scratch, corpus, 2, 2); });
    }
    CHECK(outcomes[0].out == "1 projects, 1 tasks valid\n");
    CHECK(outcomes[1].out == "1 projects, 1 chains valid\n");
    CHECK(outcomes[2].out == "shard 1/2: 1 projects, 1 tasks valid\n");
    CHECK(outcomes[3].out == "shard 2/2: 0 projects, 0 tasks valid\n");
    for (const Outcome& outcome : outcomes) {
        CHECK(outcome.code == 0);
    }
    CHECK_FALSE(fs::exists(scratch.directory() / "build"));
}

// ---- B1: directory-form programs (tests/ai_fixtures/multifile) ----

namespace {

fs::path multifile() {
    return fixtures() / "multifile";
}

// A scratch corpus under `folder`: the project split of the multifile fixtures, and
// its task split-count when `with_task`; no chains.
fs::path split_corpus(const Scratch& scratch, const std::string& folder, bool with_task) {
    const fs::path corpus = scratch.directory() / folder;
    fs::create_directories(corpus / "tasks");
    fs::copy(multifile() / "projects", corpus / "projects", fs::copy_options::recursive);
    if (with_task) {
        fs::copy(multifile() / "tasks/split-count", corpus / "tasks/split-count",
                 fs::copy_options::recursive);
    }
    return corpus;
}

}  // namespace

TEST_CASE("multifile validate passes a directory-form project, task and chain in gates 1-9") {
    const Scratch scratch;
    const Outcome outcome = validate(scratch, multifile());
    CHECK(outcome.out == "1 projects, 1 tasks, 1 chains valid\n");
    CHECK(outcome.code == 0);
    CHECK_FALSE(fs::exists(scratch.directory() / "build"));
}

TEST_CASE("multifile states apply a step's .new and .edits files in name order") {
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(multifile(), &errors);
    REQUIRE(corpus.has_value());
    CHECK(errors.empty());
    const azri::ai::Project& split = corpus->projects.at(0);
    CHECK(split.form(Lang::azri) == azri::ai::ProgramForm::one_file);
    CHECK(split.form(Lang::python) == azri::ai::ProgramForm::directory);
    CHECK(split.form(Lang::cpp) == azri::ai::ProgramForm::directory);
    const std::vector<azri::ai::Chain> chains = azri::ai::load_chains(multifile(), *corpus, &errors);
    REQUIRE(chains.size() == 1);
    CHECK(errors.empty());
    std::string error;
    const std::optional<azri::ai::Program> state = azri::ai::chain_program(chains[0], Lang::cpp, 2, &error);
    REQUIRE_MESSAGE(state.has_value(), error);
    std::vector<std::string> names;
    for (const auto& [name, text] : state->files) {
        names.push_back(name);
    }
    CHECK(names == std::vector<std::string>{"arith.cpp", "arith.hpp", "count.cpp", "count.hpp", "main.cpp"});
    CHECK(state->files.at("arith.hpp").find("first_word") != std::string::npos);
}

TEST_CASE("multifile validate prints both forms, a missing entry and a foreign file") {
    const Scratch scratch;
    const fs::path projects = scratch.directory() / "forms/projects";
    fs::create_directories(scratch.directory() / "forms/tasks");
    fs::create_directories(projects);
    for (const char* name : {"both", "entry", "foreign"}) {
        fs::copy(multifile() / "projects/split", projects / name, fs::copy_options::recursive);
    }
    REQUIRE(azri::ai::write_file(projects / "both/main.py", "print(1)\n"));
    fs::remove(projects / "entry/cpp/main.cpp");
    REQUIRE(azri::ai::write_file(projects / "foreign/python/notes.txt", "x\n"));
    const Outcome outcome = validate(scratch, projects.parent_path(), 0, 0, ValidatePart::tasks);
    CHECK(outcome.out ==
          invalid_line(projects / "both/python", "both forms present (python/ and main.py)") +
              invalid_line(projects / "entry/cpp/main.cpp", "missing") +
              invalid_line(projects / "foreign/python/notes.txt", "not a python program file (.py)"));
    CHECK(outcome.code == 1);
}

TEST_CASE("multifile validate prints a .new file that exists and an .edits file for a missing file") {
    const Scratch scratch;
    const fs::path ref = split_corpus(scratch, "changes", true) / "tasks/split-count/ref";
    REQUIRE(azri::ai::write_file(ref / "python/arith.py.new", "VALUE = 1\n"));
    REQUIRE(azri::ai::write_file(ref / "cpp/gone.cpp.edits",
                                 "<<<<<<< FIND\nx\n=======\ny\n>>>>>>> REPLACE\n"));
    const Outcome outcome = validate(scratch, ref.parent_path().parent_path().parent_path(), 0, 0,
                                     ValidatePart::tasks);
    CHECK(outcome.out == invalid_line(ref / "python/arith.py.new", "arith.py already exists") +
                             invalid_line(ref / "cpp/gone.cpp.edits", "gone.cpp does not exist"));
    CHECK(outcome.code == 1);
}

TEST_CASE("multifile validate bounds a directory-form program at 12000 lines over all files") {
    const Scratch scratch;
    const fs::path python = split_corpus(scratch, "big", false) / "projects/split/python";
    std::string big;
    for (int line = 0; line < 12000; ++line) {
        big += "VALUE = 0\n";
    }
    REQUIRE(azri::ai::write_file(python / "big.py", big));
    std::size_t lines = 0;
    for (const char* file : {"arith.py", "big.py", "main.py"}) {
        lines += azri::ai::count_lines(azri::ai::read_corpus_text(python / file).value_or(""));
    }
    const Outcome outcome =
        validate(scratch, scratch.directory() / "big", 0, 0, ValidatePart::tasks);
    CHECK(outcome.out == invalid_line(python, "has " + std::to_string(lines) +
                                                  " lines, not between 1 and 12000"));
    CHECK(outcome.code == 1);
}

// Two small .azr files and a lowered limit, so no multi-module AZRI program has to
// build (before M1-2 `azri check main.azr` may or may not accept the directory): only
// the two size lines are asserted.
TEST_CASE("multifile validate names each .azr file over max_azri_lines") {
    const Scratch scratch;
    const fs::path project = split_corpus(scratch, "azr", false) / "projects/split";
    fs::create_directories(project / "azri");
    fs::rename(project / "main.azr", project / "azri/main.azr");
    REQUIRE(azri::ai::write_file(project / "azri/helper.azr", "module Helper\n\n// small\n"));
    const std::size_t main_lines =
        azri::ai::count_lines(azri::ai::read_corpus_text(project / "azri/main.azr").value_or(""));
    const Outcome outcome =
        validate(scratch, scratch.directory() / "azr", 0, 0, ValidatePart::tasks, 2);
    CHECK(outcome.code == 1);
    CHECK(outcome.out.find(invalid_line(project / "azri/helper.azr", "has 3 lines, more than 2")) !=
          std::string::npos);
    CHECK(outcome.out.find(invalid_line(project / "azri/main.azr",
                                        "has " + std::to_string(main_lines) +
                                            " lines, more than 2")) != std::string::npos);
}

// ---- languages.json: split of tests/ai_fixtures/multifile as a python-and-cpp project ----

TEST_CASE("multifile languages.json: validate and run take only the listed languages") {
    const Scratch scratch;
    const fs::path root = scratch.directory() / "duo";
    fs::copy(multifile(), root, fs::copy_options::recursive);
    fs::remove(root / "projects/split/main.azr");
    REQUIRE(azri::ai::write_file(root / "projects/split/languages.json", "[\"python\", \"cpp\"]\n"));
    std::vector<fs::path> refs{root / "tasks/split-count/ref/main.azr.edits"};
    for (const char* step : {"split-chain-1", "split-chain-2", "split-chain-3"}) {
        refs.push_back(root / "chains/split-chain" / step / "ref/main.azr.edits");
    }
    std::string expected;  // a reference of an unlisted language: the task and each step
    for (const fs::path& ref : refs) {
        fs::remove(ref);
        expected += invalid_line(ref, "azri is not a language of the project 'split'");
    }
    CHECK(validate(scratch, root).out == "1 projects, 1 tasks, 1 chains valid\n");
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(root, &errors);
    REQUIRE(corpus.has_value());
    const std::vector<azri::ai::Chain> chains = azri::ai::load_chains(root, *corpus, &errors);
    const std::vector<azri::ai::Arm> arms{azri::ai::Arm::python, azri::ai::Arm::azri_text};
    for (const std::string& unit : std::vector<std::string>{"split-count", "split-chain"}) {
        const std::vector<azri::ai::Planned> planned = azri::ai::schedule({"m"}, arms, {unit}, 1);
        const azri::ai::LanguagePlan plan = azri::ai::plan_languages(
            planned, *corpus, unit == "split-chain" ? chains : std::vector<azri::ai::Chain>{});
        CHECK(plan.skipped == std::vector<std::string>{"skip m/azri-text/" + unit +
                                                       ": project split has no azri program"});
        REQUIRE(plan.kept.size() == 1);
        const std::size_t python = planned[0].arm == azri::ai::Arm::python ? 0 : 1;
        CHECK(plan.kept[0].key == "m/python/" + unit);
        CHECK(plan.kept[0].order == planned[python].order);  // the schedule order is kept
    }
    for (const fs::path& ref : refs) {
        REQUIRE(azri::ai::write_file(ref, "x\n"));
    }
    CHECK(validate(scratch, root).out == expected);
}

TEST_CASE("multifile languages.json: a missing, an unlisted or a malformed language fails closed") {
    const Scratch scratch;
    const fs::path projects = scratch.directory() / "bad/projects";
    fs::create_directories(projects);
    fs::create_directories(scratch.directory() / "bad/tasks");
    const std::vector<std::pair<std::string, std::string>> listed{
        {"listed", "[\"python\", \"cpp\"]"}, {"malformed", "[\"cpp\", \"python\"]"},
        {"unlisted", "[\"python\"]"}};
    for (const auto& [name, json] : listed) {
        fs::copy(multifile() / "projects/split", projects / name, fs::copy_options::recursive);
        REQUIRE(azri::ai::write_file(projects / name / "languages.json", json));
    }
    fs::remove(projects / "listed/main.azr");
    fs::remove_all(projects / "listed/cpp");
    const std::string shape = "must be a non-empty array of distinct names from \"azri\", "
                              "\"python\", \"cpp\", in that order";
    CHECK(validate(scratch, projects.parent_path(), 0, 0, ValidatePart::tasks).out ==
          invalid_line(projects / "listed/main.cpp", "missing") +
              invalid_line(projects / "malformed/languages.json", shape) +
              invalid_line(projects / "unlisted/main.azr", "azri is not listed in languages.json") +
              invalid_line(projects / "unlisted/cpp", "cpp is not listed in languages.json"));
    std::array<bool, 3> langs{};
    for (const char* text : {"", "{}", "[]", "[\"go\"]", "[1]", "[\"cpp\", \"cpp\"]"}) {
        CHECK_MESSAGE(azri::ai::parse_languages(text, langs).has_value(), text);
    }
    CHECK_FALSE(azri::ai::parse_languages("[\"azri\", \"cpp\"]", langs).has_value());
    CHECK(langs == std::array<bool, 3>{true, false, true});
}

TEST_CASE("read_changes ignores a 0-byte entry of ref/<lang>/ and applies only the real one") {
    const Scratch scratch;
    const fs::path ref = scratch.directory() / "ref";
    fs::create_directories(ref / "python");
    REQUIRE(azri::ai::write_file(ref / "python/a.py.edits",
                                 "<<<<<<< FIND\nold\n=======\nnew\n>>>>>>> REPLACE\n"));
    REQUIRE(azri::ai::write_file(ref / "python/b.py.edits", ""));
    REQUIRE(azri::ai::write_file(ref / "python/notes.txt", ""));
    std::vector<std::string> errors;
    const auto changes = azri::ai::read_changes(ref, Lang::python, errors);
    REQUIRE(changes.has_value());
    CHECK(errors.empty());
    REQUIRE(changes->size() == 1);
    CHECK(changes->front().file == "a.py");
    azri::ai::ProgramFiles files{{"a.py", "old\n"}, {"b.py", "keep\n"}};
    CHECK_FALSE(azri::ai::apply_changes(files, *changes).has_value());
    CHECK(files.at("a.py") == "new\n");
    CHECK(files.at("b.py") == "keep\n");
    REQUIRE(azri::ai::write_file(ref / "python/b.py.edits", "\n"));
    const auto blockless = azri::ai::read_changes(ref, Lang::python, errors);
    REQUIRE(blockless.has_value());
    azri::ai::ProgramFiles fresh{{"a.py", "old\n"}, {"b.py", "keep\n"}};
    const auto failure = azri::ai::apply_changes(fresh, *blockless);
    REQUIRE(failure.has_value());
    CHECK(failure->reason == "no edit block");
}
