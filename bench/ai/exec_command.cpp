// `azri_ai_bench exec` (commands.hpp): the program runner behind the run.sh of a suite step's
// workspace (suite_run.hpp). It builds the workspace program as the judge builds it, in a dot
// directory that is never part of the program, and runs it with the given arguments and its
// own standard input, passed through byte for byte.

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

#include "commands.hpp"
#include "files.hpp"
#include "process.hpp"
#include "program.hpp"
#include "tasks.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view exec_usage =
    "usage: azri_ai_bench exec --lang azri|python|cpp|c [--dir .] [--azri <path>] [--cxx <path>]\n"
    "                          [--python <path>] [--sanitize address|undefined|address,undefined]\n"
    "                          [-- <args>...]\n";

constexpr std::array<std::string_view, 6> exec_value_options{"--lang",   "--dir",    "--azri",
                                                             "--cxx",    "--python", "--sanitize"};

constexpr std::size_t build_output_limit = 8000;  // as `test` and `judge` print it
constexpr int timeout_exit = 124;                 // as timeout(1)
constexpr int start_failed_exit = 127;            // as a shell for a command it cannot run

int exec_usage_error(std::ostream& err, std::string_view reason) {
    err << "azri_ai_bench: " << reason << '\n' << exec_usage;
    return 2;
}

// The scratch copy of one `exec`: removed when created (a stale copy of an interrupted run)
// and again on every return path.
class ExecScratch {
public:
    explicit ExecScratch(fs::path path) : path_(std::move(path)) { remove(); }
    ~ExecScratch() { remove(); }
    ExecScratch(const ExecScratch&) = delete;
    ExecScratch& operator=(const ExecScratch&) = delete;

    const fs::path& path() const { return path_; }

private:
    void remove() const {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }

    fs::path path_;
};

// Reads the options up to `--` (each with its value) and every word after it as an argument
// of the program; the reason of a usage error.
std::optional<std::string> read_exec_options(std::span<const std::string_view> args,
                                             CommandOptions& values,
                                             std::vector<std::string>& program_args) {
    std::size_t index = 0;
    while (index < args.size()) {
        const std::string name(args[index]);
        if (name == "--") {
            for (std::size_t rest = index + 1; rest < args.size(); ++rest) {
                program_args.emplace_back(args[rest]);
            }
            break;
        }
        if (std::find(exec_value_options.begin(), exec_value_options.end(), name) ==
            exec_value_options.end()) {
            return "unknown option '" + name + "'";
        }
        if (index + 1 == args.size()) {
            return "option '" + name + "' needs a value";
        }
        if (!values.emplace(name, std::string(args[index + 1])).second) {
            return "option '" + name + "' is given twice";
        }
        index += 2;
    }
    const auto sanitize = values.find("--sanitize");  // a bad list names its bad value
    return sanitize == values.end() ? std::nullopt : sanitize_list_error(sanitize->second);
}

// The program's bytes pass through unchanged: on Windows stdin, stdout and stderr leave text
// mode, which would read CR LF as LF and stop reading at a Ctrl-Z (0x1A) byte, and would write
// every LF as CR LF. A stdin without a file descriptor (_fileno < 0: none was given) is left
// alone, since _setmode on it would end the process; it reads as empty. Elsewhere there is no
// text mode and nothing changes.
void binary_standard_streams() {
#if defined(_WIN32)
    std::fflush(stdout);
    std::fflush(stderr);
    (void)_setmode(_fileno(stdout), _O_BINARY);
    (void)_setmode(_fileno(stderr), _O_BINARY);
    const int input = _fileno(stdin);
    if (input >= 0) {
        (void)_setmode(input, _O_BINARY);
    }
#endif
}

// Everything on stdin up to its end; nullopt when it holds more than max_exec_input bytes. A
// closed stdin, or one that fails to read, ends the input there (an empty one when at once).
std::optional<std::string> read_standard_input() {
    std::string input;
    std::array<char, 65536> buffer{};
    for (;;) {
        const std::size_t got = std::fread(buffer.data(), 1, buffer.size(), stdin);
        if (got == 0) {
            return input;
        }
        if (got > max_exec_input - input.size()) {
            return std::nullopt;
        }
        input.append(buffer.data(), got);
    }
}

void write_bytes(std::ostream& stream, const std::string& bytes) {
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.flush();
}

}  // namespace

int exec_command(const ExecOptions& options, std::ostream& out, std::ostream& err) {
    std::error_code ignored;
    const fs::path dir = fs::absolute(options.dir, ignored);
    // What judge_suite judges and a suite step saves: the directory form.
    const std::optional<ProgramFiles> files =
        read_session_program(dir, options.lang, ProgramForm::directory);
    if (!files) {
        err << "cannot read the program\n";
        return 2;
    }
    const std::string name(source_name(options.lang));
    if (!files->contains(name)) {
        out << "build failed\nno " << name << " in the workspace\n";
        return 1;
    }
    const ExecScratch scratch(dir / exec_scratch_name);
    std::error_code created;
    fs::create_directories(scratch.path(), created);
    if (created) {
        err << "cannot create " << display_path(scratch.path()) << ": " << created.message()
            << '\n';
        return 2;
    }
    if (const std::optional<std::string> reason = write_program_files(*files, scratch.path())) {
        err << "cannot copy the program: " << *reason << '\n';
        return 2;
    }
    const BuildResult built = build(options.lang, scratch.path(), options.tools);
    if (!built.ok) {
        std::string shown = cut(built.output, build_output_limit);
        if (!shown.empty() && shown.back() != '\n') {
            shown += '\n';
        }
        out << "build failed\n" << shown;
        return 1;
    }
    const ProcessResult run =
        run_process(run_argv(options.lang, scratch.path(), options.tools, options.args), {},
                    options.input, case_timeout, options.tools.environment);
    if (run.timed_out) {
        write_bytes(out, run.out);
        write_bytes(err, run.err);
        err << "exec: the program did not end within " << case_timeout.count()
            << " s and was stopped\n";
        return timeout_exit;
    }
    if (run.exit_code == -1 && run.out.empty()) {  // run_process: the reason it did not start
        err << "exec: the program could not start: " << run.err << '\n';
        return start_failed_exit;
    }
    write_bytes(out, run.out);
    write_bytes(err, run.err);
    return run.exit_code;
}

int exec_main(std::span<const std::string_view> args, std::ostream& out, std::ostream& err) {
    CommandOptions values;
    ExecOptions options;
    if (const std::optional<std::string> reason = read_exec_options(args, values, options.args)) {
        return exec_usage_error(err, *reason);
    }
    const auto lang_text = values.find("--lang");
    if (lang_text == values.end()) {
        return exec_usage_error(err, "missing --lang");
    }
    const std::optional<Lang> lang = parse_lang(lang_text->second);
    if (!lang) {
        return exec_usage_error(err, "unknown language '" + lang_text->second + "'");
    }
    options.lang = *lang;
    const auto dir = values.find("--dir");
    options.dir = utf8_path(dir == values.end() ? std::string(".") : dir->second);
    options.tools = command_toolchain(values);
    binary_standard_streams();
    std::optional<std::string> input = read_standard_input();
    if (!input) {
        err << "exec: standard input is over " << max_exec_input << " bytes\n";
        return 2;
    }
    options.input = std::move(*input);
    return exec_command(options, out, err);
}

}  // namespace azri::ai
