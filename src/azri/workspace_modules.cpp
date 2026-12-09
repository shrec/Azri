// The workspace across modules (M1-4, Docs/specs/2026-12-08-azri-modules-m1.md
// D6, D8, D9, "Incremental checking"; Docs/reference/azri-mcp.md §9): the
// incremental check of a program, the D6 edit gate, the interface view and the
// `used:` lines of `explain`.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/hash.hpp"
#include "azri/index.hpp"
#include "azri/lexer.hpp"
#include "azri/module_interface.hpp"
#include "azri/outline.hpp"
#include "azri/parser.hpp"
#include "azri/program.hpp"
#include "azri/receipts.hpp"
#include "azri/token.hpp"
#include "azri/workspace.hpp"
#include "azri/workspace_detail.hpp"

namespace azri {

namespace fs = std::filesystem;

using workspace_detail::CheckedModule;
using workspace_detail::FileDiagnostics;
using workspace_detail::FileState;
using workspace_detail::GateResult;
using workspace_detail::kMaxListedEntries;
using workspace_detail::ModuleResult;
using workspace_detail::ProgramCheck;
using workspace_detail::refuse;

namespace {

// The directory part of a workspace path, its last `/` included; empty at the root.
std::string directory_of(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

bool has_error(const std::vector<Diagnostic>& diagnostics) {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [](const Diagnostic& diagnostic) {
        return diagnostic.severity == Severity::error;
    });
}

bool same(const Diagnostic& a, const Diagnostic& b) {
    return a.code == b.code && a.message == b.message && a.span.start == b.span.start &&
           a.span.end == b.span.end;
}

// Adds `found` to `into`, each diagnostic once (several programs share a module).
void merge(FileDiagnostics& into, const std::shared_ptr<const FileState>& state,
           const std::vector<Diagnostic>& found) {
    if (!into.state) {
        into.state = state;
    }
    if (into.diagnostics.empty()) {
        into.diagnostics = found;
        return;
    }
    for (const Diagnostic& diagnostic : found) {
        const auto equal = [&](const Diagnostic& other) { return same(diagnostic, other); };
        if (std::none_of(into.diagnostics.begin(), into.diagnostics.end(), equal)) {
            into.diagnostics.push_back(diagnostic);
        }
    }
}

std::string render(const FileDiagnostics& checked) {
    return checked.diagnostics.empty() ? std::string()
                                       : render_text(*checked.state->source, checked.diagnostics);
}

// `<kind> M.x`: the kind, the module and the item; nothing for any other symbol.
struct Qualified {
    std::string kind;
    std::string module;
    std::string name;
};

std::optional<Qualified> split_qualified(std::string_view symbol) {
    const std::size_t space = symbol.find(' ');
    if (space == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view name = symbol.substr(space + 1);
    const std::size_t dot = name.find('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 == name.size() ||
        name.find('.', dot + 1) != std::string_view::npos) {
        return std::nullopt;
    }
    return Qualified{std::string(symbol.substr(0, space)), std::string(name.substr(0, dot)),
                     std::string(name.substr(dot + 1))};
}

// What one program check decides per module, in `program.modules` order.
struct Plan {
    std::vector<std::string> paths;
    std::vector<std::string> interfaces;            // hash16 of pub_interface_text
    std::vector<std::vector<std::size_t>> reaches;  // every module it reaches, by path
    std::vector<std::uint64_t> keys;
    std::vector<std::shared_ptr<ModuleResult>> kept;
    std::vector<bool> recheck;
};

using KeptModules = std::map<std::pair<std::string, bool>, std::shared_ptr<ModuleResult>>;
using States = std::map<std::string, std::shared_ptr<const FileState>>;

// The incremental key of every module, and which kept results match it.
Plan plan_program(const Program& program, const States& states, const KeptModules& kept) {
    const std::size_t count = program.modules.size();
    Plan plan{std::vector<std::string>(count), std::vector<std::string>(count),
              std::vector<std::vector<std::size_t>>(count), std::vector<std::uint64_t>(count),
              std::vector<std::shared_ptr<ModuleResult>>(count), std::vector<bool>(count, true)};
    for (std::size_t index = 0; index < count; ++index) {
        const ProgramModule& module = program.modules[index];
        plan.paths[index] = module.source->path();
        plan.interfaces[index] = hash16(pub_interface_text(*module.source, *module.file));
    }
    for (const std::size_t index : program.order) {  // dependencies first
        std::set<std::size_t> reached;
        for (const std::size_t used : program.modules[index].uses) {
            if (used != no_module && used != index) {
                reached.insert(used);
                reached.insert(plan.reaches[used].begin(), plan.reaches[used].end());
            }
        }
        reached.erase(index);
        plan.reaches[index].assign(reached.begin(), reached.end());
        std::sort(plan.reaches[index].begin(), plan.reaches[index].end(),
                  [&](std::size_t a, std::size_t b) { return plan.paths[a] < plan.paths[b]; });
    }
    for (std::size_t index = 0; index < count; ++index) {
        const ProgramModule& module = program.modules[index];
        std::string text = states.at(plan.paths[index])->hash + (index == 0 ? " root " : " used ") +
                           module.name + "\n";
        for (const std::size_t other : plan.reaches[index]) {
            text += plan.paths[other] + " " + plan.interfaces[other] + "\n";
        }
        plan.keys[index] = fnv1a64(text);
        if (const auto found = kept.find({plan.paths[index], index == 0}); found != kept.end()) {
            plan.kept[index] = found->second;
        }
        const ModuleResult* result = plan.kept[index].get();
        plan.recheck[index] = !(result != nullptr && result->key == plan.keys[index] &&
                                result->file && result->resolved && result->typed &&
                                module.diagnostics.empty());
    }
    return plan;
}

// A kept module whose types point into a dependency result other than the one
// this program holds may not feed a module checked after it (its type items
// would mix two parses of one file): such a module is checked again too.
void settle_generations(const Program& program, Plan& plan) {
    const auto stale = [&](std::size_t index) {
        const std::vector<std::shared_ptr<ModuleResult>>& deps = plan.kept[index]->deps;
        return std::any_of(plan.reaches[index].begin(), plan.reaches[index].end(),
                           [&](std::size_t other) {
                               return plan.recheck[other] ||
                                      std::find(deps.begin(), deps.end(), plan.kept[other]) ==
                                          deps.end();
                           });
    };
    for (bool changed = true; changed;) {
        changed = false;
        bool later = false;  // a module after this one in the order is checked
        for (auto at = program.order.rbegin(); at != program.order.rend(); ++at) {
            if (!plan.recheck[*at] && later && stale(*at)) {
                plan.recheck[*at] = true;
                changed = true;
            }
            later = later || plan.recheck[*at];
        }
    }
}

}  // namespace

namespace workspace_detail {

std::string pub_view_text(const FileState& state) {
    if (!state.parses) {
        return render_outline(*state.source, state.items) + diagnostics_text(state);
    }
    DiagnosticSink sink;
    const std::vector<Token> tokens = lex(*state.source, sink);
    const ast::File tree = parse(*state.source, tokens, sink);
    return render_pub_view(*state.source, tree, state.items);
}

}  // namespace workspace_detail

std::shared_ptr<Workspace::Entry> Workspace::current(const std::string& file,
                                                     const Overlay& overlay, std::string& prefix,
                                                     std::optional<std::string>& refusal) {
    if (const auto found = overlay.find(file); found != overlay.end()) {
        return found->second;
    }
    if (!workspace_detail::valid_path(file)) {
        refusal = "invalid path: " + file;
        return nullptr;
    }
    prefix += sync(file, refusal);
    if (refusal) {
        return nullptr;
    }
    return view(file);
}

std::shared_ptr<const FileState> Workspace::peek(const std::string& file, const Overlay& overlay,
                                                 std::optional<std::string>* problem) const {
    if (const auto found = overlay.find(file); found != overlay.end()) {
        return found->second;
    }
    if (transaction_) {
        if (const auto staged = transaction_->files.find(file); staged != transaction_->files.end()) {
            return staged->second.entry;
        }
    }
    workspace_detail::Disk disk = workspace_detail::read_disk(workspace_detail::native(root_, file));
    if (disk.state != workspace_detail::DiskState::present) {
        if (problem != nullptr && disk.state == workspace_detail::DiskState::too_large) {
            *problem = file + " is larger than " + std::to_string(workspace_detail::kMaxFileBytes) +
                       " bytes";
        } else if (problem != nullptr && disk.state == workspace_detail::DiskState::unreadable) {
            *problem = "cannot read " + file;
        }
        return nullptr;
    }
    if (const auto cached = cache_.find(file);
        cached != cache_.end() && cached->second->hash == hash16(disk.bytes)) {
        return cached->second;
    }
    return std::make_shared<const FileState>(workspace_detail::scan(file, std::move(disk.bytes)));
}

std::optional<std::vector<std::string>> Workspace::directory_files(const std::string& directory,
                                                                   std::size_t limit,
                                                                   const Overlay& overlay) const {
    std::vector<std::string> names;
    const fs::path where = workspace_detail::native(root_, directory);
    std::error_code error;
    // A directory not on disk yet (the first file of it is being created or is
    // staged) has no disk entries; any other failure gives no listing.
    const fs::file_status status = fs::status(where, error);
    if (status.type() != fs::file_type::not_found) {
        if (error) {
            return std::nullopt;
        }
        fs::directory_iterator entry(where, error);
        std::size_t seen = 0;
        for (; !error && entry != fs::directory_iterator(); entry.increment(error)) {
            if (++seen > limit) {
                return std::nullopt;
            }
            std::error_code type_error;
            if (entry->is_regular_file(type_error)) {
                const std::u8string name = entry->path().filename().u8string();
                names.emplace_back(name.begin(), name.end());
            }
        }
        if (error) {
            return std::nullopt;
        }
    }
    const auto add = [&](const std::string& path) {
        if (directory_of(path) != directory) {
            return;
        }
        std::string name = path.substr(directory.size());
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(std::move(name));
        }
    };
    if (transaction_) {
        for (const auto& staged : transaction_->files) {
            add(staged.first);
        }
    }
    for (const auto& candidate : overlay) {
        add(candidate.first);
    }
    std::sort(names.begin(), names.end());
    return names;
}

ProgramCheck Workspace::check_root(const std::string& root, const Overlay& overlay,
                                   std::string& prefix, std::optional<std::string>& refusal) {
    ProgramCheck out;
    const std::shared_ptr<Entry> root_entry = current(root, overlay, prefix, refusal);
    if (refusal) {
        return out;
    }
    if (!root_entry) {
        refusal = "no such file: " + root;
        return out;
    }
    States states{{root, root_entry}};
    ModuleFiles files;
    files.read = [&](const std::string& path, std::string& text) -> std::optional<std::string> {
        std::optional<std::string> problem;
        const std::shared_ptr<Entry> entry = current(path, overlay, prefix, problem);
        if (problem) {
            return problem;
        }
        if (!entry) {
            return std::string("no such file");
        }
        states[path] = entry;
        text = std::string(entry->source->text());
        return std::nullopt;
    };
    files.list = [&](const std::string& directory, std::size_t limit) {
        return directory_files(directory, limit, overlay);
    };
    Program program = load_program(*root_entry->source, files);
    Plan plan = plan_program(program, states, modules_);
    settle_generations(program, plan);
    const std::size_t count = program.modules.size();
    std::vector<bool> reused(count, false);
    for (std::size_t index = 0; index < count; ++index) {
        if (plan.recheck[index]) {
            continue;
        }
        ModuleResult& kept = *plan.kept[index];
        ProgramModule& module = program.modules[index];
        module.file = std::move(kept.file);
        module.resolved = std::move(kept.resolved);
        module.typed = std::move(kept.typed);
        module.diagnostics = kept.diagnostics;
        reused[index] = true;
    }
    if (!program.has_errors()) {  // the stages after parsing start on every rechecked module
        module_checks_ +=
            static_cast<std::uint64_t>(std::count(plan.recheck.begin(), plan.recheck.end(), true));
    }
    check_loaded_program(program, CheckMode::check, reused, check_options_);
    for (const std::size_t index : program.order) {
        out.modules.push_back(CheckedModule{plan.paths[index], states.at(plan.paths[index]),
                                            program.modules[index].diagnostics});
    }
    // Every reused module gets its results back; a rechecked one is kept only
    // from a program without errors, where every stage ran on it.
    const bool clean = !program.has_errors();
    std::vector<std::shared_ptr<ModuleResult>> results(count);
    for (const std::size_t index : program.order) {
        ProgramModule& module = program.modules[index];
        if (!plan.recheck[index]) {
            ModuleResult& kept = *plan.kept[index];
            kept.file = std::move(module.file);
            kept.resolved = std::move(module.resolved);
            kept.typed = std::move(module.typed);
            results[index] = plan.kept[index];
            continue;
        }
        if (!clean) {
            continue;
        }
        auto result = std::make_shared<ModuleResult>();
        result->key = plan.keys[index];
        result->state = states.at(plan.paths[index]);
        result->file = std::move(module.file);
        result->resolved = std::move(module.resolved);
        result->typed = std::move(module.typed);
        result->diagnostics = module.diagnostics;
        for (const std::size_t other : plan.reaches[index]) {
            result->deps.push_back(results[other]);
        }
        modules_[{plan.paths[index], index == 0}] = result;
        results[index] = std::move(result);
    }
    return out;
}

std::optional<std::string> Workspace::collect(const std::string& root, const Overlay& overlay,
                                              std::map<std::string, FileDiagnostics>& into,
                                              std::string& prefix) {
    std::optional<std::string> refusal;
    const std::shared_ptr<Entry> entry = current(root, overlay, prefix, refusal);
    if (refusal || !entry) {
        return refusal;
    }
    if (!entry->module_root()) {
        merge(into[root], entry, entry->checked.diagnostics);
        return std::nullopt;
    }
    const ProgramCheck program = check_root(root, overlay, prefix, refusal);
    if (refusal) {
        return refusal;
    }
    for (const CheckedModule& module : program.modules) {
        merge(into[module.path], module.state, module.diagnostics);
    }
    return std::nullopt;
}

bool Workspace::may_have_dependents(const Overlay& edited) const {
    std::set<std::string> directories;
    for (const auto& [path, entry] : edited) {
        if (entry->declares_pub || entry->module_root()) {
            return true;
        }
        if (const auto cached = cache_.find(path);
            cached != cache_.end() && cached->second->declares_pub) {
            return true;  // a `pub` item removed or made private
        }
        directories.insert(directory_of(path));
    }
    const auto user = [&](const std::string& path, const FileState& state) {
        return state.module_root() && directories.count(directory_of(path)) != 0;
    };
    for (const auto& [path, entry] : cache_) {
        if (user(path, *entry)) {
            return true;
        }
    }
    if (transaction_) {
        for (const auto& [path, staged] : transaction_->files) {
            if (user(path, *staged.entry)) {
                return true;
            }
        }
    }
    return false;
}

std::optional<std::string> Workspace::use_graph(
    const Overlay& edited, std::map<std::string, std::vector<std::string>>& users,
    std::map<std::string, std::vector<std::string>>& uses_of) const {
    std::set<std::string> directories;
    for (const auto& candidate : edited) {
        directories.insert(directory_of(candidate.first));
    }
    for (const std::string& directory : directories) {
        const std::optional<std::vector<std::string>> names =
            directory_files(directory, kMaxListedEntries, edited);
        if (!names) {
            return "cannot list " + (directory.empty() ? std::string(".") : directory) +
                   " to its end (more than " + std::to_string(kMaxListedEntries) +
                   " entries, or an error)";
        }
        for (const std::string& name : *names) {
            const std::string path = directory + name;
            if (!workspace_detail::valid_path(path)) {
                continue;
            }
            // Fail closed: a file that cannot be read may use an edited one.
            std::optional<std::string> problem;
            const std::shared_ptr<const FileState> state = peek(path, edited, &problem);
            if (problem) {
                return problem;
            }
            if (!state) {
                continue;  // gone since the listing
            }
            for (const std::string& use : state->uses) {
                const std::string used = directory + module_file_name(use);
                users[used].push_back(path);
                uses_of[path].push_back(used);
            }
        }
    }
    return std::nullopt;
}

GateResult Workspace::gate(const Overlay& edited, std::string& prefix) {
    GateResult result;
    // The affected files: the edited ones and every file of their directories
    // that reaches one through `use` (D1: a module is a file of the same directory).
    // An edit no other file can depend on lists nothing: the path before M1.
    std::set<std::string> affected;
    std::map<std::string, std::vector<std::string>> users;  // file -> the files using it
    workspace_detail::BreakContext context;
    for (const auto& [path, entry] : edited) {
        affected.insert(path);
        context.edited[path] = entry.get();
        if (const auto cached = cache_.find(path); cached != cache_.end()) {
            context.before[path] = cached->second.get();  // the disk version the caller synced
        }
    }
    if (may_have_dependents(edited)) {
        if (std::optional<std::string> refusal = use_graph(edited, users, context.uses_of)) {
            result.refusal = std::move(refusal);
            return result;
        }
    }
    std::vector<std::string> pending(affected.begin(), affected.end());
    while (!pending.empty()) {
        const std::string path = std::move(pending.back());
        pending.pop_back();
        if (const auto found = users.find(path); found != users.end()) {
            for (const std::string& user : found->second) {
                if (affected.insert(user).second) {
                    pending.push_back(user);
                }
            }
        }
    }
    // Each affected file no affected file uses is checked as a root (its modules
    // as used modules, whose errors include those it has as a root); then any
    // affected file no program covered, as a `use` cycle leaves no such root.
    std::map<std::string, FileDiagnostics> found;
    for (const auto& [path, entry] : edited) {
        if (!entry->module_root()) {
            merge(found[path], entry, entry->checked.diagnostics);  // its own check, as before M1
        }
    }
    std::set<std::string> covered;
    const auto check = [&](const std::string& root) {
        if (std::optional<std::string> refusal = collect(root, edited, found, prefix)) {
            result.refusal = std::move(refusal);
            return false;
        }
        covered.insert(root);
        for (const auto& checked : found) {
            covered.insert(checked.first);
        }
        return true;
    };
    const auto used_in_affected = [&](const std::string& path) {
        const auto by = users.find(path);
        return by != users.end() &&
               std::any_of(by->second.begin(), by->second.end(),
                           [&](const std::string& user) { return affected.count(user) != 0; });
    };
    for (const std::string& path : affected) {
        if (!used_in_affected(path) && !check(path)) {
            return result;
        }
    }
    for (const std::string& path : affected) {
        if (covered.count(path) == 0 && !check(path)) {
            return result;
        }
    }
    for (const auto& [path, checked] : found) {
        if (!has_error(checked.diagnostics)) {
            continue;
        }
        // A file that reaches an edited one is broken by the edit; any other file
        // (an edited one, or a module of a checked program that reaches none)
        // has the error itself.
        if (edited.count(path) != 0 || affected.count(path) == 0) {
            result.erroneous.push_back(path);
            result.erroneous_text += render(checked);
        } else {
            result.broken.push_back(path);
            result.broken_text += render(checked) + workspace_detail::break_lines(
                                                        path, *checked.state,
                                                        checked.diagnostics, context);
        }
    }
    for (const auto& [path, entry] : edited) {
        const auto at = found.find(path);
        result.diagnostics[path] =
            at == found.end() ? workspace_detail::diagnostics_text(*entry) : render(at->second);
    }
    return result;
}

std::string Workspace::program_diagnostics(const std::string& file, const Overlay& overlay,
                                           std::string& prefix) {
    std::map<std::string, FileDiagnostics> found;
    if (collect(file, overlay, found, prefix)) {
        return {};  // a module file cannot be read: the commit names it
    }
    const auto at = found.find(file);
    return at == found.end() ? std::string() : render(at->second);
}

Reply Workspace::check_program_reply(const std::string& file, std::string prefix) {
    std::optional<std::string> refusal;
    const ProgramCheck program = check_root(file, {}, prefix, refusal);
    if (refusal) {
        return refuse(prefix, *refusal);
    }
    std::string text;
    for (const CheckedModule& module : program.modules) {
        std::vector<Diagnostic> found = module.diagnostics;
        if (module.path == file) {
            if (std::optional<Diagnostic> warning = receipt_warning(workspace_detail::native(root_, file))) {
                found.push_back(std::move(*warning));
            }
        }
        if (!found.empty()) {
            text += render_text(*module.state->source, found);
        }
    }
    return Reply{true, prefix + (text.empty() ? std::string("ok\n") : text)};
}

std::optional<Reply> Workspace::explain_qualified(const std::string& file, const Entry& entry,
                                                  std::string_view symbol,
                                                  const std::string& prefix) {
    const std::optional<Qualified> qualified = split_qualified(symbol);
    if (!qualified || entry.uses.empty()) {  // a file without `use` lines: as before M1
        return std::nullopt;
    }
    if (std::find(entry.uses.begin(), entry.uses.end(), qualified->module) == entry.uses.end()) {
        return refuse(prefix, "unknown symbol " + std::string(symbol) + "; " + file +
                                  " has no `use " + qualified->module + "`");
    }
    const std::string target = directory_of(file) + module_file_name(qualified->module);
    // A private item of M is not reachable as `M.x` (AZ-E0208): refused, no body shown.
    if (const std::shared_ptr<const FileState> state = peek(target, {})) {
        if (std::optional<std::string> hidden = workspace_detail::private_item(
                *state, qualified->kind, qualified->module, qualified->name)) {
            return refuse(prefix, *hidden);
        }
    }
    Reply inner = explain(target, qualified->kind + " " + qualified->name);
    if (!inner.ok) {
        return Reply{false, prefix + inner.text};
    }
    // Only `reloaded` lines precede a reply: the inner reply's go before `file <target>`.
    std::size_t start = 0;
    while (inner.text.compare(start, 9, "reloaded ") == 0) {
        const std::size_t end = inner.text.find('\n', start);
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return Reply{true, prefix + inner.text.substr(0, start) + "file " + target + "\n" +
                           inner.text.substr(start)};
}

Reply Workspace::explain_in_program(const std::string& file, std::string prefix,
                                    const Entry& entry, const OutlineItem& item) {
    std::optional<std::string> refusal;
    const ProgramCheck program = check_root(file, {}, prefix, refusal);
    if (refusal) {
        return refuse(prefix, *refusal);
    }
    const auto kept = modules_.find({file, true});
    if (program.has_errors() || kept == modules_.end() || !kept->second->file ||
        !kept->second->resolved || !kept->second->typed) {
        std::string details;
        for (const CheckedModule& module : program.modules) {
            if (has_error(module.diagnostics)) {
                details += render_text(*module.state->source, module.diagnostics);
            }
        }
        return refuse(prefix, "explain needs a file without errors", details);
    }
    const ModuleResult& result = *kept->second;
    const SymbolIndex index =
        build_index(*result.state->source, *result.file, *result.resolved, *result.typed);
    SymbolInfo bare;  // test blocks and the module line: the outline line only
    bare.address = item.address;
    const SymbolInfo* info = index.find(item.address);
    return Reply{true, prefix + render_explain(item, info != nullptr ? *info : bare) +
                           used_lines(file, entry, item, result.file.get())};
}

std::string Workspace::used_lines(const std::string& file, const Entry& entry,
                                  const OutlineItem& item, const ast::File* tree) const {
    if (item.kind == "module" || item.kind == "test") {
        return {};
    }
    const std::string directory = directory_of(file);
    const std::string own = file.substr(directory.size());
    std::vector<std::pair<std::string, std::shared_ptr<const FileState>>> users;
    // A listing cut short, or a file that cannot be read, may hide a use site: say so.
    std::optional<std::string> unknown;
    const auto names = directory_files(directory, kMaxListedEntries, {});
    if (!names) {
        unknown = "cannot list " + (directory.empty() ? std::string(".") : directory) +
                  " to its end (more than " + std::to_string(kMaxListedEntries) +
                  " entries, or an error)";
    } else {
        for (const std::string& name : *names) {
            const std::string path = directory + name;
            if (path == file || !workspace_detail::valid_path(path)) {
                continue;
            }
            std::optional<std::string> problem;
            const std::shared_ptr<const FileState> state = peek(path, {}, &problem);
            if (problem && !unknown) {
                unknown = problem;
            }
            if (state && std::any_of(state->uses.begin(), state->uses.end(),
                                     [&](const std::string& use) {
                                         return module_file_name(use) == own;
                                     })) {
                users.emplace_back(path, state);
            }
        }
    }
    if (!entry.module_root() && !entry.declares_pub && users.empty()) {
        return {};  // a file outside any program: explain as before M1
    }
    bool is_pub = false;
    if (tree != nullptr) {
        for (const ast::Item& node : tree->items) {
            if (node.span.start == item.span.start && node.span.end == item.span.end) {
                is_pub = node.is_pub;
            }
        }
    }
    if (!is_pub) {
        return "used: this file only\n";
    }
    std::vector<std::pair<std::string, std::uint32_t>> sites;
    for (const auto& [path, state] : users) {
        std::vector<std::string> spellings;
        for (const std::string& use : state->uses) {
            if (module_file_name(use) == own) {
                spellings.push_back(use);
            }
        }
        for (const QualifiedUse& use : qualified_uses(*state->source, spellings)) {
            if (use.name == item.name) {
                sites.emplace_back(path, use.line);
            }
        }
    }
    std::sort(sites.begin(), sites.end());
    sites.erase(std::unique(sites.begin(), sites.end()), sites.end());
    std::string out;
    for (const auto& [path, line] : sites) {
        out += "used: " + path + ":" + std::to_string(line) + "\n";
    }
    if (unknown) {
        out += "used: unknown: " + *unknown + "\n";
    }
    return out;
}

}  // namespace azri
