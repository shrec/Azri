#include "azri/workspace_detail.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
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
#include "azri/hash.hpp"
#include "azri/lexer.hpp"
#include "azri/module_interface.hpp"
#include "azri/parser.hpp"
#include "azri/program.hpp"
#include "azri/token.hpp"

namespace azri::workspace_detail {

namespace fs = std::filesystem;

FileState scan(const std::string& file, std::string text) {
    FileState state;
    state.hash = hash16(text);
    state.source = std::make_unique<SourceFile>(file, std::move(text));
    DiagnosticSink sink;
    const std::vector<Token> tokens = lex(*state.source, sink);
    const ast::File tree = parse(*state.source, tokens, sink);
    state.checked.diagnostics = sink.all();
    if (sink.has_errors()) {
        return state;
    }
    state.parses = true;
    state.items = outline(*state.source, tree);
    state.module_name = tree.module_name ? tree.module_name->name : std::string();
    for (const ast::UseDecl& use : tree.uses) {
        if (!use.module.name.empty()) {
            state.uses.push_back(use.module.name);
        }
    }
    state.declares_pub = std::any_of(tree.items.begin(), tree.items.end(),
                                     [](const ast::Item& item) { return item.is_pub; });
    return state;
}

FileState analyze(const std::string& file, std::string text, const CheckOptions& options) {
    FileState state = scan(file, std::move(text));
    if (state.parses && !state.module_root()) {
        state.checked = check_source(*state.source, options);
    }
    return state;
}

bool ProgramCheck::has_errors() const {
    return std::any_of(modules.begin(), modules.end(), [](const CheckedModule& module) {
        return std::any_of(module.diagnostics.begin(), module.diagnostics.end(),
                           [](const Diagnostic& diagnostic) {
                               return diagnostic.severity == Severity::error;
                           });
    });
}

// A segment ending in `.` or a space is refused as well: Windows drops those
// characters, so `.. ` would name the parent there. So is a control byte (below
// 0x20, NUL included, or 0x7F): a NUL would cut the path short in the operating
// system, and no workspace file needs one.
bool valid_path(std::string_view path) {
    const auto control = [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte < 0x20 || byte == 0x7F;
    };
    if (!path.ends_with(".azr") || path.find_first_of("\\:") != std::string_view::npos ||
        std::any_of(path.begin(), path.end(), control)) {
        return false;
    }
    std::size_t start = 0;
    while (true) {
        const std::size_t slash = path.find('/', start);
        const std::string_view segment =
            path.substr(start, slash == std::string_view::npos ? slash : slash - start);
        if (segment.empty() || segment == "." || segment == ".." || segment.back() == '.' ||
            segment.back() == ' ') {
            return false;
        }
        if (slash == std::string_view::npos) {
            return true;
        }
        start = slash + 1;
    }
}

fs::path native(const fs::path& root, std::string_view file) {
    return root / fs::path(std::u8string(file.begin(), file.end()));
}

// A path that does not resolve (the status lookup reports not found) or names no
// regular file is missing; any other error of the lookup makes it unreadable.
// `is_regular_file(path, error)` alone cannot tell them apart: it sets `error`
// for a path that does not exist as well.
Disk read_disk(const fs::path& path) {
    std::error_code error;
    const fs::file_status status = fs::status(path, error);
    if (status.type() == fs::file_type::not_found) {
        return {DiskState::missing, {}};
    }
    if (error) {
        return {DiskState::unreadable, {}};
    }
    if (!fs::is_regular_file(status)) {
        return {DiskState::missing, {}};
    }
    const std::uintmax_t size = fs::file_size(path, error);
    if (error) {
        return {DiskState::unreadable, {}};
    }
    if (size > kMaxFileBytes) {
        return {DiskState::too_large, {}};
    }
    std::ifstream in(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in.is_open() || in.bad()) {
        return {DiskState::unreadable, {}};
    }
    return {DiskState::present, std::move(bytes)};
}

std::string diagnostics_text(const FileState& state) {
    return render_text(*state.source, state.checked.diagnostics);
}

Reply refuse(const std::string& prefix, const std::string& reason, const std::string& details) {
    return Reply{false, prefix + "refused: " + reason + "\n" + details};
}

std::string changed_items(const FileState* old, const FileState& now) {
    std::string out;
    for (const OutlineItem& item : now.items) {
        const OutlineItem* before = old != nullptr ? find_item(old->items, item.address) : nullptr;
        if (before == nullptr || before->hash != item.hash) {
            out += outline_line(item);
            out += '\n';
        }
    }
    return out;
}

namespace {

// The directory part of a workspace path, its last `/` included; empty at the root.
std::string directory_part(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

// `<kind> <name>` -> the interface lines of each `pub` item of `state`, joined;
// empty for a file that does not parse.
std::map<std::string, std::string> pub_signatures(const FileState& state) {
    std::map<std::string, std::string> out;
    if (!state.parses) {
        return out;
    }
    DiagnosticSink sink;
    const std::vector<Token> tokens = lex(*state.source, sink);
    const ast::File tree = parse(*state.source, tokens, sink);
    for (const PubItem& item : pub_items(*state.source, tree)) {
        std::string text;
        for (const std::string& line : item.lines) {
            text += line + "\n";
        }
        out[item.kind + " " + item.name] = std::move(text);
    }
    return out;
}

// The fn, struct, enum or type item named `name`.
const OutlineItem* declared_item(const std::vector<OutlineItem>& items, std::string_view name) {
    for (const OutlineItem& item : items) {
        if (item.name == name && item.kind != "module" && item.kind != "test") {
            return &item;
        }
    }
    return nullptr;
}

// `file -> ... -> target` through `uses_of`: a shortest chain, the first found in
// the order of each file's `use` lines; empty when `file` does not reach `target`.
// Bounded by the listed files: each is queued once.
std::string use_chain(const std::string& file, const std::string& target,
                      const std::map<std::string, std::vector<std::string>>& uses_of) {
    std::map<std::string, std::string> parent{{file, std::string()}};
    std::vector<std::string> queue{file};
    for (std::size_t at = 0; at < queue.size(); ++at) {
        const std::string current = queue[at];
        if (current == target) {
            std::string chain = current;
            for (std::string step = parent.at(current); !step.empty(); step = parent.at(step)) {
                chain = step + " -> " + chain;
            }
            return chain;
        }
        if (const auto found = uses_of.find(current); found != uses_of.end()) {
            for (const std::string& next : found->second) {
                if (parent.emplace(next, current).second) {
                    queue.push_back(next);
                }
            }
        }
    }
    return {};
}

// One `reaches <edited> through <chain>[; <changed pub items>]` text per edited
// file that `file` reaches, by path.
std::vector<std::string> reach_texts(const std::string& file, const BreakContext& context) {
    std::vector<std::string> out;
    for (const auto& edited : context.edited) {
        if (edited.first == file) {
            continue;
        }
        const std::string chain = use_chain(file, edited.first, context.uses_of);
        if (chain.empty()) {
            continue;
        }
        std::string text = "reaches " + edited.first + " through " + chain;
        const std::string changed = changed_pub_items(edited.first, context);
        if (!changed.empty()) {
            text += "; " + changed;
        }
        out.push_back(std::move(text));
    }
    return out;
}

}  // namespace

std::string changed_pub_items(const std::string& path, const BreakContext& context) {
    const FileState& now = *context.edited.at(path);
    const auto was = context.before.find(path);
    const FileState* before = was != context.before.end() ? was->second : nullptr;
    const std::map<std::string, std::string> after = pub_signatures(now);
    const std::map<std::string, std::string> earlier =
        before != nullptr ? pub_signatures(*before) : std::map<std::string, std::string>();
    std::vector<std::string> parts;
    for (const OutlineItem& item : now.items) {
        const auto found = after.find(item.kind + " " + item.name);
        if (found == after.end()) {
            continue;
        }
        const auto old = earlier.find(found->first);
        if (old == earlier.end() || old->second != found->second) {
            parts.push_back(now.module_name + "." + item.name + " is defined at " + path + ":" +
                            std::to_string(item.first_line));
        }
    }
    if (before != nullptr) {
        for (const OutlineItem& item : before->items) {
            const std::string key = item.kind + " " + item.name;
            if (earlier.count(key) != 0 && after.count(key) == 0) {
                parts.push_back(now.module_name + "." + item.name + " is no longer pub in " + path);
            }
        }
    }
    std::string out;
    for (const std::string& part : parts) {
        out += (out.empty() ? "" : ", ") + part;
    }
    return out;
}

std::string break_lines(const std::string& file, const FileState& state,
                        const std::vector<Diagnostic>& diagnostics, const BreakContext& context) {
    std::vector<std::string> spellings;
    std::map<std::string, std::string> definition_of;  // the module as spelled -> its file
    for (const std::string& use : state.uses) {
        const std::string path = directory_part(file) + module_file_name(use);
        if (context.edited.count(path) != 0) {
            spellings.push_back(use);
            definition_of[use] = path;
        }
    }
    std::set<std::uint32_t> lines;
    for (const Diagnostic& diagnostic : diagnostics) {
        if (diagnostic.severity == Severity::error) {
            lines.insert(state.source->location(diagnostic.span.start).line);
        }
    }
    std::map<std::uint32_t, std::vector<std::string>> named;  // error line -> its definitions
    for (const QualifiedUse& use : qualified_uses(*state.source, spellings)) {
        if (lines.count(use.line) == 0) {
            continue;
        }
        const std::string& definition = definition_of.at(use.module);
        const OutlineItem* item = declared_item(context.edited.at(definition)->items, use.name);
        std::string text = use.module + "." + use.name +
                           (item != nullptr ? " is defined at " + definition + ":" +
                                                  std::to_string(item->first_line)
                                            : " is not declared in " + definition);
        std::vector<std::string>& texts = named[use.line];
        if (std::find(texts.begin(), texts.end(), text) == texts.end()) {
            texts.push_back(std::move(text));
        }
    }
    std::optional<std::vector<std::string>> reached;  // for the lines naming no edited item
    std::string out;
    for (const std::uint32_t line : lines) {
        const std::string at = "  at " + file + ":" + std::to_string(line) + ": ";
        const auto found = named.find(line);
        if (found == named.end() && !reached) {
            reached = reach_texts(file, context);
        }
        for (const std::string& text : found != named.end() ? found->second : *reached) {
            out += at + text + "\n";
        }
    }
    return out;
}

std::optional<std::string> private_item(const FileState& state, std::string_view kind,
                                        const std::string& module, const std::string& name) {
    const OutlineItem* item = nullptr;
    for (const OutlineItem& candidate : state.items) {
        if (candidate.kind == kind && candidate.name == name) {
            item = &candidate;
            break;
        }
    }
    if (item == nullptr || pub_signatures(state).count(std::string(kind) + " " + name) != 0) {
        return std::nullopt;
    }
    return "`" + module + "." + name + "` is not `pub`: module `" + module + "` keeps `" + name +
           "` private; it is declared at " + state.source->path() + ":" +
           std::to_string(item->first_line);
}

}  // namespace azri::workspace_detail
