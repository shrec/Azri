// Tests of the call-rule arms of the AI benchmark (bench/ai/call_rule.hpp;
// Docs/specs/2026-12-09-azri-regularity.md, section 4): azri-named-all and
// azri-optional-names are opt-in arms with a variant reference and AZRI_CALL_RULE in the
// environment of every child of their runs; azri-named-all converts the starting code with
// the AZ-E0107 fixes first. The fake-claude runs of the same arms are the ctest entries
// azri_ai_run_fake_call_rule_* (bench/ai/fake_claude/run_fake_call_rule.cmake).

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest.h>

#include "ai/call_rule.hpp"
#include "ai/chains.hpp"
#include "ai/driver.hpp"
#include "ai/edits.hpp"
#include "ai/files.hpp"
#include "ai/process.hpp"
#include "ai/report.hpp"
#include "ai/tasks.hpp"
#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/typecheck.hpp"
#include "scratch_dir.hpp"

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using azri::ai::Arm;
using azri::ai::Environment;

constexpr std::array<Arm, 2> call_rule_arms{Arm::azri_named_all, Arm::azri_optional_names};

azri::ai::Task greenfield_task() {
    azri::ai::Task task;
    task.id = "green-x";
    task.kind = "greenfield";
    task.category = "greenfield";
    task.prompt = "Print the arguments in reverse order, one per line.";
    task.visible = {azri::ai::Case{"three", {"a", "b", "c"}, {}, "c\nb\na\n", 0}};
    return task;
}

// The canonical layout of `text` (reference 1.8), so a program written here is never rejected
// for its layout; unchanged when it does not parse.
std::string canonical(const std::string& text) {
    const azri::SourceFile source("main.azr", text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    return sink.has_errors() ? text : azri::format_file(source, tree);
}

// A module with the user function `add(a, b)` and an `entry main` that runs `statements`.
std::string program(const std::string& statements) {
    return canonical(
        "module Main\n\nfn add(a: Int64, b: Int64) -> Int64\neffects: none\n{\n"
        "    return a + b\n}\n\nentry main() -> ExitCode\neffects: none\n{\n" +
        statements + "\n    return ExitCode.Success\n}\n");
}

// A user call, a built-in function call and a string method call, each spelled one way.
enum class Spelling { positional, named, today };
std::string calls(Spelling spelling) {
    const bool user_named = spelling != Spelling::positional;
    const bool built_in_named = spelling == Spelling::named;
    return std::string("let total: Int64 = ") + (user_named ? "add(a: 1, b: 2)" : "add(1, 2)") +
           "\nlet x: Int64 = 1\nlet y: Int64 = 2\nlet sum: Option<Int64> = " +
           (built_in_named ? "checked_add(a: x, b: y)" : "checked_add(x, y)") +
           "\nlet text: String = \"hello world\"\nlet part: String = " +
           (built_in_named ? "text.slice(start: 0, end: 5)" : "text.slice(0, 5)");
}

struct Verdict {
    bool e0107 = false;
    bool error = false;
    std::string errors;  // the error diagnostics, for the failure message
};

// What the in-process check of `arm` says about `text`.
Verdict verdict(const std::string& text, Arm arm) {
    const azri::SourceFile source("main.azr", text);
    const azri::CheckResult checked = azri::check_source(source, azri::ai::arm_check_options(arm));
    Verdict out;
    for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
        if (diagnostic.code == "AZ-E0107") {
            out.e0107 = true;
        }
        if (diagnostic.severity == azri::Severity::error) {
            out.error = true;
            out.errors += diagnostic.code + ": " + diagnostic.message + "; ";
        }
    }
    return out;
}

}  // namespace

TEST_CASE("call-rule arms: name, parse, language, membership") {
    CHECK(azri::ai::arm_name(Arm::azri_named_all) == "azri-named-all");
    CHECK(azri::ai::arm_name(Arm::azri_optional_names) == "azri-optional-names");
    CHECK(azri::ai::parse_arm("azri-named-all") == Arm::azri_named_all);
    CHECK(azri::ai::parse_arm("azri-optional-names") == Arm::azri_optional_names);
    CHECK((azri::ai::known_arms.size() == 8U));
    CHECK((azri::ai::all_arms.size() == 4U));
    for (const Arm arm : call_rule_arms) {
        const std::string name(azri::ai::arm_name(arm));
        INFO(name);
        CHECK(azri::ai::arm_lang(arm) == azri::ai::Lang::azri);
        CHECK(azri::ai::is_azri_arm(arm));
        CHECK_FALSE(azri::ai::is_mcp_arm(arm));
        CHECK((std::find(azri::ai::known_arms.begin(), azri::ai::known_arms.end(), arm) !=
               azri::ai::known_arms.end()));
        CHECK((std::find(azri::ai::all_arms.begin(), azri::ai::all_arms.end(), arm) ==
               azri::ai::all_arms.end()));
    }
    // The schedule of `--arms azri-named-all` holds that arm and no other.
    const std::vector<azri::ai::Planned> runs =
        azri::ai::schedule({"m"}, {Arm::azri_named_all}, {"t1", "t2"}, 1);
    REQUIRE((runs.size() == 2));
    for (const azri::ai::Planned& run : runs) {
        const std::string expected = "m/azri-named-all/" + run.task;
        CHECK(run.arm == Arm::azri_named_all);
        CHECK(run.key == expected);
    }
}

TEST_CASE("call-rule arms: the rule, the environment and the check options of each arm") {
    CHECK(azri::ai::arm_call_rule(Arm::azri_named_all) == std::string_view("named-all"));
    CHECK(azri::ai::arm_call_rule(Arm::azri_optional_names) == std::string_view("optional-names"));
    for (const Arm arm : {Arm::python, Arm::cpp, Arm::azri_text, Arm::azri_mcp, Arm::azri_skel,
                          Arm::azri_compact}) {
        CHECK_FALSE(azri::ai::arm_call_rule(arm).has_value());
        CHECK(azri::ai::arm_environment(arm).empty());
        CHECK((azri::ai::arm_check_options(arm).call_rule == azri::CallRule::named_user));
    }
    const Environment named_all{{"AZRI_CALL_RULE", "named-all"}};
    const Environment optional_names{{"AZRI_CALL_RULE", "optional-names"}};
    CHECK((azri::ai::arm_environment(Arm::azri_named_all) == named_all));
    CHECK((azri::ai::arm_environment(Arm::azri_optional_names) == optional_names));
    CHECK((azri::ai::arm_check_options(Arm::azri_named_all).call_rule == azri::CallRule::named_all));
    CHECK((azri::ai::arm_check_options(Arm::azri_optional_names).call_rule ==
           azri::CallRule::optional_names));
    // Grading and building use a Toolchain that carries the arm's environment only.
    const azri::ai::Toolchain base = azri::ai::default_toolchain();
    CHECK(base.environment.empty());
    CHECK((azri::ai::run_toolchain(Arm::azri_named_all, base).environment == named_all));
    CHECK(azri::ai::run_toolchain(Arm::azri_compact, base).environment.empty());
    CHECK(base.environment.empty());
}

TEST_CASE("call-rule arms: the first message carries the variant reference, not the compact one") {
    azri::ai::RunSettings settings;
    settings.reference = "# AZRI full\nfull rules\n";
    settings.compact_reference = "# AZRI compact\ncompact rules\n";
    settings.named_all_reference = "# AZRI compact\nevery call names its arguments\n";
    settings.optional_names_reference = "# AZRI compact\na call may name its arguments\n";
    CHECK(azri::ai::reference_text(Arm::azri_text, settings) == settings.reference);
    CHECK(azri::ai::reference_text(Arm::azri_compact, settings) == settings.compact_reference);
    CHECK(azri::ai::reference_text(Arm::azri_named_all, settings) == settings.named_all_reference);
    CHECK(azri::ai::reference_text(Arm::azri_optional_names, settings) ==
          settings.optional_names_reference);
    for (const Arm arm : call_rule_arms) {
        const std::string arm_text(azri::ai::arm_name(arm));
        INFO(arm_text);
        const std::string& variant = azri::ai::reference_text(arm, settings);
        const std::string message =
            azri::ai::first_message(arm, greenfield_task(), "", variant);
        const std::string variant_part = "BEGIN REFERENCE\n" + variant + "END REFERENCE\n";
        const std::string compact_message = azri::ai::first_message(
            Arm::azri_compact, greenfield_task(), "", settings.compact_reference);
        CHECK((message.find(variant_part) != std::string::npos));
        CHECK((message.find(settings.compact_reference) == std::string::npos));
        CHECK((message.find(settings.reference) == std::string::npos));
        // Same message as azri-compact's but for the reference part, byte for byte.
        std::string expected = compact_message;
        const std::string compact_part =
            "BEGIN REFERENCE\n" + settings.compact_reference + "END REFERENCE\n";
        const std::size_t at = expected.find(compact_part);
        REQUIRE((at != std::string::npos));
        expected.replace(at, compact_part.size(), variant_part);
        CHECK((message == expected));
        // reference_bytes of the run record is the variant's size.
        CHECK((azri::ai::reference_text(arm, settings).size() == variant.size()));
    }
}

TEST_CASE("convert_to_named_calls: positional user and built-in calls become named") {
    const std::string positional = program(calls(Spelling::positional));
    const std::string named = program(calls(Spelling::named));
    // The starting point really breaks the rule, and the target really keeps it.
    REQUIRE(verdict(positional, Arm::azri_named_all).e0107);
    const Verdict target = verdict(named, Arm::azri_named_all);
    REQUIRE_MESSAGE(!target.error, target.errors);

    std::string error;
    const std::optional<std::string> converted =
        azri::ai::convert_to_named_calls(positional, "main.azr", error);
    REQUIRE_MESSAGE(converted.has_value(), error);
    const Verdict after = verdict(*converted, Arm::azri_named_all);
    CHECK_FALSE(after.e0107);
    CHECK_MESSAGE(!after.error, after.errors);
    CHECK((*converted == named));

    // Converting again returns the same text.
    const std::optional<std::string> again =
        azri::ai::convert_to_named_calls(*converted, "main.azr", error);
    REQUIRE(again.has_value());
    CHECK((*again == *converted));
}

TEST_CASE("convert_to_named_calls: a program that is already named is returned unchanged") {
    const std::string named = program(calls(Spelling::named));
    std::string error;
    const std::optional<std::string> converted =
        azri::ai::convert_to_named_calls(named, "main.azr", error);
    REQUIRE_MESSAGE(converted.has_value(), error);
    CHECK((*converted == named));
}

TEST_CASE("convert_to_named_calls: an AZ-E0107 without a fix fails the conversion, naming the file") {
    // `add(1)` has the wrong count: AZ-E0107 carries no fix when the counts differ.
    const std::string broken = program(calls(Spelling::positional) + "\nlet again: Int64 = add(1)");
    std::string error;
    const std::optional<std::string> converted =
        azri::ai::convert_to_named_calls(broken, "tasks/x/main.azr", error);
    CHECK_FALSE(converted.has_value());
    CHECK((error.find("tasks/x/main.azr") != std::string::npos));
    CHECK((error.find("AZ-E0107") != std::string::npos));
}

TEST_CASE("convert_start_program: only azri-named-all converts, in place and whole") {
    const azri_test::ScratchDir scratch("ai_call_rule_test");
    const fs::path file = scratch.path() / "main.azr";
    const std::string positional = program(calls(Spelling::positional));
    const std::string named = program(calls(Spelling::named));

    // Every other arm gets its starting code unchanged.
    for (const Arm arm : {Arm::azri_optional_names, Arm::azri_compact, Arm::azri_text}) {
        REQUIRE(azri::ai::write_file(file, positional));
        CHECK_FALSE(azri::ai::convert_start_program(arm, file).has_value());
        CHECK((azri::ai::read_file(file) == positional));
    }
    REQUIRE(azri::ai::write_file(file, positional));
    const std::optional<std::string> failure =
        azri::ai::convert_start_program(Arm::azri_named_all, file);
    CHECK_MESSAGE(!failure.has_value(), failure.value_or(""));
    CHECK((azri::ai::read_file(file) == named));

    // No file (a greenfield workspace): nothing to do.
    const fs::path none = scratch.path() / "none.azr";
    CHECK_FALSE(azri::ai::convert_start_program(Arm::azri_named_all, none).has_value());

    // A file that cannot be converted fails the run and is not left half converted.
    const std::string broken = program(calls(Spelling::positional) + "\nlet again: Int64 = add(1)");
    REQUIRE(azri::ai::write_file(file, broken));
    const std::optional<std::string> refused =
        azri::ai::convert_start_program(Arm::azri_named_all, file);
    REQUIRE(refused.has_value());
    CHECK((refused->find("main.azr") != std::string::npos));
    CHECK((azri::ai::read_file(file) == broken));
}

TEST_CASE("run_process sets the overrides in the child only and replaces a variable of the same name") {
    const Environment overrides{{"PATH", "r12-replaced"}, {"AZRI_R12_VARIABLE", "kept"}};
    const azri::ai::ProcessResult result = azri::ai::run_process(
        {CMAKE_COMMAND_PATH, "-E", "environment"}, {}, {}, 30s, overrides);
    REQUIRE(result.exit_code == 0);
    std::size_t path_entries = 0;
    std::string path_value;
    bool kept = false;
    std::size_t begin = 0;
    const std::string text = azri::ai::normalize_newlines(result.out);
    while (begin < text.size()) {
        const std::size_t end = std::min(text.find('\n', begin), text.size());
        const std::string line = text.substr(begin, end - begin);
        begin = end + 1;
        const std::size_t equals = line.find('=', 1);  // a name may start with '=' ("=C:")
        if (equals == std::string::npos) {
            continue;
        }
        std::string name = line.substr(0, equals);
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (name == "PATH") {
            ++path_entries;
            path_value = line.substr(equals + 1);
        }
        kept = kept || line == "AZRI_R12_VARIABLE=kept";
    }
    CHECK((path_entries == 1));
    CHECK(path_value == "r12-replaced");
    CHECK(kept);
    // The bench's own environment is never changed.
    CHECK((std::getenv("AZRI_R12_VARIABLE") == nullptr));
}

TEST_CASE("run_process refuses an environment variable it cannot pass") {
    for (const Environment& bad : {Environment{{"", "x"}}, Environment{{"A=B", "x"}}}) {
        const azri::ai::ProcessResult result =
            azri::ai::run_process({CMAKE_COMMAND_PATH, "-E", "true"}, {}, {}, 30s, bad);
        CHECK(result.exit_code == -1);
        CHECK_FALSE(result.timed_out);
        CHECK((result.err.find("environment variable") != std::string::npos));
    }
}

// The real `azri check` reads AZRI_CALL_RULE: today's rule accepts a program with a named user
// call and positional built-ins, named-all rejects it, optional-names accepts it again.
TEST_CASE("the environment of a child reaches azri check") {
    const azri_test::ScratchDir scratch("ai_call_rule_test");
    REQUIRE(azri::ai::write_file(scratch.path() / "main.azr", program(calls(Spelling::today))));
    const std::vector<std::string> argv{AZRI_EXE, "check", "main.azr"};
    const azri::ai::ProcessResult plain = azri::ai::run_process(argv, scratch.path(), {}, 30s);
    const std::string plain_output = plain.out + plain.err;
    CHECK_MESSAGE((plain.exit_code == 0), plain_output);
    for (const Arm arm : call_rule_arms) {
        const azri::ai::ProcessResult run =
            azri::ai::run_process(argv, scratch.path(), {}, 30s, azri::ai::arm_environment(arm));
        const std::string output = run.out + run.err;
        INFO(output);
        if (arm == Arm::azri_named_all) {
            CHECK((run.exit_code != 0));
            CHECK((output.find("AZ-E0107") != std::string::npos));
        } else {
            CHECK((run.exit_code == 0));
        }
    }
}

TEST_CASE("run refuses an AZRI_CALL_RULE inherited from the bench's own environment") {
    const bool inherited = std::getenv("AZRI_CALL_RULE") != nullptr;
    const std::optional<std::string> reason = azri::ai::inherited_call_rule_error();
    CHECK((reason.has_value() == inherited));
    if (reason) {
        CHECK((reason->find("AZRI_CALL_RULE") != std::string::npos));
    }
}

namespace {

// One run record line of `arm` on `task` that passes in round 1.
std::string record_line(Arm arm, const std::string& task) {
    azri::ai::RunRecord record;
    record.model = "claude-sonnet-5-5";
    record.key = record.model + "/" + std::string(azri::ai::arm_name(arm)) + "/" + task;
    record.label = "test";
    record.task = task;
    record.kind = "greenfield";
    record.category = "greenfield";
    record.arm = arm;
    record.seed = 1;
    record.order = 1;
    record.started = "2026-12-09T10:00:00Z";
    azri::ai::RoundRecord round;
    round.round = 1;
    round.usage.input = 10;
    round.usage.output = 5;
    round.usage.turns = 1;
    round.seconds = 1.0;
    round.build_ok = true;
    round.passed = 3;
    round.total = 3;
    record.rounds = {round};
    record.seconds = 2.0;
    return azri::ai::record_json(record) + "\n";
}

std::string report_of(const std::vector<Arm>& arms) {
    std::string text;
    for (const Arm arm : arms) {
        text += record_line(arm, "t1");
    }
    const azri::ai::ParsedRecords parsed = azri::ai::parse_records(text);
    REQUIRE(parsed.errors.empty());
    return azri::ai::render_report(parsed.records);
}

}  // namespace

TEST_CASE("report: the call-rule pairs show only when both arms have records") {
    const std::string named_pair = "| azri-named-all vs azri-compact |";
    const std::string optional_pair = "| azri-optional-names vs azri-compact |";
    const std::string both =
        report_of({Arm::azri_compact, Arm::azri_named_all, Arm::azri_optional_names});
    CHECK((both.find(named_pair) != std::string::npos));
    CHECK((both.find(optional_pair) != std::string::npos));
    CHECK((both.find("## Unusable records") == std::string::npos));

    const std::string named_only = report_of({Arm::azri_compact, Arm::azri_named_all});
    CHECK((named_only.find(named_pair) != std::string::npos));
    CHECK((named_only.find(optional_pair) == std::string::npos));

    // A variant without the control, and the control alone, add no pair.
    const std::string no_control = report_of({Arm::azri_named_all, Arm::azri_optional_names});
    CHECK((no_control.find("azri-named-all vs azri-compact") == std::string::npos));
    CHECK((no_control.find("azri-optional-names vs azri-compact") == std::string::npos));
    const std::string control_only = report_of({Arm::azri_compact});
    CHECK((control_only.find("azri-named-all vs azri-compact") == std::string::npos));
}

// ---- convert-calls (R1-3b): bench/ai/call_rule.hpp, fixture corpus tests/ai_fixtures/convert_calls ----

namespace {

using FileMap = std::map<std::string, std::string>;  // relative path -> bytes

fs::path convert_fixture() {
    return azri::ai::utf8_path(AZRI_SOURCE_DIR "/tests/ai_fixtures/convert_calls");
}

// The fixture corpus copied into `scratch`: the source tree itself is never converted.
fs::path copy_convert_corpus(const azri_test::ScratchDir& scratch) {
    const fs::path corpus = scratch.path() / "corpus";
    fs::copy(convert_fixture(), corpus, fs::copy_options::recursive);
    return corpus;
}

// Every file below `root` by its path relative to it.
FileMap snapshot(const fs::path& root) {
    FileMap files;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root)) {
        if (entry.is_regular_file()) {
            const std::optional<std::string> bytes = azri::ai::read_file(entry.path());
            files[azri::ai::display_path(fs::relative(entry.path(), root))] =
                bytes.value_or("<unreadable>");
        }
    }
    return files;
}

bool azri_text_file(const std::string& path) {
    return path.ends_with(".azr") || path.ends_with(".azr.edits");
}

// The AZRI states of the corpus at `root`, computed as `validate` does: every project program,
// every task reference (greenfield file, or brownfield edits applied to the project program) and
// every chain state_1..state_n (each the one before it with a step's edits applied).
std::vector<std::string> corpus_states(const fs::path& root) {
    std::vector<std::string> errors;
    const std::optional<azri::ai::Corpus> corpus = azri::ai::load_corpus(root, &errors);
    REQUIRE(corpus.has_value());
    const std::vector<azri::ai::Chain> chains = azri::ai::load_chains(root, *corpus, &errors);
    CHECK(errors.empty());
    std::vector<std::string> states;
    for (const azri::ai::Project& project : corpus->projects) {
        states.push_back(azri::ai::read_corpus_text(project.dir / "main.azr").value_or(""));
    }
    for (const azri::ai::Task& task : corpus->tasks) {
        std::string error;
        const std::optional<std::string> text =
            azri::ai::reference_source(*corpus, task, azri::ai::Lang::azri, &error);
        REQUIRE_MESSAGE(text.has_value(), error);
        states.push_back(*text);
    }
    for (const azri::ai::Chain& chain : chains) {
        std::string state =
            azri::ai::read_corpus_text(chain.project_dir / "main.azr").value_or("");
        for (const azri::ai::ChainStep& step : chain.steps) {
            std::string error;
            const std::optional<std::string> next =
                azri::ai::apply_step(state, step, azri::ai::Lang::azri, &error);
            REQUIRE_MESSAGE(next.has_value(), error);
            state = *next;
            states.push_back(state);
        }
    }
    return states;
}

// The text of a file of the corpus, with its LF line ends.
std::string corpus_file(const fs::path& corpus, const std::string& relative) {
    return azri::ai::read_corpus_text(corpus / azri::ai::utf8_path(relative)).value_or("");
}

}  // namespace

TEST_CASE("convert-calls --corpus: every state is named and canonical, the edits give them, py and cpp stay") {
    const azri_test::ScratchDir scratch("ai_call_rule_test");
    const fs::path corpus = copy_convert_corpus(scratch);
    const FileMap before = snapshot(corpus);
    const std::vector<std::string> originals = corpus_states(corpus);
    // The project, two tasks and the three states of the chain.
    REQUIRE((originals.size() == 6U));
    for (const std::string& original : originals) {
        CHECK(verdict(original, Arm::azri_named_all).e0107);
    }

    std::ostringstream out;
    const int code = azri::ai::convert_calls_corpus(corpus, out);
    CHECK_MESSAGE(code == 0, out.str());
    REQUIRE((code == 0));
    // One line per written file (the project, the greenfield reference, the brownfield edits
    // and the three step edits), then the count.
    CHECK((out.str().find("6 files converted\n") != std::string::npos));

    // Every state checks clean under named_all, and is what converting its original gives.
    const std::vector<std::string> converted = corpus_states(corpus);
    REQUIRE((converted.size() == originals.size()));
    for (std::size_t index = 0; index < originals.size(); ++index) {
        const Verdict after = verdict(converted[index], Arm::azri_named_all);
        CHECK_FALSE(after.e0107);
        CHECK_MESSAGE(!after.error, after.errors);
        std::string error;
        const std::optional<std::string> expected =
            azri::ai::convert_to_canonical_named_calls(originals[index], "state", error);
        REQUIRE_MESSAGE(expected.has_value(), error);
        CHECK((converted[index] == *expected));
    }

    // Only AZRI texts change; every other file (py, cpp, json, markdown) is byte-identical.
    const FileMap after = snapshot(corpus);
    REQUIRE((after.size() == before.size()));
    std::size_t changed = 0;
    for (const auto& [path, bytes] : before) {
        const auto found = after.find(path);
        REQUIRE((found != after.end()));
        if (azri_text_file(path)) {
            changed += found->second != bytes ? 1U : 0U;
        } else {
            CHECK((found->second == bytes));
        }
    }
    CHECK((changed == 6U));

    // The rewritten brownfield edits: one block, one context line on each side of the insertion.
    const std::string expected_edits =
        "<<<<<<< FIND\n"
        "    let part: String = text.slice(start: 0, end: 5)\n"
        "    return ExitCode.Success\n"
        "=======\n"
        "    let part: String = text.slice(start: 0, end: 5)\n"
        "    let wide_sum: Option<Int64> = checked_add(a: total, b: 10)\n"
        "    return ExitCode.Success\n"
        ">>>>>>> REPLACE\n";
    CHECK((corpus_file(corpus, "tasks/calc-more/ref/main.azr.edits") == expected_edits));

    // A second run finds nothing to do and writes nothing.
    std::ostringstream again;
    CHECK((azri::ai::convert_calls_corpus(corpus, again) == 0));
    CHECK((again.str() == "0 files converted\n"));
    CHECK((snapshot(corpus) == after));
}

TEST_CASE("convert-calls --corpus: a broken edits file writes nothing and exits 1") {
    const azri_test::ScratchDir scratch("ai_call_rule_test");
    const fs::path corpus = copy_convert_corpus(scratch);
    const fs::path broken = corpus / "tasks" / "calc-more" / "ref" / "main.azr.edits";
    REQUIRE(azri::ai::write_file(
        broken, "<<<<<<< FIND\n    this line is nowhere\n=======\n    x\n>>>>>>> REPLACE\n"));
    const FileMap before = snapshot(corpus);

    std::ostringstream out;
    CHECK((azri::ai::convert_calls_corpus(corpus, out) == 1));
    const std::string output = out.str();
    CHECK((output.find("failed ") != std::string::npos));
    CHECK((output.find("calc-more/ref/main.azr.edits") != std::string::npos));
    CHECK((output.find("files converted") == std::string::npos));
    CHECK((snapshot(corpus) == before));
}

TEST_CASE("convert-calls --corpus: a root that is not a corpus fails and names it") {
    const azri_test::ScratchDir scratch("ai_call_rule_test");
    std::ostringstream out;
    CHECK((azri::ai::convert_calls_corpus(scratch.path() / "nothing", out) == 1));
    CHECK((out.str().find("failed ") != std::string::npos));
    CHECK((out.str().find("nothing") != std::string::npos));
}

TEST_CASE("regenerate_edits: blocks with context, a unique FIND each, that apply in order") {
    const std::vector<std::pair<std::string, std::string>> pairs{
        {"a\nb\nc\nb\nd\ne\nf\n", "a\nb\nc\nb\nX\nd\ne\nf\nY\n"},  // two insertions
        {"1\n2\n3\n4\n5\n", "1\n3\n4\nfive\n"},                      // a deletion and a replacement
        {"a\nb\na\nb\na\nb\n", "a\nb\na\nb\nQ\na\nb\n"},             // repeated lines: the FIND grows
        {"x\ny\n", "z\n"},                                            // everything changes
        {"only\n", "only\n"},                                         // no change: an identity block
    };
    for (const std::pair<std::string, std::string>& pair : pairs) {
        const std::string& from = pair.first;
        const std::string& to = pair.second;
        std::string error;
        const std::optional<std::string> edits = azri::ai::regenerate_edits(from, to, error);
        INFO(pair.first);
        REQUIRE_MESSAGE(edits.has_value(), error);
        std::string reason;
        const std::optional<std::string> applied = azri::ai::apply_edits(from, *edits, &reason);
        CHECK_MESSAGE(applied.has_value(), reason);
        CHECK((applied == to));
        CHECK((edits->starts_with("<<<<<<< FIND\n")));
        CHECK((edits->ends_with(">>>>>>> REPLACE\n")));
    }
    // Blocks are separated by one empty line.
    std::string error;
    const std::optional<std::string> two =
        azri::ai::regenerate_edits("a\nb\nc\nb\nd\ne\nf\n", "a\nb\nc\nb\nX\nd\ne\nf\nY\n", error);
    REQUIRE(two.has_value());
    CHECK((two->find(">>>>>>> REPLACE\n\n<<<<<<< FIND\n") != std::string::npos));
    // A text without a final LF cannot be written as edit lines.
    const std::optional<std::string> refused = azri::ai::regenerate_edits("a", "b\n", error);
    CHECK_FALSE(refused.has_value());
    CHECK((error.find("LF") != std::string::npos));
}

TEST_CASE("convert-calls files: converted, unchanged, skipped and failed files") {
    const azri_test::ScratchDir scratch("ai_call_rule_test");
    const std::string positional = program(calls(Spelling::positional));
    const std::string named = program(calls(Spelling::named));
    const std::string subject_107 = "// expect: AZ-E0107\n" + positional;
    const std::string subject_108 = "// expect: AZ-E0108\n" + positional;
    const std::string broken = program(calls(Spelling::positional) + "\nlet again: Int64 = add(1)");
    const fs::path to_convert = scratch.path() / "convert.azr";
    const fs::path already = scratch.path() / "named.azr";
    const fs::path skipped_107 = scratch.path() / "subject_107.azr";
    const fs::path skipped_108 = scratch.path() / "subject_108.azr";
    const fs::path failing = scratch.path() / "broken.azr";
    REQUIRE(azri::ai::write_file(to_convert, positional));
    REQUIRE(azri::ai::write_file(already, named));
    REQUIRE(azri::ai::write_file(skipped_107, subject_107));
    REQUIRE(azri::ai::write_file(skipped_108, subject_108));
    REQUIRE(azri::ai::write_file(failing, broken));

    std::ostringstream out;
    CHECK((azri::ai::convert_calls_files({to_convert, already, skipped_107, skipped_108}, out) == 0));
    const std::string output = out.str();
    const auto listed = [](const char* word, const fs::path& file, const char* rest) {
        return std::string(word) + " " + azri::ai::display_path(file) + rest + "\n";
    };
    CHECK((output.find(listed("converted", to_convert, "")) != std::string::npos));
    CHECK((output.find(listed("unchanged", already, "")) != std::string::npos));
    CHECK((output.find(listed("skipped", skipped_107, ": call form is the subject")) !=
           std::string::npos));
    CHECK((output.find(listed("skipped", skipped_108, ": call form is the subject")) !=
           std::string::npos));

    // The converted file checks clean under named_all; the skipped ones are untouched.
    const std::string text = azri::ai::read_file(to_convert).value_or("");
    CHECK((text == named));
    const Verdict after = verdict(text, Arm::azri_named_all);
    CHECK_FALSE(after.e0107);
    CHECK_MESSAGE(!after.error, after.errors);
    CHECK((azri::ai::read_file(already) == named));
    CHECK((azri::ai::read_file(skipped_107) == subject_107));
    CHECK((azri::ai::read_file(skipped_108) == subject_108));

    // The name of a file need not be its module's: the checker runs under the module's own.
    std::string name_error;
    const std::optional<std::string> renamed =
        azri::ai::convert_to_named_calls(positional, "not_the_module.azr", name_error);
    CHECK_MESSAGE(renamed.has_value(), name_error);
    CHECK((renamed.value_or("") == named));
    // A text the checker stops on before the type checker is refused, never reported unchanged.
    std::string stop_error;
    CHECK_FALSE(azri::ai::convert_to_named_calls("module Main\nfn (\n", "x.azr", stop_error)
                    .has_value());
    CHECK((stop_error.find("before the type checker") != std::string::npos));

    // A file that cannot be converted is listed as failed, left unchanged, and the result is 1.
    std::ostringstream failed_out;
    CHECK((azri::ai::convert_calls_files({failing, to_convert}, failed_out) == 1));
    CHECK((failed_out.str().find("failed " + azri::ai::display_path(failing) + ": ") !=
           std::string::npos));
    CHECK((failed_out.str().find(listed("unchanged", to_convert, "")) != std::string::npos));
    CHECK((azri::ai::read_file(failing) == broken));

    // A file that does not exist fails too.
    std::ostringstream missing_out;
    CHECK((azri::ai::convert_calls_files({scratch.path() / "absent.azr"}, missing_out) == 1));
    CHECK((missing_out.str().find("failed ") != std::string::npos));
}

TEST_CASE("convert-calls: the command line names its usage errors") {
    const std::vector<std::vector<std::string_view>> wrong{
        {},
        {"--corpus"},
        {"--corpus", "a", "b"},
        {"--unknown"},
    };
    for (const std::vector<std::string_view>& args : wrong) {
        std::ostringstream out;
        std::string reason;
        CHECK((azri::ai::convert_calls_command(args, out, reason) == 2));
        CHECK_FALSE(reason.empty());
        CHECK(out.str().empty());
    }
}
