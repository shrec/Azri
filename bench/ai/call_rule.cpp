// The call-rule arms of the AI benchmark (call_rule.hpp).

#include "call_rule.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <ostream>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "chains.hpp"
#include "edits.hpp"
#include "files.hpp"
#include "tasks.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view fix_code = "AZ-E0107";

// The source name under which the checker accepts `text`: the module the text declares, plus
// ".azr". The checker (AZ-E0106) wants the stem with each `_`-separated part capitalized; a
// module name starts with a capital and has no `_`, so it is its own stem. nullopt when the
// text declares no module (the caller then keeps its own name and the check stops at AZ-E0106).
std::optional<std::string> checked_name(std::string_view text) {
    const std::string probe_name = "probe.azr";
    const std::string copy(text);
    const azri::SourceFile source(probe_name, copy);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    if (!tree.module_name) {
        return std::nullopt;
    }
    return tree.module_name->name + ".azr";
}

// The code of the first error of the stages the type checker depends on (lex, parse, resolve),
// as the driver orders them: when there is one, the type checker does not run and no AZ-E0107
// can be reported. nullopt when the type checker runs.
std::optional<std::string> stops_before_type_check(const std::string& file,
                                                   const std::string& text) {
    const azri::SourceFile source(file, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    if (!sink.has_errors()) {
        static_cast<void>(azri::resolve(source, tree, sink));
    }
    for (const azri::Diagnostic& diagnostic : sink.all()) {
        if (diagnostic.severity == azri::Severity::error) {
            return diagnostic.code;
        }
    }
    return std::nullopt;
}

}  // namespace

std::optional<std::string_view> arm_call_rule(Arm arm) {
    if (arm == Arm::azri_named_all) {
        return std::string_view("named-all");
    }
    if (arm == Arm::azri_optional_names) {
        return std::string_view("optional-names");
    }
    return std::nullopt;
}

Environment arm_environment(Arm arm) {
    Environment environment;
    if (const std::optional<std::string_view> rule = arm_call_rule(arm)) {
        environment.emplace_back(std::string(call_rule_variable), std::string(*rule));
    }
    return environment;
}

Toolchain run_toolchain(Arm arm, const Toolchain& tools) {
    Toolchain own = tools;
    own.environment = arm_environment(arm);
    return own;
}

azri::CheckOptions arm_check_options(Arm arm) {
    azri::CheckOptions options;
    if (const std::optional<std::string_view> name = arm_call_rule(arm)) {
        if (const std::optional<azri::CallRule> rule = azri::parse_call_rule(*name)) {
            options.call_rule = *rule;
        }
    }
    return options;
}

std::optional<std::string> inherited_call_rule_error() {
    if (std::getenv(call_rule_variable.data()) == nullptr) {  // a literal: NUL-terminated
        return std::nullopt;
    }
    return std::string(call_rule_variable) +
           " is set in the environment of azri_ai_bench: unset it, because run sets it for the "
           "children of the call-rule arms only and the other arms must not inherit a rule";
}

std::optional<std::string> convert_to_named_calls(std::string_view text, std::string_view name,
                                                  std::string& error) {
    const azri::CheckOptions options = arm_check_options(Arm::azri_named_all);
    const std::string file(name);
    // The checker runs under the file name its module line expects (the stem rule), else the
    // module-name check AZ-E0106 stops it before the type checker and no AZ-E0107 is reported.
    const std::string checked = checked_name(text).value_or(file);
    const std::string original(text);
    if (const std::optional<std::string> stop = stops_before_type_check(checked, original)) {
        error = "cannot convert " + file + " to named calls: the checker stops at " + *stop +
                " before the type checker, so no " + std::string(fix_code) + " can be found";
        return std::nullopt;
    }
    const std::size_t cap = text.size() + 1;
    std::string current(text);
    for (std::size_t applied = 0;; ++applied) {
        const azri::SourceFile source(checked, current);
        const azri::CheckResult checked = azri::check_source(source, options);
        const azri::Diagnostic* fixable = nullptr;
        const azri::Diagnostic* unfixable = nullptr;
        for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
            if (diagnostic.code != fix_code) {
                continue;
            }
            if (!diagnostic.fix) {
                unfixable = unfixable == nullptr ? &diagnostic : unfixable;
            } else if (fixable == nullptr) {
                fixable = &diagnostic;
            }
        }
        if (fixable == nullptr) {
            if (unfixable == nullptr) {
                return current;
            }
            error = "cannot convert " + file + " to named calls: " + std::string(fix_code) +
                    " without a fix remains at line " +
                    std::to_string(source.location(unfixable->span.start).line) + ": " +
                    unfixable->message;
            return std::nullopt;
        }
        if (applied >= cap) {
            error = "cannot convert " + file + " to named calls: " + std::string(fix_code) +
                    " fixes still remain after " + std::to_string(cap) + " rounds";
            return std::nullopt;
        }
        std::string next = azri::apply_fix(current, *fixable->fix);
        if (next == current) {
            error = "cannot convert " + file + " to named calls: the fix of " +
                    std::string(fix_code) + " at line " +
                    std::to_string(source.location(fixable->span.start).line) + " changes nothing";
            return std::nullopt;
        }
        current = std::move(next);
    }
}

std::optional<std::string> convert_start_program(Arm arm, const fs::path& program) {
    std::error_code ignored;
    if (arm != Arm::azri_named_all || !fs::exists(program, ignored)) {
        return std::nullopt;
    }
    const std::string shown = path_utf8(program);
    const std::optional<std::string> text = read_file(program);
    if (!text) {
        return "cannot read the starting code " + shown + " to convert it to named calls";
    }
    std::string error;
    const std::optional<std::string> converted = convert_to_named_calls(*text, shown, error);
    if (!converted) {
        return error;
    }
    if (*converted != *text && !write_file(program, *converted)) {
        return "cannot write the converted starting code " + shown;
    }
    return std::nullopt;
}

namespace {

constexpr std::string_view layout_code = "AZ-E0007";
// The most cells of the line-diff table (4 bytes each): a bound on the memory and the time.
constexpr std::size_t max_diff_cells = 25'000'000;

// ---- one text: named calls in the canonical layout ----

struct ConvertFindings {
    bool call_form = false;  // an AZ-E0107 under named_all
    bool layout = false;     // an AZ-E0007
};

// `name` is the caller's, for messages only: the checker is run under checked_name(text).
ConvertFindings convert_findings(std::string_view name, const std::string& text) {
    const std::string file = checked_name(text).value_or(std::string(name));
    const azri::SourceFile source(file, text);
    const azri::CheckResult checked =
        azri::check_source(source, arm_check_options(Arm::azri_named_all));
    ConvertFindings found;
    for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
        found.call_form = found.call_form || diagnostic.code == fix_code;
        found.layout = found.layout || diagnostic.code == layout_code;
    }
    return found;
}

// `text` in the layout `azri fmt` writes (the library formatter); nullopt when it does not parse.
std::optional<std::string> formatter_layout(std::string_view name, const std::string& text) {
    const std::string file = checked_name(text).value_or(std::string(name));
    const azri::SourceFile source(file, text);
    azri::DiagnosticSink sink;
    const std::vector<azri::Token> tokens = azri::lex(source, sink);
    const azri::ast::File tree = azri::parse(source, tokens, sink);
    if (sink.has_errors()) {
        return std::nullopt;
    }
    return azri::format_file(source, tree);
}

// ---- edits: the line diff of two texts as FIND/REPLACE blocks ----

using EditLines = std::vector<std::string>;

struct LineHunk {
    std::size_t a_begin = 0;  // the lines a[a_begin, a_end) become b[b_begin, b_end)
    std::size_t a_end = 0;
    std::size_t b_begin = 0;
    std::size_t b_end = 0;
};

std::optional<EditLines> edit_lines(std::string_view text, std::string_view what,
                                    std::string& error) {
    if (!text.empty() && text.back() != '\n') {
        error = std::string(what) + " does not end with a LF";
        return std::nullopt;
    }
    EditLines lines;
    for (std::size_t begin = 0; begin < text.size();) {
        const std::size_t end = text.find('\n', begin);
        lines.emplace_back(text.substr(begin, end - begin));
        begin = end + 1;
    }
    return lines;
}

// lines[begin, end), each followed by a LF.
std::string join_edit_lines(const EditLines& lines, std::size_t begin, std::size_t end) {
    std::string text;
    for (std::size_t index = begin; index < end; ++index) {
        text += lines[index];
        text += '\n';
    }
    return text;
}

// How often `part` occurs in `text`, overlapping occurrences included (`part` is not empty).
std::size_t count_occurrences(const std::string& text, const std::string& part) {
    std::size_t count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++count;
    }
    return count;
}

// The changed regions of `a` -> `b`: common prefix and suffix cut off, then a longest common
// subsequence of the middle. Bounded by max_diff_cells.
std::optional<std::vector<LineHunk>> diff_hunks(const EditLines& a, const EditLines& b,
                                                std::string& error) {
    std::size_t prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix]) {
        ++prefix;
    }
    std::size_t suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix &&
           a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) {
        ++suffix;
    }
    const std::size_t n = a.size() - prefix - suffix;
    const std::size_t m = b.size() - prefix - suffix;
    if ((n + 1) * (m + 1) > max_diff_cells) {
        error = "the changed regions have " + std::to_string(n) + " and " + std::to_string(m) +
                " lines, more than the diff table limit of " + std::to_string(max_diff_cells) +
                " cells allows";
        return std::nullopt;
    }
    std::vector<std::uint32_t> table((n + 1) * (m + 1), 0);
    const auto cell = [&table, m](std::size_t i, std::size_t j) -> std::uint32_t& {
        return table[i * (m + 1) + j];
    };
    for (std::size_t i = n; i-- > 0;) {
        for (std::size_t j = m; j-- > 0;) {
            cell(i, j) = a[prefix + i] == b[prefix + j]
                             ? cell(i + 1, j + 1) + 1
                             : std::max(cell(i + 1, j), cell(i, j + 1));
        }
    }
    std::vector<LineHunk> hunks;
    bool open = false;
    for (std::size_t i = 0, j = 0; i < n || j < m;) {
        if (i < n && j < m && a[prefix + i] == b[prefix + j]) {
            open = false;
            ++i;
            ++j;
            continue;
        }
        if (!open) {
            hunks.push_back(LineHunk{prefix + i, prefix + i, prefix + j, prefix + j});
            open = true;
        }
        if (j < m && (i == n || cell(i, j + 1) >= cell(i + 1, j))) {
            ++j;
        } else {
            ++i;
        }
        hunks.back().a_end = prefix + i;
        hunks.back().b_end = prefix + j;
    }
    return hunks;
}

// The block of one hunk. It applies to the text where the hunks before it are done: b before
// the hunk, a from it on. The FIND starts with one context line on each side and grows until
// it occurs once in that text.
std::optional<std::string> edit_block(const EditLines& a, const EditLines& b, const LineHunk& hunk,
                                      std::string& error) {
    const std::string current =
        join_edit_lines(b, 0, hunk.b_begin) + join_edit_lines(a, hunk.a_begin, a.size());
    const std::size_t pre_limit = hunk.b_begin;
    const std::size_t post_limit = a.size() - hunk.a_end;
    std::size_t pre = std::min<std::size_t>(1, pre_limit);
    std::size_t post = std::min<std::size_t>(1, post_limit);
    while (true) {
        const std::string find = join_edit_lines(b, hunk.b_begin - pre, hunk.b_begin) +
                                 join_edit_lines(a, hunk.a_begin, hunk.a_end + post);
        if (!find.empty() && count_occurrences(current, find) == 1) {
            return "<<<<<<< FIND\n" + find + "=======\n" +
                   join_edit_lines(b, hunk.b_begin - pre, hunk.b_end) +
                   join_edit_lines(a, hunk.a_end, hunk.a_end + post) + ">>>>>>> REPLACE\n";
        }
        if (pre < pre_limit && (pre <= post || post == post_limit)) {
            ++pre;
        } else if (post < post_limit) {
            ++post;
        } else {
            error = "no FIND that occurs once covers the change at line " +
                    std::to_string(hunk.a_begin + 1);
            return std::nullopt;
        }
    }
}

// Identical texts: one block that replaces a line that occurs once by itself.
std::optional<std::string> identity_block(const EditLines& lines, const std::string& text,
                                          std::string& error) {
    for (const std::string& line : lines) {
        const std::string part = line + "\n";
        if (!line.empty() && count_occurrences(text, part) == 1) {
            return "<<<<<<< FIND\n" + part + "=======\n" + part + ">>>>>>> REPLACE\n";
        }
    }
    error = "the text has no non-empty line that occurs once, so no block can stand for no change";
    return std::nullopt;
}

// ---- corpus mode ----

// A program state as it is and converted.
struct ConvertedState {
    std::string before;
    std::string after;
};
using ConvertedStates = std::map<std::string, ConvertedState>;  // by project name

struct WriteItem {
    fs::path path;
    std::string before;  // as read (\r\n as \n)
    std::string after;
};

// Everything computed in memory: the files to write and the failures. Nothing is written
// before every failure is known.
struct ConversionPlan {
    std::vector<WriteItem> writes;
    std::vector<std::string> failures;

    void fail(const fs::path& path, const std::string& reason) {
        failures.push_back("failed " + display_path(path) + ": " + reason);
    }
    void queue(const fs::path& path, const std::string& before, const std::string& after) {
        if (before != after) {
            writes.push_back(WriteItem{path, before, after});
        }
    }
    std::optional<std::string> read(const fs::path& path) {
        std::optional<std::string> text = read_corpus_text(path);
        if (!text) {
            fail(path, "cannot read the file");
        }
        return text;
    }
    // `text` converted; `path` names it in the reason of a failure.
    std::optional<ConvertedState> convert(const fs::path& path, const std::string& text) {
        std::string error;
        std::optional<std::string> after =
            convert_to_canonical_named_calls(text, display_path(path), error);
        if (!after) {
            fail(path, error);
            return std::nullopt;
        }
        return ConvertedState{text, std::move(*after)};
    }
};

// The edits file `path` (text `old_edits`) rewritten so that it turns `from.after` into
// `to.after`. When neither state changed, the old edits already do and stay byte for byte.
void rewrite_edits(ConversionPlan& plan, const fs::path& path, const std::string& old_edits,
                   const ConvertedState& from, const ConvertedState& to) {
    std::string error;
    std::string edits = old_edits;
    if (from.before != from.after || to.before != to.after) {
        const std::optional<std::string> made = regenerate_edits(from.after, to.after, error);
        if (!made) {
            plan.fail(path, error);
            return;
        }
        edits = *made;
    }
    const std::optional<std::string> applied = apply_edits(from.after, edits, &error);
    if (!applied || *applied != to.after) {
        plan.fail(path, applied ? std::string("the rewritten edits do not give the converted state")
                                : "the rewritten edits do not apply: " + error);
        return;
    }
    plan.queue(path, old_edits, edits);
}

void convert_projects(const Corpus& corpus, ConversionPlan& plan, ConvertedStates& states) {
    for (const Project& project : corpus.projects) {
        const fs::path path = project.dir / "main.azr";
        const std::optional<std::string> text = plan.read(path);
        const std::optional<ConvertedState> state =
            text ? plan.convert(path, *text) : std::nullopt;
        if (state) {
            plan.queue(path, state->before, state->after);
            states.emplace(project.name, *state);
        }
    }
}

void convert_task(const Task& task, const ConvertedStates& states, ConversionPlan& plan) {
    if (task.kind != "brownfield") {
        const fs::path path = task.dir / "ref" / "main.azr";
        const std::optional<std::string> text = plan.read(path);
        const std::optional<ConvertedState> state =
            text ? plan.convert(path, *text) : std::nullopt;
        if (state) {
            plan.queue(path, state->before, state->after);
        }
        return;
    }
    const auto from = states.find(*task.project);
    if (from == states.end()) {
        return;  // the project failed and is reported
    }
    const fs::path path = task.dir / "ref" / "main.azr.edits";
    const std::optional<std::string> edits = plan.read(path);
    if (!edits) {
        return;
    }
    std::string error;
    const std::optional<std::string> original = apply_edits(from->second.before, *edits, &error);
    if (!original) {
        plan.fail(path, error);
        return;
    }
    if (const std::optional<ConvertedState> to = plan.convert(path, *original)) {
        rewrite_edits(plan, path, *edits, from->second, *to);
    }
}

// state_0 is the project's program, state_k is state_{k-1} with step k's edits applied; each
// is converted and each step's edits rewritten to lead from converted state_{k-1} to state_k.
void convert_chain(const Chain& chain, const ConvertedStates& states, ConversionPlan& plan) {
    const auto project = states.find(chain.project);
    if (project == states.end()) {
        return;
    }
    ConvertedState state = project->second;
    for (const ChainStep& step : chain.steps) {
        const fs::path path = step.task.dir / "ref" / "main.azr.edits";
        std::string error;
        const std::optional<std::string> original =
            apply_step(state.before, step, Lang::azri, &error);
        if (!original) {
            plan.fail(path, error);
            return;
        }
        const std::optional<ConvertedState> next = plan.convert(path, *original);
        if (!next) {
            return;
        }
        rewrite_edits(plan, path, step.edits_for(Lang::azri), state, *next);
        state = *next;
    }
}

// Writes every text; when one cannot be written, puts back what was there (best effort) and
// returns the failure line.
std::optional<std::string> write_all(const std::vector<WriteItem>& writes) {
    std::vector<std::string> originals;
    for (const WriteItem& item : writes) {
        const std::optional<std::string> raw = read_file(item.path);
        if (!raw) {
            return "failed " + display_path(item.path) + ": cannot read the file";
        }
        originals.push_back(*raw);
    }
    for (std::size_t index = 0; index < writes.size(); ++index) {
        if (write_file(writes[index].path, writes[index].after)) {
            continue;
        }
        for (std::size_t back = 0; back <= index; ++back) {
            static_cast<void>(write_file(writes[back].path, originals[back]));
        }
        return "failed " + display_path(writes[index].path) +
               ": cannot write the file (the files written before it were put back)";
    }
    return std::nullopt;
}

// ---- file mode ----

// The first line is `// expect:` and names AZ-E0107 or AZ-E0108.
bool call_form_is_subject(std::string_view text) {
    const std::string_view first = text.substr(0, text.find('\n'));
    return first.starts_with("// expect:") && (first.find("AZ-E0107") != std::string_view::npos ||
                                              first.find("AZ-E0108") != std::string_view::npos);
}

// Converts one file; the line to print, and `failed` set when it failed.
std::string convert_one_file(const fs::path& file, bool& failed) {
    const std::string shown = display_path(file);
    const std::optional<std::string> text = read_corpus_text(file);
    if (!text) {
        failed = true;
        return "failed " + shown + ": cannot read the file";
    }
    if (call_form_is_subject(*text)) {
        return "skipped " + shown + ": call form is the subject";
    }
    std::string error;
    const std::optional<std::string> converted =
        convert_to_canonical_named_calls(*text, shown, error);
    if (!converted) {
        failed = true;
        return "failed " + shown + ": " + error;
    }
    if (*converted == *text) {
        return "unchanged " + shown;
    }
    if (!write_file(file, *converted)) {
        failed = true;
        return "failed " + shown + ": cannot write the file";
    }
    return "converted " + shown;
}

}  // namespace

std::optional<std::string> convert_to_canonical_named_calls(std::string_view text,
                                                            std::string_view name,
                                                            std::string& error) {
    std::optional<std::string> converted = convert_to_named_calls(text, name, error);
    if (!converted || *converted == text) {
        return converted;
    }
    const std::string file(name);
    if (convert_findings(name, *converted).layout) {
        std::optional<std::string> laid_out = formatter_layout(name, *converted);
        if (!laid_out) {
            error = "cannot lay out " + file + " canonically: the converted text does not parse";
            return std::nullopt;
        }
        converted = std::move(laid_out);
    }
    const ConvertFindings after = convert_findings(name, *converted);
    if (after.call_form || after.layout) {
        error = "cannot convert " + file + " to named calls: the converted text still has " +
                std::string(after.call_form ? fix_code : layout_code);
        return std::nullopt;
    }
    return converted;
}

std::optional<std::string> regenerate_edits(std::string_view before, std::string_view after,
                                            std::string& error) {
    const std::optional<EditLines> a = edit_lines(before, "the text before", error);
    const std::optional<EditLines> b = a ? edit_lines(after, "the text after", error) : std::nullopt;
    if (!b) {
        return std::nullopt;
    }
    if (*a == *b) {
        return identity_block(*a, std::string(before), error);
    }
    const std::optional<std::vector<LineHunk>> hunks = diff_hunks(*a, *b, error);
    if (!hunks) {
        return std::nullopt;
    }
    std::string edits;
    for (const LineHunk& hunk : *hunks) {
        const std::optional<std::string> block = edit_block(*a, *b, hunk, error);
        if (!block) {
            return std::nullopt;
        }
        edits += edits.empty() ? "" : "\n";
        edits += *block;
    }
    return edits;
}

int convert_calls_files(const std::vector<fs::path>& files, std::ostream& out) {
    bool failed = false;
    for (const fs::path& file : files) {
        out << convert_one_file(file, failed) << '\n';
    }
    return failed ? 1 : 0;
}

int convert_calls_corpus(const fs::path& root, std::ostream& out) {
    std::vector<std::string> errors;
    const std::optional<Corpus> corpus = load_corpus(root, &errors);
    std::vector<Chain> chains;
    if (corpus) {
        chains = load_chains(root, *corpus, &errors);
    }
    if (!corpus || !errors.empty()) {
        for (const std::string& error : errors) {
            out << "failed " << error << '\n';
        }
        return 1;
    }
    ConversionPlan plan;
    ConvertedStates states;
    convert_projects(*corpus, plan, states);
    for (const Task& task : corpus->tasks) {
        convert_task(task, states, plan);
    }
    for (const Chain& chain : chains) {
        convert_chain(chain, states, plan);
    }
    if (plan.failures.empty()) {
        if (const std::optional<std::string> reason = write_all(plan.writes)) {
            plan.failures.push_back(*reason);
        }
    }
    if (!plan.failures.empty()) {
        for (const std::string& failure : plan.failures) {
            out << failure << '\n';
        }
        return 1;
    }
    for (const WriteItem& item : plan.writes) {
        out << "converted " << display_path(item.path) << '\n';
    }
    out << plan.writes.size() << " files converted\n";
    return 0;
}

int convert_calls_command(std::span<const std::string_view> args, std::ostream& out,
                          std::string& usage_reason) {
    if (args.empty()) {
        usage_reason = "convert-calls needs <file.azr>... or --corpus <root>";
        return 2;
    }
    if (args.front() == "--corpus") {
        if (args.size() != 2) {
            usage_reason = "convert-calls --corpus needs exactly one <root>";
            return 2;
        }
        return convert_calls_corpus(utf8_path(args[1]), out);
    }
    std::vector<fs::path> files;
    for (const std::string_view arg : args) {
        if (arg.starts_with("--")) {
            usage_reason = "unknown option '" + std::string(arg) +
                           "' (convert-calls takes <file.azr>... or --corpus <root>)";
            return 2;
        }
        files.push_back(utf8_path(arg));
    }
    return convert_calls_files(files, out);
}

}  // namespace azri::ai
