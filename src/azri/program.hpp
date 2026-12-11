#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "azri/ast.hpp"
#include "azri/diag.hpp"
#include "azri/resolve.hpp"
#include "azri/source.hpp"
#include "azri/typecheck.hpp"

// The program loader (modules, M1: Docs/specs/2026-12-08-azri-modules-m1.md D1,
// D4, D5). A program is the root file plus every file it reaches through `use`,
// all in the root's directory: `use Ledger` names `ledger.azr`, the inverse of
// the AZ-E0106 stem rule (`WordCount` is `word_count.azr`). Each module is read,
// lexed and parsed once. The loader reports, with the lexical and syntax codes
// of the same stage:
// - AZ-E0207 at the module name of a `use` line whose file does not exist (or
//   cannot be read) in the directory, or exists only under another letter case
//   (`Tally.azr` for `use Tally`), on every platform alike; the fix is the
//   single module file of the directory whose name is within edit distance 2.
//   The directory is listed once, up to 4096 entries; a larger one gives no
//   listing, so neither a fix nor a case variant then;
// - AZ-E0209 at the `use` line that closes a cycle (a module using itself
//   included); the message lists the cycle's modules in order.
// A root without `use` lines reads nothing from disk.
namespace azri {

inline constexpr std::size_t no_module = static_cast<std::size_t>(-1);

// One module of a program, with the results of every stage that ran on it.
struct ProgramModule {
    // The module name: the root's from its `module` line (else its file name),
    // every other one as its first `use` line spells it.
    std::string name;
    // The root's SourceFile belongs to the caller; the others to `owned_source`.
    const SourceFile* source = nullptr;
    std::unique_ptr<SourceFile> owned_source;
    std::unique_ptr<ast::File> file;
    // Per entry of `file->uses`: the index of the used module, or no_module when
    // its file could not be read.
    std::vector<std::size_t> uses;
    // Every diagnostic of this file, in report order (render_text sorts them).
    std::vector<Diagnostic> diagnostics;
    std::unique_ptr<ResolvedProgram> resolved;
    std::unique_ptr<TypedProgram> typed;
};

struct Program {
    std::vector<ProgramModule> modules;  // [0] is the root, the others in load order
    std::vector<std::size_t> order;      // dependencies first, the root last

    bool has_errors() const;
};

// Loads the program rooted at `root`, which must outlive the result. Module
// files are read from the directory part of `root.path()`, spelled the same way.
Program load_program(const SourceFile& root);

// Where load_program takes module files from when they are not the disk's
// (M1-4): `azri mcp` passes its workspace view, so staged text is loaded and every
// module path stays as the root path spells it. `read` keeps read_source_file's
// contract. `list` gives the regular file names of the directory `prefix` (the
// root path up to its last `/`, empty for the current directory), or nothing
// when that directory cannot be listed to its end within `limit` entries.
struct ModuleFiles {
    std::function<std::optional<std::string>(const std::string& path, std::string& text)> read;
    std::function<std::optional<std::vector<std::string>>(const std::string& prefix,
                                                          std::size_t limit)>
        list;
};

// load_program with the module files of `files`.
Program load_program(const SourceFile& root, const ModuleFiles& files);

// The file name of module `module` (D1, D7): `Ledger` is `ledger.azr` and
// `WordCount` is `word_count.azr`, the inverse of the AZ-E0106 stem rule.
std::string module_file_name(std::string_view module);

// The one-module program of `source` (which must outlive it): its `use` lines
// are parsed and kept, never followed (`check_source`, reference §8.1).
Program single_file_program(const SourceFile& source);

// Everything up to and including the last separator of `path`, as written: the
// prefix every module file of the program is read under.
std::string module_directory_prefix(const std::string& path);

// The regular file names of the directory `prefix` as the loader lists them (up to
// 4096 entries), or nothing when that directory cannot be listed to its end. The
// module graph cache repeats the loader's file-name checks with it.
std::optional<std::vector<std::string>> list_module_directory(const std::string& prefix);

// Reads the whole file `path` as bytes into `text`; returns the reason when it
// cannot (reference §8.3), for example `no such file`.
std::optional<std::string> read_source_file(const std::string& path, std::string& text);

}  // namespace azri
