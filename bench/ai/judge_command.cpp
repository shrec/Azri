// `azri_ai_bench judge` (suites.hpp): its command line, the FAIL lines and the summary line.

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#include "commands.hpp"
#include "files.hpp"
#include "sanitize.hpp"
#include "suites.hpp"

// bench/ai/CMakeLists.txt compiles the source tree in (the default data and scratch).
#if !defined(AZRI_SOURCE_DIR)
#error "bench/ai/CMakeLists.txt must define AZRI_SOURCE_DIR"
#endif

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view judge_usage =
    "usage: azri_ai_bench judge --suite <dir> --step <k>\n"
    "                           (--lang azri|python|cpp|c --program <dir> | --reference)\n"
    "                           [--data out/suites] [--scratch .scratch/ai-bench-judge]\n"
    "                           [--azri <path>] [--cxx <path>] [--python <path>]\n"
    "                           [--sanitize address|undefined|address,undefined]\n"
    "                           [--probe <n>]\n";

constexpr std::array<std::string_view, 11> value_options{
    "--suite", "--step", "--lang", "--program", "--data",
    "--scratch", "--azri", "--cxx", "--python", "--sanitize", "--probe"};

// The most seeds of --probe. A ceiling, not a measurement: one pytest process runs every
// case within judge_limit, which 10,000 cases fill at 0.36 s each.
constexpr std::size_t max_probe_seeds = 10000;

// The most bytes of the build output a failed build prints (as `test` does).
constexpr std::size_t build_output_limit = 8000;

int judge_usage_error(std::ostream& err, std::string_view reason) {
    err << "azri_ai_bench: " << reason << '\n' << judge_usage;
    return 2;
}

// Reads `--reference` (no value) and every other option with its value; the reason of a
// usage error.
std::optional<std::string> read_judge_options(std::span<const std::string_view> args,
                                              CommandOptions& values, bool& reference) {
    for (std::size_t index = 0; index < args.size(); ++index) {
        const std::string name(args[index]);
        if (name == "--reference") {
            if (reference) {
                return "option '--reference' is given twice";
            }
            reference = true;
            continue;
        }
        if (std::find(value_options.begin(), value_options.end(), name) == value_options.end()) {
            return "unknown option '" + name + "'";
        }
        if (index + 1 == args.size()) {
            return "option '" + name + "' needs a value";
        }
        if (!values.emplace(name, std::string(args[index + 1])).second) {
            return "option '" + name + "' is given twice";
        }
        ++index;
    }
    const auto sanitize = values.find("--sanitize");  // a bad list names its bad value
    return sanitize == values.end() ? std::nullopt : sanitize_list_error(sanitize->second);
}

// A positive decimal integer; nullopt for anything else.
std::optional<std::size_t> parse_step(std::string_view text) {
    std::size_t value = 0;
    const char* const last = text.data() + text.size();
    const auto [end, error] = std::from_chars(text.data(), last, value);
    if (text.empty() || error != std::errc() || end != last || value == 0) {
        return std::nullopt;
    }
    return value;
}

std::optional<std::string> value_of(const CommandOptions& values, std::string_view name) {
    const auto found = values.find(name);
    if (found == values.end()) {
        return std::nullopt;
    }
    return found->second;
}

// The JudgeOptions of the options read; the reason of a usage error.
std::optional<std::string> judge_settings(const CommandOptions& values, bool reference,
                                          JudgeOptions& options) {
    const std::optional<std::string> suite = value_of(values, "--suite");
    const std::optional<std::string> step = value_of(values, "--step");
    if (!suite || !step) {
        return "judge needs --suite and --step";
    }
    const std::optional<std::size_t> number = parse_step(*step);
    if (!number) {
        return "--step needs a positive integer";
    }
    const std::optional<std::string> lang = value_of(values, "--lang");
    const std::optional<std::string> program = value_of(values, "--program");
    if (reference && (lang || program)) {
        return "--reference cannot be combined with --lang or --program";
    }
    if (!reference && (!lang || !program)) {
        return "judge needs --lang and --program, or --reference";
    }
    if (lang) {
        const std::optional<Lang> parsed = parse_lang(*lang);
        if (!parsed) {
            return "unknown language '" + *lang + "'";
        }
        options.lang = *parsed;
    }
    options.suite = utf8_path(*suite);
    options.step = *number;
    options.reference = reference;
    options.program = utf8_path(program.value_or(""));
    options.data = utf8_path(value_of(values, "--data").value_or(AZRI_SOURCE_DIR "/out/suites"));
    options.scratch = utf8_path(
        value_of(values, "--scratch").value_or(AZRI_SOURCE_DIR "/.scratch/ai-bench-judge"));
    options.tools = command_toolchain(values);
    if (const std::optional<std::string> probe = value_of(values, "--probe")) {
        const std::optional<std::size_t> seeds = parse_step(*probe);
        if (!seeds || *seeds > max_probe_seeds) {
            return "--probe needs an integer in 1.." + std::to_string(max_probe_seeds);
        }
        options.probe = *seeds;
    }
    return std::nullopt;
}

std::string judge_label(const JudgeOptions& options) {
    return options.reference ? std::string("reference") : std::string(lang_name(options.lang));
}

// `FAIL <name> [core|<markers>] <reason>` for every failing test, in pytest order.
void print_failures(const SuiteJudgement& judgement, std::ostream& out) {
    const std::vector<CaseResult>& results = judgement.evaluation.results;
    for (std::size_t index = 0; index < results.size() && index < judgement.tests.size(); ++index) {
        if (!results[index].passed) {
            out << "FAIL " << results[index].name << " [" << marker_label(judgement.tests[index])
                << "] " << results[index].reason << '\n';
        }
    }
}

void print_judgement(const Suite& suite, const JudgeOptions& options,
                     const SuiteJudgement& judgement, std::ostream& out) {
    print_failures(judgement, out);
    const SuiteCounts counts = count_suite(judgement, options.step);
    out << suite.id << " step " << options.step << ' ' << judge_label(options) << ": passed "
        << counts.passed << '/' << counts.total << ", core " << counts.core_passed << '/'
        << counts.core_total << ", carried " << counts.carried_passed << '/'
        << counts.carried_total << ", skipped " << counts.skipped << ", sanitizer "
        << counts.sanitizer << '\n';
}

// The FAIL lines, then probe_summary: 0 when every case is ok, else 1. A case without a class
// is a harness error (exit 2, no summary): its failure is not the program's.
int print_probe(const Suite& suite, const JudgeOptions& options, const SuiteJudgement& judgement,
                std::ostream& out, std::ostream& err) {
    std::string unclassified;
    const std::optional<ProbeCounts> counts = count_probe(judgement, unclassified);
    if (!counts) {
        err << "harness error: a probe case failed without a class word: " << unclassified
            << '\n';
        return 2;
    }
    print_failures(judgement, out);
    out << probe_summary(suite.id, options.step, judge_label(options), *counts) << '\n';
    return counts->ok == counts->cases ? 0 : 1;
}

constexpr std::array<std::pair<std::string_view, ProbeClass>, 5> probe_words{{
    {"MISMATCH", ProbeClass::mismatch},
    {"CRASH", ProbeClass::crash},
    {"PANIC", ProbeClass::panic},
    {"EXCEPTION", ProbeClass::exception},
    {"TIMEOUT", ProbeClass::timeout},
}};

// The class of the first word of `text` (up to a space or the end); nullopt for another word.
std::optional<ProbeClass> probe_word(std::string_view text) {
    const std::string_view word = text.substr(0, text.find(' '));
    for (const auto& [name, kind] : probe_words) {
        if (word == name) {
            return kind;
        }
    }
    return std::nullopt;
}

}  // namespace

std::string marker_label(const SuiteTest& test) {
    if (is_core(test)) {
        return "core";
    }
    std::string label;
    for (const std::string& marker : test.markers) {
        if (!label.empty()) {
            label += ',';
        }
        label += marker;
    }
    return label;
}

std::optional<ProbeClass> probe_class(const CaseResult& result) {
    if (!result.sanitizer.empty()) {
        return ProbeClass::sanitizer;
    }
    if (result.passed) {
        return ProbeClass::ok;
    }
    constexpr std::string_view failed = "failed: ";
    std::string_view text = result.reason;
    if (!text.starts_with(failed)) {
        return std::nullopt;
    }
    text.remove_prefix(failed.size());
    if (const std::optional<ProbeClass> kind = probe_word(text)) {
        return kind;
    }
    const std::size_t colon = text.find(": ");  // pytest's `Failed: ` before the message
    constexpr auto npos = std::string_view::npos;
    if (colon == npos || text.substr(0, colon).find(' ') != npos) {
        return std::nullopt;
    }
    return probe_word(text.substr(colon + 2));
}

std::optional<ProbeCounts> count_probe(const SuiteJudgement& judgement, std::string& unclassified) {
    ProbeCounts counts;
    for (const CaseResult& result : judgement.evaluation.results) {
        const std::optional<ProbeClass> kind = probe_class(result);
        if (!kind) {
            unclassified = result.name + ": " + result.reason;
            return std::nullopt;
        }
        ++counts.cases;
        switch (*kind) {
        case ProbeClass::ok:
            ++counts.ok;
            break;
        case ProbeClass::mismatch:
            ++counts.mismatch;
            break;
        case ProbeClass::crash:
            ++counts.crash;
            break;
        case ProbeClass::sanitizer:
            ++counts.sanitizer;
            break;
        case ProbeClass::panic:
            ++counts.panic;
            break;
        case ProbeClass::exception:
            ++counts.exception;
            break;
        case ProbeClass::timeout:
            ++counts.timeout;
            break;
        }
    }
    return counts;
}

std::string probe_summary(std::string_view id, std::size_t step, std::string_view label,
                          const ProbeCounts& counts) {
    const std::array<std::pair<std::string_view, std::size_t>, 8> parts{{
        {"cases", counts.cases},
        {"ok", counts.ok},
        {"mismatch", counts.mismatch},
        {"crash", counts.crash},
        {"sanitizer", counts.sanitizer},
        {"panic", counts.panic},
        {"exception", counts.exception},
        {"timeout", counts.timeout},
    }};
    std::string text = std::string(id) + " step " + std::to_string(step) + " " +
                       std::string(label) + " probe: ";
    for (std::size_t index = 0; index < parts.size(); ++index) {
        text += (index == 0 ? "" : ", ") + std::string(parts[index].first) + " " +
                std::to_string(parts[index].second);
    }
    return text;
}

int judge_command(const JudgeOptions& options, std::ostream& out, std::ostream& err) {
    std::string error;
    const std::optional<Suite> suite = load_suite(options.suite, error);
    if (!suite) {
        err << error << '\n';
        return 2;
    }
    const std::string label = judge_label(options);
    JudgeRequest request;
    request.suite = *suite;
    request.step = options.step;
    request.reference = options.reference;
    request.lang = options.lang;
    request.program = options.program;
    request.data = options.data;
    request.tools = options.tools;
    request.probe = options.probe;
    request.eval_dir = options.scratch / utf8_path(suite->id + "-step-" +
                                                   std::to_string(options.step) + "-" + label);
    const SuiteJudgement judgement = judge_suite(request);
    std::error_code ignored;
    fs::remove_all(request.eval_dir, ignored);
    fs::remove(options.scratch, ignored);  // only when it is empty: it may be shared
    if (judgement.failure != JudgeFailure::none) {
        err << (judgement.failure == JudgeFailure::harness ? "harness error: " : "")
            << judgement.error << '\n';
        return 2;
    }
    if (!judgement.evaluation.build_ok) {
        std::string output = cut(judgement.evaluation.build_output, build_output_limit);
        if (!output.empty() && !output.ends_with('\n')) {
            output += '\n';
        }
        out << "build failed\n"
            << output << suite->id << " step " << options.step << ' ' << label
            << ": build failed\n";
        return 1;
    }
    if (options.probe > 0) {
        return print_probe(*suite, options, judgement, out, err);
    }
    print_judgement(*suite, options, judgement, out);
    return all_passed(judgement.evaluation) ? 0 : 1;
}

int judge_main(std::span<const std::string_view> args, std::ostream& out, std::ostream& err) {
    CommandOptions values;
    bool reference = false;
    if (const std::optional<std::string> reason = read_judge_options(args, values, reference)) {
        return judge_usage_error(err, *reason);
    }
    JudgeOptions options;
    if (const std::optional<std::string> reason = judge_settings(values, reference, options)) {
        return judge_usage_error(err, *reason);
    }
    return judge_command(options, out, err);
}

}  // namespace azri::ai
