// Program files and their two forms (program.hpp).

#include "program.hpp"

#include <algorithm>
#include <system_error>

#include "cases.hpp"
#include "edits.hpp"
#include "files.hpp"
#include "process.hpp"
#include "tasks.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view edits_suffix = ".edits";
constexpr std::string_view new_suffix = ".new";

std::string entry_name(Lang lang) {
    return std::string(source_name(lang));
}

std::string name_of(const fs::path& path) {
    return path_utf8(path.filename());
}

// The entries of `dir` sorted by their UTF-8 names (byte order on every platform);
// nullopt when `dir` is not a directory.
std::optional<std::vector<fs::directory_entry>> sorted_entries(const fs::path& dir) {
    std::error_code error;
    if (!fs::is_directory(dir, error)) {
        return std::nullopt;
    }
    std::vector<fs::directory_entry> found;
    for (fs::directory_iterator it(dir, error); !error && it != fs::directory_iterator();
         it.increment(error)) {
        found.push_back(*it);
    }
    std::sort(found.begin(), found.end(), [](const fs::directory_entry& a, const fs::directory_entry& b) {
        return name_of(a.path()) < name_of(b.path());
    });
    return found;
}

bool regular(const fs::directory_entry& entry) {
    std::error_code error;
    return entry.is_regular_file(error);
}

// The directory form <dir>/<lang>/: every entry a program file, the entry present.
std::optional<Program> read_directory_form(const fs::path& folder, Lang lang,
                                           std::vector<std::string>& errors) {
    Program program;
    program.form = ProgramForm::directory;
    bool ok = true;
    for (const fs::directory_entry& entry : sorted_entries(folder).value_or(std::vector<fs::directory_entry>{})) {
        const std::string name = name_of(entry.path());
        if (!regular(entry)) {
            errors.push_back(display_path(entry.path()) + ": not a plain file");
            ok = false;
        } else if (!is_program_file(lang, name)) {
            errors.push_back(display_path(entry.path()) + ": not a " + std::string(lang_name(lang)) +
                             " program file " + std::string(program_extensions(lang)));
            ok = false;
        } else if (std::optional<std::string> text = read_corpus_text(entry.path())) {
            program.files.emplace(name, std::move(*text));
        } else {
            errors.push_back(display_path(entry.path()) + ": cannot read");
            ok = false;
        }
    }
    if (!program.files.contains(entry_name(lang)) && ok) {
        errors.push_back(display_path(folder / entry_name(lang)) + ": missing");
        ok = false;
    }
    if (!ok) {
        return std::nullopt;
    }
    return program;
}

}  // namespace

std::string_view program_extensions(Lang lang) {
    switch (lang) {
    case Lang::azri:
        return "(.azr)";
    case Lang::python:
        return "(.py)";
    case Lang::c:
        return "(.c, .h)";
    case Lang::cpp:
        break;
    }
    return "(.cpp, .hpp)";
}

bool is_program_file(Lang lang, std::string_view name) {
    if (!plain_file_name(name)) {
        return false;
    }
    const auto has = [name](std::string_view extension) {
        return name.size() > extension.size() && name.ends_with(extension);
    };
    switch (lang) {
    case Lang::azri:
        return has(".azr");
    case Lang::python:
        return has(".py");
    case Lang::c:
        return has(".c") || has(".h");
    case Lang::cpp:
        break;
    }
    return has(".cpp") || has(".hpp");
}

std::optional<Program> read_program(const fs::path& dir, Lang lang, std::vector<std::string>& errors) {
    const fs::path one_file = dir / entry_name(lang);
    const fs::path folder = dir / std::string(lang_name(lang));
    std::error_code error;
    const bool has_file = fs::is_regular_file(one_file, error);
    const bool has_folder = fs::is_directory(folder, error);
    if (has_file && has_folder) {
        errors.push_back(display_path(folder) + ": both forms present (" +
                         std::string(lang_name(lang)) + "/ and " + entry_name(lang) + ")");
        return std::nullopt;
    }
    if (has_folder) {
        return read_directory_form(folder, lang, errors);
    }
    if (!has_file) {
        errors.push_back(display_path(one_file) + ": missing");
        return std::nullopt;
    }
    std::optional<std::string> text = read_corpus_text(one_file);
    if (!text) {
        errors.push_back(display_path(one_file) + ": cannot read");
        return std::nullopt;
    }
    Program program;
    program.files.emplace(entry_name(lang), std::move(*text));
    return program;
}

std::vector<std::string> list_program_files(const fs::path& dir, Lang lang) {
    std::vector<std::string> names;
    for (const fs::directory_entry& entry : sorted_entries(dir).value_or(std::vector<fs::directory_entry>{})) {
        std::string name = name_of(entry.path());
        if (regular(entry) && is_program_file(lang, name)) {
            names.push_back(std::move(name));
        }
    }
    return names;
}

std::optional<ProgramFiles> read_program_files(const fs::path& dir, Lang lang) {
    ProgramFiles files;
    for (const std::string& name : list_program_files(dir, lang)) {
        std::optional<std::string> bytes = read_file(dir / utf8_path(name));
        if (!bytes) {
            return std::nullopt;
        }
        files.emplace(name, std::move(*bytes));
    }
    return files;
}

std::optional<ProgramFiles> read_session_program(const fs::path& dir, Lang lang, ProgramForm form) {
    if (form == ProgramForm::directory) {
        return read_program_files(dir, lang);
    }
    ProgramFiles files;
    const fs::path path = dir / entry_name(lang);
    std::error_code error;
    if (!fs::is_regular_file(path, error)) {
        return files;  // like list_program_files: only a regular file is a program file
    }
    std::optional<std::string> bytes = read_file(path);
    if (!bytes) {
        return std::nullopt;
    }
    files.emplace(entry_name(lang), std::move(*bytes));
    return files;
}

std::optional<std::string> write_program_files(const ProgramFiles& files, const fs::path& dir) {
    for (const auto& [name, text] : files) {
        const fs::path path = dir / utf8_path(name);
        if (!write_file(path, text)) {
            return "cannot write " + display_path(path);
        }
    }
    return std::nullopt;
}

void remove_program_files(const fs::path& dir, Lang lang) {
    for (const std::string& name : list_program_files(dir, lang)) {
        std::error_code ignored;
        fs::remove(dir / utf8_path(name), ignored);
    }
}

std::size_t program_lines(const ProgramFiles& files) {
    std::size_t lines = 0;
    for (const auto& [name, text] : files) {
        lines += count_lines(text);
    }
    return lines;
}

std::vector<std::pair<std::string, std::size_t>> azr_files_over(const ProgramFiles& files,
                                                                 std::size_t limit) {
    std::vector<std::pair<std::string, std::size_t>> over;
    for (const auto& [name, text] : files) {
        const std::size_t lines = count_lines(text);
        if (name.ends_with(".azr") && lines > limit) {
            over.emplace_back(name, lines);
        }
    }
    return over;
}

std::optional<std::vector<FileChange>> read_changes(const fs::path& ref, Lang lang,
                                                    std::vector<std::string>& errors) {
    const fs::path dir = ref / std::string(lang_name(lang));
    const std::optional<std::vector<fs::directory_entry>> entries = sorted_entries(dir);
    if (!entries) {
        errors.push_back(display_path(dir) + ": missing");
        return std::nullopt;
    }
    std::vector<FileChange> changes;
    bool ok = true;
    for (const fs::directory_entry& entry : *entries) {
        std::error_code size_error;
        if (regular(entry) && entry.file_size(size_error) == 0 && !size_error) {
            continue;  // a 0-byte entry is absent, whatever its name
        }
        const std::string name = name_of(entry.path());
        const bool creates = name.ends_with(new_suffix);
        const bool edits = name.ends_with(edits_suffix);
        const std::string file =
            name.substr(0, name.size() - (creates ? new_suffix.size() : edits ? edits_suffix.size() : 0));
        if (!regular(entry) || (!creates && !edits) || !is_program_file(lang, file)) {
            errors.push_back(display_path(entry.path()) + ": not a <file>.edits or <file>.new of a " +
                             std::string(lang_name(lang)) + " program file");
            ok = false;
            continue;
        }
        std::optional<std::string> text = read_corpus_text(entry.path());
        if (!text) {
            errors.push_back(display_path(entry.path()) + ": cannot read");
            ok = false;
            continue;
        }
        changes.push_back(FileChange{file, creates, std::move(*text), entry.path()});
    }
    if (!ok) {
        return std::nullopt;
    }
    return changes;
}

std::optional<ApplyFailure> apply_changes(ProgramFiles& files, const std::vector<FileChange>& changes) {
    for (const FileChange& change : changes) {
        const auto found = files.find(change.file);
        if (change.creates) {
            if (found != files.end()) {
                return ApplyFailure{change.path, change.file + " already exists"};
            }
            files.emplace(change.file, change.text);
            continue;
        }
        if (found == files.end()) {
            return ApplyFailure{change.path, change.file + " does not exist"};
        }
        std::string reason;
        std::optional<std::string> edited = apply_edits(found->second, change.text, &reason);
        if (!edited) {
            return ApplyFailure{change.path, reason};
        }
        found->second = std::move(*edited);
    }
    return std::nullopt;
}

}  // namespace azri::ai
