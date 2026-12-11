#include "azri/program.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string_view>
#include <system_error>
#include <utility>

#include "azri/lexer.hpp"
#include "azri/parser.hpp"
#include "azri/token.hpp"

namespace azri {

namespace {

namespace fs = std::filesystem;

// A Span offset is a std::uint32_t, so a larger file is reported as unreadable.
constexpr std::uintmax_t max_file_bytes = 4294967295;

// The loader lists the root's directory up to this many entries (bounded work);
// a directory with more entries yields no listing at all (see Listing).
constexpr std::size_t max_listed_entries = 4096;

// Everything up to and including the last separator of `path`, as written, so
// every module file is spelled like the root path.
std::string directory_prefix(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

void parse_into(ProgramModule& module) {
    DiagnosticSink sink;
    const std::vector<Token> tokens = lex(*module.source, sink);
    module.file = std::make_unique<ast::File>(parse(*module.source, tokens, sink));
    module.uses.assign(module.file->uses.size(), no_module);
    module.diagnostics = sink.all();
}

ProgramModule root_module(const SourceFile& source) {
    ProgramModule module;
    module.source = &source;
    parse_into(module);
    module.name = module.file->module_name ? module.file->module_name->name
                                           : module_name_for_path(source.path());
    return module;
}

// The regular files of the root's directory, as file name bytes (any extension,
// so `Tally.AZR` is a case variant too). A directory that cannot be listed to
// its end within max_listed_entries entries gives an empty listing: no AZ-E0207
// fix and no case variant then comes from it, so no result depends on the order
// the directory lists its entries in (deterministic output). Such a listing is
// not complete, and link_uses then loads no module file from it (AZ-E0207): its
// letter case cannot be checked, so a case-insensitive file system would load a
// file a case-sensitive one would not.
struct Listing {
    std::vector<std::string> files;
    bool complete = false;
};

Listing list_directory(const std::string& prefix) {
    Listing out;
    std::error_code error;
    fs::directory_iterator entry(prefix.empty() ? fs::path(".") : fs::path(prefix), error);
    std::size_t seen = 0;
    while (!error && entry != fs::directory_iterator()) {
        if (seen == max_listed_entries) {
            return Listing{};  // the cap is reached before the end
        }
        std::error_code status;
        if (entry->is_regular_file(status)) {
            const std::u8string name = entry->path().filename().u8string();
            std::string bytes;
            for (const char8_t c : name) {
                bytes += static_cast<char>(c);
            }
            out.files.push_back(std::move(bytes));
        }
        ++seen;
        entry.increment(error);
    }
    if (error) {
        return Listing{};
    }
    out.complete = true;
    return out;
}

// The module names of the listed `.azr` files.
detail::Candidates sibling_modules(const Listing& listing) {
    detail::Candidates out;
    for (const std::string& name : listing.files) {
        if (name.ends_with(".azr")) {
            detail::add_plain(out, module_name_for_path(name));
        }
    }
    return out;
}

std::string ascii_lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

// A listed file whose name differs from `file_name` in letter case only, when
// no file has exactly that name: a case-insensitive file system would read it
// and a case-sensitive one would not, so it is AZ-E0207 on every platform. Of
// several such files the first in byte order is named.
std::optional<std::string> case_variant(const Listing& listing, const std::string& file_name) {
    const std::vector<std::string>& files = listing.files;
    if (std::find(files.begin(), files.end(), file_name) != files.end()) {
        return std::nullopt;
    }
    std::optional<std::string> found;
    for (const std::string& name : files) {
        if (ascii_lower(name) == file_name && (!found || name < *found)) {
            found = name;
        }
    }
    return found;
}

Diagnostic missing_module(const ast::UseDecl& use, const std::string& file_name,
                          const std::string& reason, const Listing& listing) {
    std::optional<Fix> fix;
    if (const std::optional<std::string> candidate =
            detail::single_candidate(use.module.name, sibling_modules(listing))) {
        fix = detail::replace_fix(use.module.span, use.module.name, *candidate);
    }
    return Diagnostic{"AZ-E0207",
                      Severity::error,
                      "module `" + use.module.name + "` not found: cannot read `" + file_name +
                          "` in the directory of the root file: " + reason,
                      use.module.span,
                      {},
                      std::move(fix)};
}

// The listing `files` gives for `prefix`; complete when it gives one.
Listing listed_by(const ModuleFiles& files, const std::string& prefix) {
    std::optional<std::vector<std::string>> names = files.list(prefix, max_listed_entries);
    if (!names) {
        return Listing{};
    }
    return Listing{std::move(*names), true};
}

// Links the `use` lines of module `index`, reading and parsing each module file
// not seen before. `file_names[i]` is the file name of module i. The directory
// is listed once, at the first module file to read. `files` null: the disk.
void link_uses(Program& program, std::size_t index, const std::string& prefix,
               std::vector<std::string>& file_names, std::optional<Listing>& listing,
               const ModuleFiles* files) {
    const ast::File& file = *program.modules[index].file;
    for (std::size_t slot = 0; slot < file.uses.size(); ++slot) {
        const ast::UseDecl& use = file.uses[slot];
        if (use.module.name.empty()) {
            continue;  // the parser already reported the line
        }
        const std::string file_name = module_file_name(use.module.name);
        const auto known = std::find(file_names.begin(), file_names.end(), file_name);
        if (known != file_names.end()) {
            program.modules[index].uses[slot] =
                static_cast<std::size_t>(known - file_names.begin());
            continue;
        }
        if (!listing) {
            listing = files != nullptr ? listed_by(*files, prefix) : list_directory(prefix);
        }
        if (const std::optional<std::string> present = case_variant(*listing, file_name)) {
            program.modules[index].diagnostics.push_back(missing_module(
                use, file_name, "found " + *present + "; module files are lower snake case",
                *listing));
            continue;
        }
        std::string text;
        const std::optional<std::string> reason = files != nullptr
                                                      ? files->read(prefix + file_name, text)
                                                      : read_source_file(prefix + file_name, text);
        if (reason) {
            program.modules[index].diagnostics.push_back(
                missing_module(use, file_name, *reason, *listing));
            continue;
        }
        if (!listing->complete) {
            program.modules[index].diagnostics.push_back(missing_module(
                use, file_name,
                "the directory cannot be listed to its end (more than 4096 entries, or an "
                "error), so the letter case of the file name cannot be checked",
                *listing));
            continue;
        }
        ProgramModule module;
        module.name = use.module.name;
        module.owned_source = std::make_unique<SourceFile>(prefix + file_name, std::move(text));
        module.source = module.owned_source.get();
        parse_into(module);
        program.modules[index].uses[slot] = program.modules.size();
        file_names.push_back(file_name);
        program.modules.push_back(std::move(module));
    }
}

// Depth-first over the `use` lines in source order: AZ-E0209 for every `use`
// that reaches a module still on the path, and the dependency order.
class CycleWalk {
public:
    explicit CycleWalk(Program& program)
        : program_(program), state_(program.modules.size(), State::unseen) {}

    void visit(std::size_t index) {
        state_[index] = State::on_path;
        path_.push_back(index);
        for (std::size_t slot = 0; slot < program_.modules[index].uses.size(); ++slot) {
            const std::size_t next = program_.modules[index].uses[slot];
            if (next == no_module || state_[next] == State::done) {
                continue;
            }
            if (state_[next] == State::on_path) {
                report(index, slot, next);
                continue;
            }
            visit(next);
        }
        path_.pop_back();
        state_[index] = State::done;
        program_.order.push_back(index);
    }

private:
    enum class State : std::uint8_t { unseen, on_path, done };

    void report(std::size_t index, std::size_t slot, std::size_t closes) {
        std::string cycle;
        const auto from = std::find(path_.begin(), path_.end(), closes);
        for (auto it = from; it != path_.end(); ++it) {
            cycle += program_.modules[*it].name + " -> ";
        }
        cycle += program_.modules[closes].name;
        const ast::UseDecl& use = program_.modules[index].file->uses[slot];
        program_.modules[index].diagnostics.push_back(Diagnostic{
            "AZ-E0209", Severity::error, "`use` cycle: " + cycle, use.span, {}, std::nullopt});
    }

    Program& program_;
    std::vector<State> state_;
    std::vector<std::size_t> path_;
};

}  // namespace

bool Program::has_errors() const {
    return std::any_of(modules.begin(), modules.end(), [](const ProgramModule& module) {
        return std::any_of(module.diagnostics.begin(), module.diagnostics.end(),
                           [](const Diagnostic& diagnostic) {
                               return diagnostic.severity == Severity::error;
                           });
    });
}

namespace {

// `files` null: the module files come from the disk.
Program load_from(const SourceFile& root, const ModuleFiles* files) {
    Program program;
    program.modules.push_back(root_module(root));
    const std::string prefix = directory_prefix(root.path());
    std::vector<std::string> file_names{root.path().substr(prefix.size())};
    std::optional<Listing> listing;  // listed at the first module file to read
    for (std::size_t index = 0; index < program.modules.size(); ++index) {
        link_uses(program, index, prefix, file_names, listing, files);
    }
    CycleWalk walk(program);
    walk.visit(0);
    return program;
}

}  // namespace

Program load_program(const SourceFile& root) { return load_from(root, nullptr); }

Program load_program(const SourceFile& root, const ModuleFiles& files) {
    return load_from(root, &files);
}

std::string module_file_name(std::string_view module) {
    std::string out;
    for (const char c : module) {
        if (c >= 'A' && c <= 'Z') {
            if (!out.empty()) {
                out += '_';
            }
            out += static_cast<char>(c - 'A' + 'a');
        } else {
            out += c;
        }
    }
    return out + ".azr";
}

std::string module_directory_prefix(const std::string& path) { return directory_prefix(path); }

std::optional<std::vector<std::string>> list_module_directory(const std::string& prefix) {
    Listing listing = list_directory(prefix);
    if (!listing.complete) {
        return std::nullopt;
    }
    return std::move(listing.files);
}

Program single_file_program(const SourceFile& source) {
    Program program;
    program.modules.push_back(root_module(source));
    program.order.push_back(0);
    return program;
}

std::optional<std::string> read_source_file(const std::string& name, std::string& text) {
    const fs::path path(name);
    std::error_code error;
    const fs::file_status status = fs::status(path, error);
    if (status.type() == fs::file_type::not_found) {
        return std::string("no such file");
    }
    if (error) {
        return std::string("cannot access the file");
    }
    if (!fs::is_regular_file(status)) {
        return std::string("not a regular file");
    }
    const std::uintmax_t size = fs::file_size(path, error);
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

}  // namespace azri
