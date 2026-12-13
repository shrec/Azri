// The test subcommand of azri_ai_bench (commands.hpp): the visible tests a model
// runs as `bash test.sh`. It builds and runs exactly the session program of its
// directory (read_session_program, program.hpp), the program the hidden evaluation
// grades, in a scratch copy with the shared build (lang.hpp). So in the one-file
// form a helper file the model added is invisible to `test` as it is to the hidden
// cases, and in the directory form every program file counts in both.

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "cases.hpp"
#include "commands.hpp"
#include "files.hpp"
#include "program.hpp"
#include "sanitize.hpp"
#include "tasks.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t build_output_limit = 8000;
constexpr std::size_t stdout_limit = 2000;

// Prints at most `limit` bytes of `text`, ending with a LF when it is not empty.
void print_block(std::ostream& out, std::string_view text, std::size_t limit) {
    const std::string shown = cut(text, limit);
    out << shown;
    if (!shown.empty() && shown.back() != '\n') {
        out << '\n';
    }
}

// The scratch directory of one `test` run: removed when created (a stale copy of an
// interrupted run) and again on every return path.
class ScratchCopy {
public:
    explicit ScratchCopy(fs::path path) : path_(std::move(path)) { remove(); }
    ~ScratchCopy() { remove(); }
    ScratchCopy(const ScratchCopy&) = delete;
    ScratchCopy& operator=(const ScratchCopy&) = delete;

    const fs::path& path() const { return path_; }

private:
    void remove() const {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }

    fs::path path_;
};

// Prints a `pass` line or a `fail` block per case, then `<k>/<n> passed`; 0 when
// every case passed, else 1.
int report_cases(const std::vector<Case>& cases, const std::vector<CaseResult>& results,
                 std::ostream& out) {
    std::size_t passed = 0;
    for (std::size_t index = 0; index < results.size(); ++index) {
        const CaseResult& result = results[index];
        const Case& expected = cases[index];
        if (result.passed) {
            ++passed;
            out << "pass " << result.name << '\n';
            continue;
        }
        out << "fail " << result.name << '\n';
        out << "  expected exit " << expected.exit_code << ", got "
            << (result.timed_out ? std::string("a timeout after 10 s")
                                 : std::to_string(result.exit_code))
            << '\n';
        out << "  expected stdout:\n";
        print_block(out, expected.stdout_text, stdout_limit);
        out << "  actual stdout:\n";
        print_block(out, result.stdout_text, stdout_limit);
        std::string report;
        append_sanitizer_report(report, result);  // "" unless a sanitizer report failed it
        out << report;
    }
    out << passed << '/' << results.size() << " passed\n";
    return passed == results.size() ? 0 : 1;
}

// One word for /bin/sh: single-quoted, with `'` written as '\''.
std::string shell_word(const fs::path& path) {
    std::string text = path_utf8(path);
    std::replace(text.begin(), text.end(), '\\', '/');
    std::string word = "'";
    for (const char c : text) {
        word += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return word + "'";
}

// ` --azri '<p>'`, ` --cxx '<p>'`, ` --python '<p>'` for each path that is set, then
// ` --sanitize <list>` with sanitizers: the toolchain options of test.sh and run.sh.
std::string toolchain_words(const Toolchain& tools) {
    std::string words;
    const std::array<std::pair<std::string_view, const fs::path*>, 3> overrides{
        {{"--azri", &tools.azri}, {"--cxx", &tools.cxx}, {"--python", &tools.python}}};
    for (const auto& [name, path] : overrides) {
        if (!path->empty()) {
            words += " " + std::string(name) + " " + shell_word(*path);
        }
    }
    return words + sanitize_argument(tools.sanitizers);
}

}  // namespace

// `--form directory` only for a directory-form program and `--sanitize` only with
// sanitizers, so a one-file test.sh without them is unchanged.
std::string test_script(const fs::path& bench, Lang lang, ProgramForm form,
                        const Toolchain& tools) {
    const std::string line = "exec " + shell_word(bench) + " test --lang " +
                             std::string(lang_name(lang)) + " --cases visible.json" +
                             (form == ProgramForm::directory ? " --form directory" : "") +
                             toolchain_words(tools);
    return "#!/bin/sh\n" + line + "\n";
}

std::string run_script(const fs::path& bench, Lang lang, const Toolchain& tools) {
    return "#!/bin/sh\nexec " + shell_word(bench) + " exec --lang " + std::string(lang_name(lang)) +
           " --dir ." + toolchain_words(tools) + " -- \"$@\"\n";
}

int test_command(const TestOptions& options, std::ostream& out) {
    std::error_code ignored;
    const fs::path dir = fs::absolute(options.dir, ignored);
    const std::optional<std::string> text = read_corpus_text(options.cases);
    std::string error = "cannot read";
    std::optional<std::vector<Case>> cases;
    if (text) {
        cases = parse_cases(*text, &error);
    }
    if (!cases) {
        out << "invalid " << display_path(options.cases) << ": " << error << '\n';
        return 2;
    }
    // What evaluate (driver.cpp) copies for the hidden cases, and nothing else.
    const std::optional<ProgramFiles> files = read_session_program(dir, options.lang, options.form);
    if (!files) {
        out << "cannot read the program\n";
        return 2;
    }
    const std::string name(source_name(options.lang));
    if (!files->contains(name)) {
        out << "build failed\nno " << name << " in the workspace\n";
        return 1;
    }
    const ScratchCopy scratch(dir / test_scratch_name);
    std::error_code created;
    fs::create_directories(scratch.path(), created);
    if (created) {
        out << "cannot create " << display_path(scratch.path()) << ": " << created.message()
            << '\n';
        return 2;
    }
    if (const std::optional<std::string> reason = write_program_files(*files, scratch.path())) {
        out << "cannot copy the program: " << *reason << '\n';
        return 2;
    }
    const BuildResult built = build(options.lang, scratch.path(), options.tools);
    if (!built.ok) {
        out << "build failed\n";
        print_block(out, built.output, build_output_limit);
        return 1;
    }
    const std::vector<CaseResult> results =
        run_cases(options.lang, scratch.path(), *cases, options.tools, scratch.path() / "cases");
    return report_cases(*cases, results, out);
}

}  // namespace azri::ai
