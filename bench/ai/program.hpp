#pragma once

// The program of a project in one language (Docs/measurements/2026-12-07-p3.md,
// Method, "Programs and cases" and "Corpus"). A project holds, per language,
// exactly one of two forms:
//
//   one-file form   <p>/main.<ext>
//   directory form  <p>/<lang>/ holding plain-named files: azri .azr, python .py,
//                   cpp .cpp and .hpp; the entry main.<ext> is one of them
//
// A brownfield task or a chain step changes a directory-form program through
// ref/<lang>/<file>.edits (edit blocks on an existing file) and
// ref/<lang>/<file>.new (a whole new file), applied in name order. Every build,
// session and saved program goes through the functions here, so validate, test,
// run and the chains cannot disagree on what the program is.

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "lang.hpp"

namespace azri::ai {

// The line bounds of gates 1 and 9: a one-file program has at most 2000 lines, a
// directory-form program at most 12000 over all its files.
inline constexpr std::size_t max_one_file_lines = 2000;
inline constexpr std::size_t max_directory_lines = 12000;

enum class ProgramForm { one_file, directory };

// A program's files by plain name; the map keeps them in name order.
using ProgramFiles = std::map<std::string, std::string>;

struct Program {
    ProgramForm form = ProgramForm::one_file;
    ProgramFiles files{};
};

// "(.azr)", "(.py)" or "(.cpp, .hpp)": the extensions a failure line names.
std::string_view program_extensions(Lang lang);

// A plain name (no `/`, `\`, `:` or `..`, not empty) with one of the language's
// extensions: .azr; .py; .cpp or .hpp.
bool is_program_file(Lang lang, std::string_view name);

// Reads the program of `lang` from the project directory `dir`: main.<ext> or the
// directory <lang>/. Each problem is appended to `errors` as "<path>: <reason>"
// and gives nullopt:
//   <dir>/main.<ext>: missing              (neither form)
//   <dir>/<lang>: both forms present (<lang>/ and main.<ext>)
//   <dir>/<lang>/main.<ext>: missing       (the directory form's entry)
//   <dir>/<lang>/<f>: not a <lang> program file (<extensions>)
//   <dir>/<lang>/<f>: not a plain file     (a subdirectory or another entry)
// Text is read with each \r\n replaced by \n, like the rest of the corpus.
std::optional<Program> read_program(const std::filesystem::path& dir, Lang lang,
                                    std::vector<std::string>& errors);

// The plain names, in name order, of the regular files in `dir` that are program
// files of `lang` (is_program_file). This is the program of a build directory, a
// session workspace and an evaluation copy.
std::vector<std::string> list_program_files(const std::filesystem::path& dir, Lang lang);

// The program files of `lang` in `dir` (list_program_files) as bytes; nullopt when
// one cannot be read.
std::optional<ProgramFiles> read_program_files(const std::filesystem::path& dir, Lang lang);

// The program of a session (a workspace) in `form`: the one file main.<ext> in the
// one-file form, every program file (read_program_files) in the directory form. An
// empty map when there is no program; nullopt when a regular file it holds cannot be
// read. The hidden evaluation grades exactly this, and a chain step saves and carries
// exactly this, so a file outside the form is neither graded nor carried.
std::optional<ProgramFiles> read_session_program(const std::filesystem::path& dir, Lang lang,
                                                 ProgramForm form);

// Writes every file into the existing directory `dir`; the reason when one cannot be
// written, else nullopt.
std::optional<std::string> write_program_files(const ProgramFiles& files,
                                               const std::filesystem::path& dir);

// Removes every program file of `lang` (list_program_files) from `dir`.
void remove_program_files(const std::filesystem::path& dir, Lang lang);

// Lines over all files (count_lines of each, summed).
std::size_t program_lines(const ProgramFiles& files);

// The .azr files of `files` with more than `limit` lines, in name order, with their
// line counts. Only .azr files are ever listed.
std::vector<std::pair<std::string, std::size_t>> azr_files_over(const ProgramFiles& files,
                                                                 std::size_t limit);

// One file of a reference in directory form: ref/<lang>/<file>.edits or .new.
struct FileChange {
    std::string file{};            // the program file it changes or creates
    bool creates = false;          // .new: a whole new file; .edits: edit blocks
    std::string text{};            // the new file's text or the edit blocks
    std::filesystem::path path{};  // the reference file, for reports
};

// The changes of <ref>/<lang>/, in name order. A regular entry of 0 bytes is skipped,
// whatever its name: it is treated as absent, neither a change nor an error (a card
// sandbox creates every listed path as an empty file). A non-empty `.edits` without a
// block is still refused later by apply_changes ("no edit block"). Each problem is appended to `errors`
// as "<path>: <reason>" and gives nullopt:
//   <ref>/<lang>: missing
//   <ref>/<lang>/<f>: not a <file>.edits or <file>.new of a <lang> program file
//   <ref>/<lang>/<f>: cannot read
std::optional<std::vector<FileChange>> read_changes(const std::filesystem::path& ref, Lang lang,
                                                    std::vector<std::string>& errors);

// Why a reference did not apply: the reference file at fault and the reason.
struct ApplyFailure {
    std::filesystem::path path{};
    std::string reason{};
};

// Applies `changes` in order, each to the result of the one before:
//   .new on a file that exists        -> "<file> already exists"
//   .edits on a file that does not    -> "<file> does not exist"
//   .edits whose blocks do not apply  -> the edit-block reason (edits.hpp)
std::optional<ApplyFailure> apply_changes(ProgramFiles& files,
                                          const std::vector<FileChange>& changes);

}  // namespace azri::ai
