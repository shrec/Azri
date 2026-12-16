#include "azri/fix.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/json.hpp"
#include "azri/program.hpp"
#include "azri/source.hpp"

namespace azri {

namespace {

// Rule 2: these fixes pick a name within edit distance 2, a guess that can
// change what the program means.
bool is_guess(std::string_view code) {
    return code == "AZ-E0201" || code == "AZ-E0207" || code == "AZ-E0317";
}

// One fix a round may apply, with the position of its diagnostic in the text
// before that round.
struct Candidate {
    std::string code;
    std::string title;
    std::uint32_t line = 0;
    std::uint32_t column = 0;
    Fix fix;
};

// The fixes of one file selected for a round, in source order, and a copy of
// the file's text before the round (the program they came from is replaced
// while they are applied).
struct FilePlan {
    std::string path;
    std::string text;
    std::vector<Candidate> selected;
};

// The texts the fixes changed, by path; every other file is read from disk.
using Texts = std::map<std::string, std::string>;

// One check of the program and the root it points into.
struct Checked {
    std::unique_ptr<SourceFile> root;
    Program program;
    std::size_t errors = 0;
};

std::size_t count_errors(const Program& program) {
    std::size_t errors = 0;
    for (const ProgramModule& module : program.modules) {
        errors += static_cast<std::size_t>(
            std::count_if(module.diagnostics.begin(), module.diagnostics.end(),
                          [](const Diagnostic& d) { return d.severity == Severity::error; }));
    }
    return errors;
}

// The check of `azri check` (check_program) over the texts in memory: the root
// and every module file in `texts` come from there, the others from disk.
Checked check_texts(const std::string& root_path, const std::string& root_text,
                    const Texts& texts) {
    Checked checked;
    const auto root = texts.find(root_path);
    checked.root =
        std::make_unique<SourceFile>(root_path, root == texts.end() ? root_text : root->second);
    ModuleFiles files;
    files.read = [&texts](const std::string& path,
                          std::string& text) -> std::optional<std::string> {
        if (const auto found = texts.find(path); found != texts.end()) {
            text = found->second;
            return std::nullopt;
        }
        return read_source_file(path, text);
    };
    files.list = [](const std::string& prefix, std::size_t) {
        return list_module_directory(prefix);  // the loader's own listing, up to 4096 entries
    };
    checked.program = load_program(*checked.root, files);
    check_loaded_program(checked.program, CheckMode::check, {});
    checked.errors = count_errors(checked.program);
    return checked;
}

// Two edits overlap when their ranges share a byte or they start at one offset
// (two insertions there, or an insertion at the start of a replacement, have no
// order of their own).
bool edits_overlap(const TextEdit& a, const TextEdit& b) {
    return a.span.start == b.span.start ||
           (a.span.start < b.span.end && b.span.start < a.span.end);
}

bool fixes_overlap(const Fix& a, const Fix& b) {
    for (const TextEdit& x : a.edits) {
        for (const TextEdit& y : b.edits) {
            if (edits_overlap(x, y)) {
                return true;
            }
        }
    }
    return false;
}

// `text` with every fix of `fixes` applied together; they overlap nowhere, so
// their edits merged in order of start form one valid fix.
std::string apply_fixes(std::string_view text, const std::vector<const Fix*>& fixes) {
    Fix merged;
    for (const Fix* fix : fixes) {
        merged.edits.insert(merged.edits.end(), fix->edits.begin(), fix->edits.end());
    }
    std::stable_sort(merged.edits.begin(), merged.edits.end(),
                     [](const TextEdit& a, const TextEdit& b) {
                         return a.span.start < b.span.start;
                     });
    return apply_fix(text, merged);
}

// Rule 1 and 2: the error fixes of one module that change its text, in source
// order (first edit, then the diagnostic).
std::vector<Candidate> candidates_of(const ProgramModule& module) {
    const SourceFile& source = *module.source;
    std::vector<Candidate> candidates;
    for (const Diagnostic& diagnostic : module.diagnostics) {
        if (diagnostic.severity != Severity::error || !diagnostic.fix ||
            diagnostic.fix->edits.empty() || is_guess(diagnostic.code)) {
            continue;
        }
        // apply_fix returns the text unchanged for unsorted, overlapping or
        // out-of-range edits: such a fix, like one that changes nothing, is skipped.
        if (std::string_view(apply_fix(source.text(), *diagnostic.fix)) == source.text()) {
            continue;
        }
        const LineColumn at = source.location(diagnostic.span.start);
        candidates.push_back(
            Candidate{diagnostic.code, diagnostic.fix->title, at.line, at.column, *diagnostic.fix});
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) {
                         return a.fix.edits.front().span.start < b.fix.edits.front().span.start;
                     });
    return candidates;
}

// Rule 3: per file, in module order, every fix that overlaps no fix selected
// before it in that file.
std::vector<FilePlan> plan_round(const Program& program) {
    std::vector<FilePlan> plans;
    for (const ProgramModule& module : program.modules) {
        FilePlan plan{module.source->path(), std::string(module.source->text()), {}};
        for (Candidate& candidate : candidates_of(module)) {
            const bool independent =
                std::none_of(plan.selected.begin(), plan.selected.end(),
                             [&candidate](const Candidate& kept) {
                                 return fixes_overlap(kept.fix, candidate.fix);
                             });
            if (independent) {
                plan.selected.push_back(std::move(candidate));
            }
        }
        if (!plan.selected.empty()) {
            plans.push_back(std::move(plan));
        }
    }
    return plans;
}

std::string fix_line(const std::string& path, const Candidate& candidate, bool json) {
    if (json) {
        Json::Object members;
        members.emplace_back("file", Json::make_string(path));
        members.emplace_back("line", Json::make_int(candidate.line));
        members.emplace_back("column", Json::make_int(candidate.column));
        members.emplace_back("code", Json::make_string(candidate.code));
        members.emplace_back("title", Json::make_string(candidate.title));
        return to_json(Json::make_object(std::move(members))) + "\n";
    }
    return path + ":" + std::to_string(candidate.line) + ":" + std::to_string(candidate.column) +
           ": fixed " + candidate.code + " (" + candidate.title + ")\n";
}

// The state of one `azri fix` run.
class Fixer {
public:
    Fixer(const SourceFile& root, bool json)
        : root_path_(root.path()), root_text_(root.text()), json_(json) {
        current_ = check_texts(root_path_, root_text_, texts_);
    }

    // One round (rules 3 and 4); false when it applied nothing.
    bool run_round() {
        const std::vector<FilePlan> plans = plan_round(current_.program);
        if (plans.empty()) {
            return false;
        }
        Texts trial = texts_;
        for (const FilePlan& plan : plans) {
            std::vector<const Fix*> fixes;
            for (const Candidate& candidate : plan.selected) {
                fixes.push_back(&candidate.fix);
            }
            trial[plan.path] = apply_fixes(plan.text, fixes);
        }
        Checked next = check_texts(root_path_, root_text_, trial);
        if (next.errors > current_.errors) {
            return one_at_a_time(plans);
        }
        for (const FilePlan& plan : plans) {
            for (const Candidate& candidate : plan.selected) {
                record(plan, candidate);
            }
        }
        texts_ = std::move(trial);
        current_ = std::move(next);
        return true;
    }

    // Rule 5: writes each changed file once, in order of its first fix, and
    // prints the line of every fix in a file that was written.
    FixOutcome finish(const FixWriter& write, std::ostream& out) {
        FixOutcome outcome;
        std::set<std::string> unwritten;
        for (const std::string& path : order_) {
            const std::string& text = texts_.at(path);
            if (outcome.unwritable || text == originals_.at(path)) {
                // not written: after a failed write, or its fixes cancelled out
                unwritten.insert(path);
            } else if (!write(path, text)) {
                outcome.unwritable = path;
                unwritten.insert(path);
            }
        }
        for (const auto& [path, line] : lines_) {
            if (!unwritten.contains(path)) {
                out << line;
            }
        }
        outcome.root = std::move(current_.root);
        outcome.program = std::move(current_.program);
        return outcome;
    }

private:
    // Rule 4: the round raised the error count, so it is undone and its fixes
    // are applied one at a time, each kept only when the next check reports
    // fewer errors than the one before it. The texts of a file are always its
    // text before the round with the kept fixes applied, so no offset moves.
    bool one_at_a_time(const std::vector<FilePlan>& plans) {
        bool kept_any = false;
        for (const FilePlan& plan : plans) {
            std::vector<const Fix*> kept;
            for (const Candidate& candidate : plan.selected) {
                kept.push_back(&candidate.fix);
                Texts trial = texts_;
                trial[plan.path] = apply_fixes(plan.text, kept);
                Checked next = check_texts(root_path_, root_text_, trial);
                if (next.errors >= current_.errors) {
                    kept.pop_back();
                    continue;
                }
                record(plan, candidate);
                texts_ = std::move(trial);
                current_ = std::move(next);
                kept_any = true;
            }
        }
        return kept_any;
    }

    void record(const FilePlan& plan, const Candidate& candidate) {
        if (originals_.emplace(plan.path, plan.text).second) {
            order_.push_back(plan.path);
        }
        lines_.emplace_back(plan.path, fix_line(plan.path, candidate, json_));
    }

    std::string root_path_;
    std::string root_text_;
    bool json_;
    Texts texts_;                     // the current text of every changed file
    Texts originals_;                 // the text each of them had when first read
    std::vector<std::string> order_;  // the changed files, in order of their first fix
    std::vector<std::pair<std::string, std::string>> lines_;  // (file, output line)
    Checked current_;                 // the check of the current texts
};

}  // namespace

FixOutcome fix_program(const SourceFile& root, bool json, const FixWriter& write,
                       std::ostream& out) {
    Fixer fixer(root, json);
    int rounds = 0;
    while (rounds < max_fix_rounds && fixer.run_round()) {
        ++rounds;
    }
    return fixer.finish(write, out);
}

}  // namespace azri
