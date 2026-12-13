// External pytest-judged suites (suites.hpp; bench/ai/README.md, section "Suites").

#include "suites.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <system_error>
#include <utility>

#include "azri/json.hpp"
#include "cases.hpp"
#include "files.hpp"
#include "sanitize.hpp"

// bench/ai/CMakeLists.txt compiles the source tree in (the plugin directory).
#if !defined(AZRI_SOURCE_DIR)
#error "bench/ai/CMakeLists.txt must define AZRI_SOURCE_DIR"
#endif

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::array<std::string_view, 6> suite_keys{"id",      "source",  "commit",
                                                     "problem", "command", "steps"};
// The local form (OWN-1): `local` takes the place of source, commit and problem.
constexpr std::array<std::string_view, 4> local_keys{"id", "local", "command", "steps"};
constexpr std::string_view local_key = "local";
constexpr std::string_view stdin_key = "stdin";  // the one optional key (a boolean)

fs::path absolute_path(const fs::path& path) {
    std::error_code error;
    fs::path absolute = fs::absolute(path, error);
    return error ? path : absolute;
}

// The name of the directory `dir`, also when it is given with a final separator or as `.`.
std::string directory_name(const fs::path& dir) {
    fs::path normal = absolute_path(dir).lexically_normal();
    if (normal.filename().empty()) {
        normal = normal.parent_path();
    }
    return path_utf8(normal.filename());
}

bool is_commit(std::string_view text) {
    return text.size() == 40 && std::all_of(text.begin(), text.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

bool is_https_url(std::string_view text) {
    constexpr std::string_view scheme = "https://";
    return text.starts_with(scheme) && text.size() > scheme.size() &&
           std::none_of(text.begin(), text.end(), [](char c) {
               return static_cast<unsigned char>(c) <= ' ' || c == '\x7f';
           });
}

// <source tree>/<local>: the problem directory of a local suite.
fs::path local_problem_dir(std::string_view local) {
    return utf8_path(AZRI_SOURCE_DIR) / utf8_path(local);
}

// Plain names (plain_file_name, and not `.`) joined by `/`: a directory inside the source tree,
// never absolute and never above it.
bool is_source_relative_dir(std::string_view text) {
    std::size_t begin = 0;
    while (true) {
        const std::size_t end = text.find('/', begin);
        const std::string_view part = text.substr(
            begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
        if (part == "." || !plain_file_name(part)) {
            return false;
        }
        if (end == std::string_view::npos) {
            return true;
        }
        begin = end + 1;
    }
}

// Why the members of `value` are not exactly `keys` (stdin may be among them too); nullopt
// when they are.
std::optional<std::string> key_error(const Json& value, std::span<const std::string_view> keys) {
    for (const Json::Member& member : value.members()) {
        if (std::find(keys.begin(), keys.end(), member.first) == keys.end() &&
            member.first != stdin_key) {
            return "unknown key '" + member.first + "'";
        }
    }
    for (const std::string_view key : keys) {
        if (value.find(key) == nullptr) {
            return "missing key '" + std::string(key) + "'";
        }
    }
    return std::nullopt;
}

using TextField = std::pair<std::string_view, std::string Suite::*>;

// Reads the string keys `fields` of `value` into `suite`; the reason when one is not a string.
std::optional<std::string> read_texts(const Json& value, std::span<const TextField> fields,
                                      Suite& suite) {
    for (const auto& [key, field] : fields) {
        const std::optional<std::string_view> text = value.find(key)->as_string();
        if (!text) {
            return "key '" + std::string(key) + "' is not a string";
        }
        suite.*field = std::string(*text);
    }
    return std::nullopt;
}

// Why where the data comes from is malformed: source, commit and problem of a fetched suite,
// or local of a local one (its existence is checked last).
std::optional<std::string> origin_error(const Suite& suite, bool local) {
    if (local) {
        if (!is_source_relative_dir(suite.local)) {
            return "local '" + suite.local + "' is not a relative path of plain names joined by /";
        }
        return std::nullopt;
    }
    if (!is_https_url(suite.source)) {
        return "source '" + suite.source + "' is not an https URL";
    }
    if (!is_commit(suite.commit)) {
        return "commit '" + suite.commit + "' is not 40 lowercase hex digits";
    }
    if (!plain_file_name(suite.problem)) {
        return "problem '" + suite.problem + "' is not a plain name";
    }
    return std::nullopt;
}

// Why `value` is not the suite.json of the directory `name`; nullopt (and `suite` filled)
// when it is one. The key "local" selects the local form.
std::optional<std::string> suite_error(const Json& value, std::string_view name, Suite& suite) {
    if (!value.is_object()) {
        return "not a JSON object";
    }
    const bool local = value.find(local_key) != nullptr;
    const std::array<TextField, 5> fetched_texts{{{"id", &Suite::id},
                                                  {"source", &Suite::source},
                                                  {"commit", &Suite::commit},
                                                  {"problem", &Suite::problem},
                                                  {"command", &Suite::command}}};
    const std::array<TextField, 3> local_texts{
        {{"id", &Suite::id}, {"local", &Suite::local}, {"command", &Suite::command}}};
    std::optional<std::string> reason =
        local ? key_error(value, local_keys) : key_error(value, suite_keys);
    if (!reason) {
        reason = local ? read_texts(value, local_texts, suite)
                       : read_texts(value, fetched_texts, suite);
    }
    if (reason) {
        return reason;
    }
    const std::optional<std::int64_t> steps = value.find("steps")->as_int64();
    if (!steps) {
        return "key 'steps' is not an integer";
    }
    if (const Json* reads = value.find(stdin_key)) {  // optional: absent is false
        const std::optional<bool> flag = reads->as_bool();
        if (!flag) {
            return "key 'stdin' is not a boolean";
        }
        suite.reads_stdin = *flag;
    }
    if (suite.id != name) {
        return "id '" + suite.id + "' is not the directory name '" + std::string(name) + "'";
    }
    if (std::optional<std::string> origin = origin_error(suite, local)) {
        return origin;
    }
    if (!plain_file_name(suite.command)) {
        return "command '" + suite.command + "' is not a plain name";
    }
    if (*steps < 1 || *steps > static_cast<std::int64_t>(max_suite_steps)) {
        return "steps " + std::to_string(*steps) + " is outside 1.." +
               std::to_string(max_suite_steps);
    }
    suite.steps = static_cast<std::size_t>(*steps);
    std::error_code ignored;
    if (local && !fs::is_directory(local_problem_dir(suite.local), ignored)) {
        return "local directory '" + suite.local + "' does not exist";
    }
    return std::nullopt;
}

// Copies the directory `from` into `to` (created): every regular file and directory, except
// directories named __pycache__ and symbolic links. The reason when it cannot.
std::optional<std::string> copy_tree(const fs::path& from, const fs::path& to) {
    std::error_code error;
    if (!fs::is_directory(from, error)) {
        return slash_path(from) + ": not a directory";
    }
    fs::create_directories(to, error);
    if (error) {
        return slash_path(to) + ": cannot create: " + error.message();
    }
    std::size_t entries = 0;
    fs::recursive_directory_iterator walk(from, error);
    for (; !error && walk != fs::recursive_directory_iterator(); walk.increment(error)) {
        const fs::directory_entry& entry = *walk;
        if (++entries > max_program_entries) {
            return slash_path(from) + ": more than " + std::to_string(max_program_entries) +
                   " entries to copy";
        }
        const bool link = entry.is_symlink(error);
        if (error) {
            return slash_path(entry.path()) + ": cannot copy: " + error.message();
        }
        if (link) {
            continue;
        }
        const fs::path target = to / entry.path().lexically_relative(from);
        if (entry.is_directory(error)) {
            if (entry.path().filename() == fs::path("__pycache__")) {
                walk.disable_recursion_pending();
                continue;
            }
            fs::create_directories(target, error);
        } else if (!error && entry.is_regular_file(error)) {
            fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing, error);
        }
        if (error) {
            return slash_path(entry.path()) + ": cannot copy: " + error.message();
        }
    }
    if (error) {
        return slash_path(from) + ": cannot copy: " + error.message();
    }
    return std::nullopt;
}

// Sets `name` in `environment`, replacing an entry of the same name.
void set_variable(Environment& environment, const std::string& name, std::string value) {
    std::erase_if(environment, [&name](const std::pair<std::string, std::string>& entry) {
        return entry.first == name;
    });
    environment.emplace_back(name, std::move(value));
}

Lang judged_lang(const JudgeRequest& request) {
    return request.reference ? Lang::python : request.lang;
}

std::string trimmed(std::string_view text) {
    const std::size_t first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    const std::size_t last = text.find_last_not_of(" \t\r");
    return std::string(text.substr(first, last - first + 1));
}

// `failed: <the first line starting with "E ", without the E and trimmed>`, or `failed`.
std::string failure_reason(std::string_view longrepr) {
    std::size_t begin = 0;
    while (begin < longrepr.size()) {
        std::size_t end = longrepr.find('\n', begin);
        if (end == std::string_view::npos) {
            end = longrepr.size();
        }
        const std::string_view line = longrepr.substr(begin, end - begin);
        if (line.starts_with("E ")) {
            const std::string text = trimmed(line.substr(1));
            if (!text.empty()) {
                return "failed: " + text;
            }
        }
        begin = end + 1;
    }
    return "failed";
}

// `sanitizer: <SUMMARY line>` (sanitize.hpp). A report cut to judge_text_limit bytes can lose
// its SUMMARY line (it follows the stack traces): then the rest of the line after the first
// `ERROR: `, else the first line of the report.
std::string sanitizer_reason(std::string_view report) {
    if (const std::optional<std::string> summary = sanitizer_summary(report)) {
        return "sanitizer: " + *summary;
    }
    const std::size_t error = report.find("ERROR: ");
    const std::size_t begin = error == std::string_view::npos ? 0 : error + 7;
    const std::size_t end = report.find('\n', begin);
    const std::string line =
        trimmed(report.substr(begin, end == std::string_view::npos ? std::string_view::npos
                                                                   : end - begin));
    return "sanitizer: " + (line.empty() ? std::string("a report without a SUMMARY line") : line);
}

CaseResult test_verdict(std::string nodeid, std::string_view outcome, std::string_view longrepr,
                        std::string sanitizer) {
    CaseResult result;
    result.name = std::move(nodeid);
    if (!sanitizer.empty()) {
        result.reason = sanitizer_reason(sanitizer);
        result.sanitizer = std::move(sanitizer);
        return result;
    }
    if (outcome == "failed") {
        result.reason = failure_reason(longrepr);
        return result;
    }
    result.passed = true;
    if (outcome == "skipped") {
        result.reason = "skipped";
    }
    return result;
}

// j of a node id `test_checkpoint_<j>.py::...`; nullopt for any other test file.
std::optional<std::size_t> nodeid_checkpoint(std::string_view nodeid) {
    constexpr std::string_view prefix = "test_checkpoint_";
    if (!nodeid.starts_with(prefix)) {
        return std::nullopt;
    }
    const std::size_t end = nodeid.find(".py::", prefix.size());
    if (end == std::string_view::npos || end == prefix.size()) {
        return std::nullopt;
    }
    std::size_t value = 0;
    const char* const first = nodeid.data() + prefix.size();
    const char* const last = nodeid.data() + end;
    const auto [stop, error] = std::from_chars(first, last, value);
    if (error != std::errc() || stop != last) {
        return std::nullopt;
    }
    return value;
}

std::optional<std::string_view> string_field(const Json& line, std::string_view key) {
    const Json* value = line.find(key);
    if (value == nullptr) {
        return std::nullopt;
    }
    return value->as_string();
}

// Adds the test of one results.jsonl line to `judgement`; the reason when it is malformed.
std::optional<std::string> read_judge_line(const Json& line, const JudgeRequest& request,
                                           SuiteJudgement& judgement) {
    if (!line.is_object()) {
        return "not a JSON object";
    }
    const std::optional<std::string_view> nodeid = string_field(line, "nodeid");
    const std::optional<std::string_view> outcome = string_field(line, "outcome");
    const std::optional<std::string_view> longrepr = string_field(line, "longrepr");
    const std::optional<std::string_view> sanitizer = string_field(line, "sanitizer");
    if (!nodeid || !outcome || !longrepr || !sanitizer) {
        return "nodeid, outcome, longrepr and sanitizer must be strings";
    }
    if (*outcome != "passed" && *outcome != "failed" && *outcome != "skipped") {
        return "unknown outcome '" + std::string(*outcome) + "'";
    }
    const Json* markers = line.find("markers");
    if (markers == nullptr || !markers->is_array()) {
        return "markers must be an array";
    }
    SuiteTest test;
    for (const Json& marker : markers->items()) {
        const std::optional<std::string_view> name = marker.as_string();
        if (!name) {
            return "markers must be strings";
        }
        test.markers.emplace_back(*name);
    }
    std::sort(test.markers.begin(), test.markers.end());
    std::optional<std::size_t> checkpoint = nodeid_checkpoint(*nodeid);
    const std::string probe_prefix = std::string(probe_test_file) + "::";
    if (request.probe > 0) {  // every probe case is a case of the step judged
        checkpoint = nodeid->starts_with(probe_prefix) ? std::optional(request.step) : std::nullopt;
    }
    if (!checkpoint || *checkpoint < 1 || *checkpoint > request.step) {
        return "test '" + std::string(*nodeid) + "' is not in " +
               (request.probe > 0 ? std::string(probe_test_file)
                                  : "test_checkpoint_1.." + std::to_string(request.step) + ".py");
    }
    test.checkpoint = *checkpoint;
    test.outcome = std::string(*outcome);
    test.longrepr = cut(*longrepr, judge_text_limit);
    std::string report;
    if (judge_sanitized(request)) {
        report = cut(normalize_newlines(*sanitizer), judge_text_limit);
    }
    judgement.evaluation.results.push_back(
        test_verdict(std::string(*nodeid), test.outcome, test.longrepr, std::move(report)));
    judgement.tests.push_back(std::move(test));
    return std::nullopt;
}

// The first file that judging the step needs and that is missing, relative and with `/`. With
// probe (any suite): the directory probe/, probe/conftest.py, probe/test_probe.py and the
// reference solutions/checkpoint_k/<command>.py. Otherwise, for a local suite only:
// tests/conftest.py, tests/test_checkpoint_1..k.py and, for --reference, the reference.
std::optional<std::string> missing_step_file(const JudgeRequest& request) {
    const Suite& suite = request.suite;
    const bool probe = request.probe > 0;
    if (suite.local.empty() && !probe) {
        return std::nullopt;  // missing_suite_file covers a fetched suite
    }
    const fs::path dir = suite_problem_dir(suite, request.data);
    std::error_code ignored;
    if (probe && !fs::is_directory(dir / "probe", ignored)) {
        return "probe/";
    }
    std::vector<std::string> needed{probe ? "probe/conftest.py" : "tests/conftest.py"};
    if (probe) {
        needed.push_back("probe/" + std::string(probe_test_file));
    }
    for (std::size_t step = 1; !probe && step <= request.step; ++step) {
        needed.push_back("tests/test_checkpoint_" + std::to_string(step) + ".py");
    }
    if (request.reference || probe) {
        needed.push_back("solutions/checkpoint_" + std::to_string(request.step) + "/" +
                         suite.command + ".py");
    }
    for (const std::string& name : needed) {
        if (!fs::is_regular_file(dir / utf8_path(name), ignored)) {
            return name;
        }
    }
    return std::nullopt;
}

// The refusals before anything runs; true (and `judgement` set) when one applies.
bool refuse(const JudgeRequest& request, SuiteJudgement& judgement) {
    const Suite& suite = request.suite;
    if (request.step < 1 || request.step > suite.steps) {
        judgement.failure = JudgeFailure::refused;
        judgement.error = "step " + std::to_string(request.step) + " is outside 1.." +
                          std::to_string(suite.steps) + " of " + suite.id;
        return true;
    }
    if (missing_suite_file(suite, request.data)) {
        judgement.failure = JudgeFailure::not_fetched;
        judgement.error = not_fetched_message(suite, request.data);
        return true;
    }
    if (const std::optional<std::string> missing = missing_step_file(request)) {
        judgement.failure = JudgeFailure::refused;
        judgement.error = suite.id + " step " + std::to_string(request.step) + ": no " + *missing;
        return true;
    }
    if (request.tools.python.empty()) {
        judgement.failure = JudgeFailure::harness;
        judgement.error = "python3 not found: the judge runs pytest";
        return true;
    }
    return false;
}

// A fresh <eval> holding the copy of the program (and <eval>/sanitizer when sanitized: the
// sanitizer runtime does not create the directory of its log_path); the reason when it fails.
std::optional<std::string> prepare_eval(const JudgeRequest& request) {
    const fs::path eval = absolute_path(request.eval_dir);
    std::error_code error;
    fs::remove_all(eval, error);
    if (error) {
        return slash_path(eval) + ": cannot remove: " + error.message();
    }
    fs::create_directories(eval, error);
    if (!error && judge_sanitized(request)) {
        fs::create_directories(eval / "sanitizer", error);
    }
    if (error) {
        return slash_path(eval) + ": cannot create: " + error.message();
    }
    const fs::path source =
        request.reference ? suite_problem_dir(request.suite, request.data) / "solutions" /
                                ("checkpoint_" + std::to_string(request.step))
                          : request.program;
    return copy_tree(source, eval / "program");
}

std::string output_tail(const ProcessResult& run) {
    const std::string text = run.out + run.err;
    return text.size() <= judge_tail_limit ? text : text.substr(text.size() - judge_tail_limit);
}

// Runs pytest in <eval> and reads results.jsonl into `judgement`, or sets a harness error.
void run_pytest(const JudgeRequest& request, SuiteJudgement& judgement) {
    const fs::path eval = absolute_path(request.eval_dir);
    // One sequential pytest process judges a step: pytest-xdist is not installed on the host,
    // and there (2026-12-11) the reference of circuit_eval step 8, 566 tests in
    // test_checkpoint_1..8.py, took 87 s in one process, so judge_limit is about 40 times that.
    const ProcessResult run = run_process(judge_pytest_argv(request), eval, {}, judge_limit,
                                          judge_environment(request));
    const auto fail = [&run, &judgement](const std::string& reason) {
        judgement.failure = JudgeFailure::harness;
        judgement.error = reason + "\n" + output_tail(run);
        judgement.evaluation.results.clear();
        judgement.evaluation.passed = 0;
        judgement.tests.clear();
    };
    const std::string code = std::to_string(run.exit_code);
    if (run.timed_out) {
        fail("pytest timed out after " + std::to_string(judge_limit.count()) + " s");
        return;
    }
    if (run.exit_code != 0 && run.exit_code != 1) {
        fail("pytest exited " + code);
        return;
    }
    const std::optional<std::string> text = read_file(eval / "results.jsonl");
    if (!text) {
        const bool missing = (run.out + run.err).find("No module named pytest") != std::string::npos;
        fail(missing ? "pytest is not importable by " + slash_path(request.tools.python)
                     : "pytest exited " + code + " without a results file");
        return;
    }
    if (const std::optional<std::string> reason = read_judge_results(*text, request, judgement)) {
        fail(*reason);
        return;
    }
    const bool failed = std::any_of(judgement.tests.begin(), judgement.tests.end(),
                                    [](const SuiteTest& test) { return test.outcome == "failed"; });
    if (failed != (run.exit_code == 1)) {
        fail("pytest exited " + code + " but results.jsonl has " +
             (failed ? "a failed test" : "no failed test"));
    }
}

}  // namespace

std::string slash_path(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::optional<Suite> load_suite(const fs::path& dir, std::string& error) {
    const fs::path file = dir / "suite.json";
    const std::string where = slash_path(file) + ": ";
    const std::optional<std::string> text = read_file(file);
    if (!text) {
        error = where + "cannot read the file";
        return std::nullopt;
    }
    std::string parse_error;
    const std::optional<Json> value = parse_json(*text, &parse_error);
    if (!value) {
        error = where + "not JSON: " + parse_error;
        return std::nullopt;
    }
    Suite suite;
    suite.dir = dir;
    if (const std::optional<std::string> reason = suite_error(*value, directory_name(dir), suite)) {
        error = where + *reason;
        return std::nullopt;
    }
    return suite;
}

fs::path suite_problem_dir(const Suite& suite, const fs::path& data) {
    if (!suite.local.empty()) {
        return local_problem_dir(suite.local);
    }
    return data / utf8_path(suite.commit) / utf8_path(suite.problem);
}

std::optional<fs::path> missing_suite_file(const Suite& suite, const fs::path& data) {
    if (!suite.local.empty()) {
        return std::nullopt;  // a local suite is never fetched
    }
    const fs::path problem = suite_problem_dir(suite, data);
    std::vector<fs::path> needed{problem / "tests" / "conftest.py"};
    for (std::size_t step = 1; step <= suite.steps; ++step) {
        const std::string k = std::to_string(step);
        needed.push_back(problem / ("checkpoint_" + k + ".md"));
        needed.push_back(problem / "tests" / ("test_checkpoint_" + k + ".py"));
        needed.push_back(problem / "solutions" / ("checkpoint_" + k) /
                         utf8_path(suite.command + ".py"));
    }
    std::error_code ignored;
    for (const fs::path& path : needed) {
        if (!fs::is_regular_file(path, ignored)) {
            return path;
        }
    }
    return std::nullopt;
}

std::string not_fetched_message(const Suite& suite, const fs::path& data) {
    return suite.id + ": not fetched: run python bench/ai/fetch_suite.py " +
           slash_path(suite.dir) + " " + slash_path(data);
}

std::string shell_quote(std::string_view text) {
    std::string quoted = "'";
    for (const char c : text) {
        if (c == '\'') {
            quoted += "'\"'\"'";
        } else {
            quoted += c;
        }
    }
    quoted += '\'';
    return quoted;
}

std::string entrypoint_text(const std::vector<std::string>& argv) {
    std::string text;
    for (const std::string& item : argv) {
        if (!text.empty()) {
            text += ' ';
        }
        text += shell_quote(item);
    }
    return text;
}

fs::path default_judge_plugin_dir() {
    return utf8_path(AZRI_SOURCE_DIR "/bench/ai/pytest");
}

bool is_core(const SuiteTest& test) {
    return test.markers.empty();
}

bool judge_sanitized(const JudgeRequest& request) {
    return !request.reference && request.lang == Lang::cpp && !request.tools.sanitizers.empty();
}

std::vector<std::string> judge_entry_argv(const JudgeRequest& request) {
    const fs::path program = absolute_path(request.eval_dir) / "program";
    const std::string python = slash_path(request.tools.python);
    if (request.reference) {
        return {python, slash_path(program / utf8_path(request.suite.command + ".py"))};
    }
    switch (request.lang) {
    case Lang::python:
        return {python, slash_path(program / "main.py")};
    case Lang::cpp:
        return {slash_path(program / "main.exe")};
    case Lang::azri:
        break;
    }
    return {slash_path(request.tools.azri), "run", slash_path(program / "main.azr")};
}

std::vector<std::string> judge_pytest_argv(const JudgeRequest& request) {
    const fs::path eval = absolute_path(request.eval_dir);
    const fs::path problem = absolute_path(suite_problem_dir(request.suite, request.data));
    const fs::path tests = problem / "tests";
    std::vector<std::string> argv{path_utf8(request.tools.python), "-m", "pytest"};
    if (request.probe > 0) {
        argv.push_back(slash_path(problem / "probe" / utf8_path(std::string(probe_test_file))));
    }
    for (std::size_t step = 1; request.probe == 0 && step <= request.step; ++step) {
        argv.push_back(slash_path(tests / ("test_checkpoint_" + std::to_string(step) + ".py")));
    }
    const std::vector<std::string> rest{"--entrypoint",
                                        entrypoint_text(judge_entry_argv(request)),
                                        "--checkpoint",
                                        "checkpoint_" + std::to_string(request.step),
                                        "-p",
                                        "no:cacheprovider",
                                        "-p",
                                        "azri_judge",
                                        "--basetemp",
                                        slash_path(eval / "pytest-tmp"),
                                        "-q"};
    constexpr std::ptrdiff_t before_seeds = 4;  // --probe-seeds follows checkpoint_<k>
    argv.insert(argv.end(), rest.begin(), rest.begin() + before_seeds);
    if (request.probe > 0) {
        argv.push_back("--probe-seeds");
        argv.push_back(std::to_string(request.probe));
    }
    argv.insert(argv.end(), rest.begin() + before_seeds, rest.end());
    return argv;
}

Environment judge_environment(const JudgeRequest& request) {
    const fs::path eval = absolute_path(request.eval_dir);
    Environment environment = request.tools.environment;
    set_variable(environment, "PYTHONPATH", slash_path(absolute_path(request.plugin_dir)));
    set_variable(environment, "PYTHONDONTWRITEBYTECODE", "1");
    set_variable(environment, "AZRI_JUDGE_OUT", slash_path(eval / "results.jsonl"));
    if (judge_sanitized(request)) {
        const fs::path dir = eval / "sanitizer";
        // Measured on the host (llvm-mingw clang 22.1.8): ASAN_OPTIONS=log_path=D:/x/rep aborts
        // with "expected '=' in ASAN_OPTIONS", log_path='D:/x/rep' writes D:/x/rep.<pid>.
        const std::string options = "log_path='" + slash_path(dir / "report") + "'";
        set_variable(environment, "AZRI_JUDGE_SANITIZER_DIR", slash_path(dir));
        set_variable(environment, "ASAN_OPTIONS", options);
        set_variable(environment, "UBSAN_OPTIONS", options);
    }
    return environment;
}

std::optional<std::string> read_judge_results(std::string_view text, const JudgeRequest& request,
                                              SuiteJudgement& judgement) {
    std::size_t number = 0;
    std::size_t begin = 0;
    while (begin < text.size()) {
        std::size_t end = text.find('\n', begin);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(begin, end - begin);
        begin = end + 1;
        ++number;
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        const std::string where = "results.jsonl line " + std::to_string(number) + ": ";
        std::string error;
        const std::optional<Json> value = parse_json(line, &error);
        if (!value) {
            return where + "not JSON: " + error;
        }
        if (const std::optional<std::string> reason = read_judge_line(*value, request, judgement)) {
            return where + *reason;
        }
    }
    if (judgement.tests.empty()) {
        return "results.jsonl holds no test";
    }
    const std::vector<CaseResult>& results = judgement.evaluation.results;
    judgement.evaluation.passed = static_cast<std::size_t>(std::count_if(
        results.begin(), results.end(), [](const CaseResult& result) { return result.passed; }));
    return std::nullopt;
}

SuiteJudgement judge_suite(const JudgeRequest& request) {
    SuiteJudgement judgement;
    if (refuse(request, judgement)) {
        return judgement;
    }
    if (const std::optional<std::string> reason = prepare_eval(request)) {
        judgement.failure = JudgeFailure::refused;
        judgement.error = *reason;
        return judgement;
    }
    const BuildResult built =
        build(judged_lang(request), absolute_path(request.eval_dir) / "program", request.tools);
    judgement.evaluation.build_ok = built.ok;
    judgement.evaluation.build_output = built.output;
    if (built.ok) {
        run_pytest(request, judgement);
    }
    return judgement;
}

std::vector<std::string> carried_failed(const SuiteJudgement& judgement, std::size_t step) {
    std::vector<std::string> names;
    const std::vector<CaseResult>& results = judgement.evaluation.results;
    for (std::size_t index = 0; index < results.size() && index < judgement.tests.size(); ++index) {
        if (!results[index].passed && judgement.tests[index].checkpoint < step) {
            names.push_back(results[index].name);
        }
    }
    return names;
}

SuiteCounts count_suite(const SuiteJudgement& judgement, std::size_t step) {
    SuiteCounts counts;
    const std::vector<CaseResult>& results = judgement.evaluation.results;
    for (std::size_t index = 0; index < results.size() && index < judgement.tests.size(); ++index) {
        const CaseResult& result = results[index];
        const SuiteTest& test = judgement.tests[index];
        const std::size_t passed = result.passed ? 1 : 0;
        counts.passed += passed;
        ++counts.total;
        if (is_core(test)) {
            counts.core_passed += passed;
            ++counts.core_total;
        }
        if (test.checkpoint < step) {
            counts.carried_passed += passed;
            ++counts.carried_total;
        }
        if (result.passed && result.reason == "skipped") {
            ++counts.skipped;
        }
    }
    counts.sanitizer = sanitizer_failed_names(results).size();
    return counts;
}

}  // namespace azri::ai
