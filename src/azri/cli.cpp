#include "azri/cli.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/ir.hpp"
#include "azri/json.hpp"
#include "azri/lexer.hpp"
#include "azri/lower.hpp"
#include "azri/parser.hpp"
#include "azri/receipts.hpp"
#include "azri/skeleton.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/version.hpp"
#include "azri/vm.hpp"

namespace azri {

namespace {

// Reference §8.2.
constexpr int exit_ok = 0;
constexpr int exit_failure = 1;
constexpr int exit_usage = 2;
constexpr int exit_diagnostics = 3;
constexpr int exit_panic = 4;

// A Span offset is a std::uint32_t, so a larger file is reported as unreadable.
constexpr std::uintmax_t max_file_bytes = 4294967295;

constexpr std::string_view usage =
    "usage: azri --version\n"
    "       azri check [--json] <file.azr>\n"
    "       azri run [--json] <file.azr> [program-args...]\n"
    "       azri test [--json] <file.azr>\n"
    "       azri fmt <file.azr>\n";

struct Invocation {
    std::string_view command;
    bool json = false;
    std::string path;
    std::span<const std::string_view> program_args;
};

bool is_command(std::string_view name) {
    return name == "check" || name == "run" || name == "test" || name == "fmt";
}

// A reason line followed by the usage text (reference §8.3), exit code 2.
int usage_error(std::ostream& err, const std::string& reason) {
    err << "azri: " << reason << '\n' << usage;
    return exit_usage;
}

// Splits `azri <command> [--json] <file.azr> [args...]`. `--json` is accepted
// only before the path, and not by `fmt`; only `run` takes arguments after the
// path, and every one of them (`--json` included) belongs to the program.
// Returns the reason of a usage error.
std::optional<std::string> parse_invocation(std::span<const std::string_view> args,
                                            Invocation& invocation) {
    invocation.command = args.front();
    const bool takes_json = invocation.command != "fmt";
    std::size_t index = 1;
    while (index < args.size() && args[index].starts_with('-')) {
        if (!takes_json || args[index] != "--json") {
            return "unknown option '" + std::string(args[index]) + "'";
        }
        invocation.json = true;
        ++index;
    }
    if (index == args.size()) {
        return std::string("missing file argument");
    }
    invocation.path = std::string(args[index]);
    ++index;
    const std::span<const std::string_view> rest = args.subspan(index);
    if (invocation.command == "run") {
        invocation.program_args = rest;
    } else if (!rest.empty()) {
        return "unexpected argument '" + std::string(rest.front()) + "'";
    }
    if (!invocation.path.ends_with(".azr")) {
        return "file '" + invocation.path + "' does not end in .azr";
    }
    return std::nullopt;
}

// Reads the whole file as bytes. Returns the reason when it cannot.
std::optional<std::string> read_file(const std::string& name, std::string& text) {
    const std::filesystem::path path(name);
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(path, error);
    if (status.type() == std::filesystem::file_type::not_found) {
        return std::string("no such file");
    }
    if (error) {
        return std::string("cannot access the file");
    }
    if (!std::filesystem::is_regular_file(status)) {
        return std::string("not a regular file");
    }
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) {
        return std::string("cannot read the file size");
    }
    if (size > max_file_bytes) {
        return std::string("file is larger than 4294967295 bytes");
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::string("cannot open the file");
    }
    text.resize(static_cast<std::size_t>(size));
    in.read(text.data(), static_cast<std::streamsize>(size));
    if (static_cast<std::uintmax_t>(in.gcount()) != size) {
        return std::string("cannot read the whole file");
    }
    return std::nullopt;
}

// Every diagnostic goes to stderr in one rendering, so the §7.1 order and cap
// apply to the whole set.
void emit_diagnostics(const SourceFile& source, const std::vector<Diagnostic>& diagnostics,
                      bool json, std::ostream& err) {
    if (diagnostics.empty()) {
        return;
    }
    err << (json ? render_json(source, diagnostics) : render_text(source, diagnostics));
}

// The diagnostics of a check plus AZ-W0002 (reference §7.4) when the receipt of
// `receipt_file` says the file changed outside the edit API. A warning never
// changes the exit code.
std::vector<Diagnostic> with_receipt_warning(const std::filesystem::path& receipt_file,
                                             std::vector<Diagnostic> diagnostics) {
    if (std::optional<Diagnostic> warning = receipt_warning(receipt_file)) {
        diagnostics.push_back(std::move(*warning));
    }
    return diagnostics;
}

// One check, run or test of a source that was already read.
struct Job {
    const SourceFile& source;
    const std::filesystem::path& receipt_file;
    bool json;
    std::ostream& out;
    std::ostream& err;
    const CheckOptions& options;
};

// The static check, then lowering. After an error nothing is lowered: the
// diagnostics are printed and the result is empty.
std::optional<ir::Module> compile(const Job& job, bool for_run) {
    const SourceFile& source = job.source;
    // Both refuse a program with a hole (AZ-E0111); `check` alone lists it.
    const CheckResult checked = for_run ? check_source_for_run(source, job.options)
                                        : check_source_for_test(source, job.options);
    emit_diagnostics(source, with_receipt_warning(job.receipt_file, checked.diagnostics), job.json,
                     job.err);
    if (checked.has_errors()) {
        return std::nullopt;
    }
    return lower(source, *checked.file, *checked.resolved, *checked.typed);
}

int command_check(const Job& job) {
    const CheckResult checked = check_source(job.source, job.options);
    emit_diagnostics(job.source, with_receipt_warning(job.receipt_file, checked.diagnostics),
                     job.json, job.err);
    return checked.has_errors() ? exit_diagnostics : exit_ok;
}

// The VM prints a panic report to `err` (one JSON line under --json) and returns
// exit code 4.
int command_run(const Job& job, std::span<const std::string_view> program_args,
                const RunHooks& hooks) {
    const std::optional<ir::Module> module = compile(job, true);
    if (!module) {
        return exit_diagnostics;
    }
    return run_module(*module, program_args, job.out, job.err, hooks).exit_code;
}

void print_case(std::ostream& out, std::string_view verdict, const ir::TestCase& test_case) {
    out << verdict << ' ' << test_case.target << " \"" << test_case.label << '"';
}

int command_test(const Job& job, const RunHooks& hooks) {
    const std::optional<ir::Module> module = compile(job, false);
    if (!module) {
        return exit_diagnostics;
    }
    std::ostream& out = job.out;
    std::size_t passed = 0;
    std::size_t failed = 0;
    for (std::size_t index = 0; index < module->tests.size(); ++index) {
        const ir::TestCase& test_case = module->tests[index];
        const TestCaseResult result = run_test_case(*module, index, out, job.err, hooks);
        if (result.status == TestStatus::panicked) {
            // A panic aborts the whole run (§6.3); its report is already on `err`.
            return exit_panic;
        }
        if (result.status == TestStatus::passed) {
            ++passed;
            print_case(out, "pass", test_case);
        } else {
            ++failed;
            print_case(out, "fail", test_case);
            if (result.failure) {
                const LineColumn at = job.source.location(result.failure->start);
                out << " at " << job.source.path() << ':' << at.line << ':' << at.column;
            }
        }
        out << '\n';
    }
    const std::size_t executed = passed + failed;
    out << "test result: " << passed << " passed, " << failed << " failed, " << executed
        << " executed\n";
    return failed == 0 && executed > 0 ? exit_ok : exit_failure;
}

// Replaces the file at `path` with `text`, the one write path of `azri fmt` and
// `azri skeleton`. False when the file cannot be written.
bool write_file(const std::string& path, const std::string& text) {
    std::ofstream file(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    return static_cast<bool>(file);
}

int command_fmt(const Invocation& invocation, const SourceFile& source, std::ostream& err) {
    DiagnosticSink sink;
    const std::vector<Token> tokens = lex(source, sink);
    const ast::File tree = parse(source, tokens, sink);
    if (sink.has_errors()) {
        // A lexical or syntax error leaves the file untouched.
        emit_diagnostics(source, sink.all(), false, err);
        return exit_diagnostics;
    }
    const std::string formatted = format_file(source, tree);
    if (formatted == source.text()) {
        return exit_ok;
    }
    if (!write_file(invocation.path, formatted)) {
        return usage_error(err, "cannot write '" + invocation.path + "'");
    }
    return exit_ok;
}

constexpr std::string_view skeleton_usage =
    "usage: azri skeleton [--json] <file.azr> <fn> [--template <name>]\n"
    "       azri skeleton --list\n"
    "       azri skeleton --show <name>\n";

// A reason line followed by the skeleton usage text, exit code 2 (the form of
// `azri mcp`: the main usage lists the file commands only).
int skeleton_usage_error(std::ostream& err, const std::string& reason) {
    err << "azri: " << reason << '\n' << skeleton_usage;
    return exit_usage;
}

struct SkeletonArgs {
    bool json = false;
    std::string path;
    std::string function;
    std::optional<std::string> template_name;
};

// Splits `azri skeleton [--json] <file.azr> <fn> [--template <name>]`. Returns the
// reason of a usage error.
std::optional<std::string> parse_skeleton_args(std::span<const std::string_view> args,
                                               SkeletonArgs& parsed) {
    std::size_t index = 0;
    if (index < args.size() && args[index] == "--json") {
        parsed.json = true;
        ++index;
    }
    if (index < args.size() && args[index].starts_with('-')) {
        return "unknown option '" + std::string(args[index]) + "'";
    }
    if (args.size() - index < 2) {
        return std::string(index == args.size() ? "missing file argument" : "missing fn argument");
    }
    parsed.path = std::string(args[index]);
    parsed.function = std::string(args[index + 1]);
    index += 2;
    if (index < args.size() && args[index] == "--template") {
        if (index + 1 == args.size()) {
            return std::string("missing template name");
        }
        parsed.template_name = std::string(args[index + 1]);
        index += 2;
    }
    if (index < args.size()) {
        return "unexpected argument '" + std::string(args[index]) + "'";
    }
    if (!parsed.path.ends_with(".azr")) {
        return "file '" + parsed.path + "' does not end in .azr";
    }
    return std::nullopt;
}

// A refusal: the diagnostics behind it, then one `azri: skeleton refused: <cause>`
// line (one JSON object under --json) and one indented line per candidate.
void print_skeleton_refusal(const SkeletonOutcome& outcome, const SkeletonArgs& args,
                            std::ostream& err) {
    if (!outcome.diagnostics.empty()) {
        const SourceFile shown(args.path, outcome.diagnostic_text);
        emit_diagnostics(shown, outcome.diagnostics, args.json, err);
    }
    if (args.json) {
        Json::Array candidates;
        for (const std::string& line : outcome.candidates) {
            candidates.push_back(Json::make_string(line));
        }
        Json::Object members;
        members.emplace_back("refused", Json::make_string(outcome.refusal));
        members.emplace_back("candidates", Json::make_array(std::move(candidates)));
        err << to_json(Json::make_object(std::move(members))) << '\n';
        return;
    }
    err << "azri: skeleton refused: " << outcome.refusal << '\n';
    for (const std::string& line : outcome.candidates) {
        err << "  " << line << '\n';
    }
}

// The success line: the template and the new part functions.
void print_skeleton_success(const SkeletonOutcome& outcome, bool json, std::ostream& out) {
    if (json) {
        Json::Array parts;
        for (const std::string& part : outcome.parts) {
            parts.push_back(Json::make_string(part));
        }
        Json::Object members;
        members.emplace_back("inserted", Json::make_bool(true));
        members.emplace_back("template", Json::make_string(outcome.template_name));
        members.emplace_back("parts", Json::make_array(std::move(parts)));
        out << to_json(Json::make_object(std::move(members))) << '\n';
        return;
    }
    out << "inserted template " << outcome.template_name << ": ";
    for (std::size_t index = 0; index < outcome.parts.size(); ++index) {
        out << (index > 0 ? ", " : "") << outcome.parts[index];
    }
    out << '\n';
}

// `azri skeleton --list`, `--show <name>` and `azri skeleton <file.azr> <fn>`
// (toolchain reference §8.1): exit 0 inserted or printed, 1 refused with the file
// untouched, 2 usage error.
int command_skeleton(std::span<const std::string_view> args, std::ostream& out,
                     std::ostream& err) {
    const std::span<const Template> catalog = embedded_templates();
    if (!args.empty() && (args.front() == "--list" || args.front() == "--show")) {
        const bool show = args.front() == "--show";
        if (show && args.size() < 2) {
            return skeleton_usage_error(err, "missing template name");
        }
        if (args.size() > (show ? 2U : 1U)) {
            return skeleton_usage_error(err, "unexpected argument '" +
                                                 std::string(args[show ? 2U : 1U]) + "'");
        }
        if (!show) {
            for (const Template& entry : catalog) {
                out << describe_template(entry) << '\n';
            }
            return exit_ok;
        }
        const Template* entry = find_template(catalog, args[1]);
        if (entry == nullptr) {
            return skeleton_usage_error(err, unknown_template_reason(args[1]));
        }
        out << entry->source;
        return exit_ok;
    }
    SkeletonArgs parsed;
    if (const std::optional<std::string> reason = parse_skeleton_args(args, parsed)) {
        return skeleton_usage_error(err, *reason);
    }
    if (parsed.template_name && find_template(catalog, *parsed.template_name) == nullptr) {
        return skeleton_usage_error(err, unknown_template_reason(*parsed.template_name));
    }
    std::string text;
    if (const std::optional<std::string> reason = read_file(parsed.path, text)) {
        return skeleton_usage_error(err, "cannot read '" + parsed.path + "': " + *reason);
    }
    const SourceFile source(parsed.path, std::move(text));
    std::optional<std::string_view> wanted;
    if (parsed.template_name) {
        wanted = std::string_view(*parsed.template_name);
    }
    const SkeletonOutcome outcome = insert_skeleton(source, parsed.function, wanted, catalog);
    if (!outcome.inserted) {
        print_skeleton_refusal(outcome, parsed, err);
        return exit_failure;
    }
    if (!write_file(parsed.path, outcome.text)) {
        return skeleton_usage_error(err, "cannot write '" + parsed.path + "'");
    }
    print_skeleton_success(outcome, parsed.json, out);
    return exit_ok;
}

int dispatch(const Invocation& invocation, const SourceFile& source, std::ostream& out,
             std::ostream& err, const CheckOptions& options) {
    if (invocation.command == "fmt") {
        return command_fmt(invocation, source, err);
    }
    const Command command = invocation.command == "check" ? Command::check
                            : invocation.command == "run" ? Command::run
                                                          : Command::test;
    return run_command(command, source, invocation.program_args, invocation.json, out, err, {},
                       options);
}

}  // namespace

int run_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err,
            std::optional<std::string_view> call_rule) {
    CheckOptions options;
    if (call_rule) {
        const std::optional<CallRule> rule = parse_call_rule(*call_rule);
        if (!rule) {
            return usage_error(err, unknown_call_rule_reason(*call_rule));
        }
        options.call_rule = *rule;
    }
    if (args.empty()) {
        err << usage;
        return exit_usage;
    }
    if (args.front() == "--version") {
        out << "azri " << version << '\n';
        return exit_ok;
    }
    if (args.front() == "skeleton") {
        return command_skeleton(args.subspan(1), out, err);
    }
    if (!is_command(args.front())) {
        return usage_error(err, "unknown command '" + std::string(args.front()) + "'");
    }
    Invocation invocation;
    if (const std::optional<std::string> reason = parse_invocation(args, invocation)) {
        return usage_error(err, *reason);
    }
    std::string text;
    if (const std::optional<std::string> reason = read_file(invocation.path, text)) {
        return usage_error(err, "cannot read '" + invocation.path + "': " + *reason);
    }
    const SourceFile source(invocation.path, std::move(text));
    return dispatch(invocation, source, out, err, options);
}

std::string unknown_call_rule_reason(std::string_view value) {
    return "unknown AZRI_CALL_RULE value '" + std::string(value) +
           "' (expected named-user, named-all or optional-names)";
}

int run_command(Command command, const SourceFile& source,
                std::span<const std::string_view> program_args, bool json, std::ostream& out,
                std::ostream& err, const RunHooks& hooks, const CheckOptions& options) {
    return run_command_with_receipt(command, source, std::filesystem::path(source.path()),
                                    program_args, json, out, err, hooks, options);
}

int run_command_with_receipt(Command command, const SourceFile& source,
                             const std::filesystem::path& receipt_file,
                             std::span<const std::string_view> program_args, bool json,
                             std::ostream& out, std::ostream& err, const RunHooks& hooks,
                             const CheckOptions& options) {
    const Job job{source, receipt_file, json, out, err, options};
    RunHooks run_hooks = hooks;
    run_hooks.json_panic = json;
    switch (command) {
        case Command::check:
            return command_check(job);
        case Command::run:
            return command_run(job, program_args, run_hooks);
        case Command::test:
            return command_test(job, run_hooks);
    }
    return exit_usage;  // not reached: every Command is handled above
}

}  // namespace azri
