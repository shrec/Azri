// Guards of the compact language reference Docs/reference/azri-compact.md
// (Docs/specs/2026-12-08-azri-compact-reference.md §3): every built-in name is
// listed in it as inline code, and every `azri` fence is a complete module that
// passes the front end. Fences that follow one another with only blank lines
// between them are the modules of one program (Docs/specs/2026-12-08-azri-modules-m1.md
// M1-5): each is written to its `<stem>.azr` in a scratch directory and the first
// is the root. The byte budget is in reference_budget_test.cpp.

#include <cctype>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/program.hpp"
#include "azri/source.hpp"
#include "scratch_dir.hpp"

namespace {

// The text of `Docs/reference/<file>` without CR bytes, so a CRLF checkout reads the
// same as an LF one.
std::string doc_text(const std::string& file) {
    std::ifstream in(std::string(AZRI_SOURCE_DIR "/Docs/reference/") + file, std::ios::binary);
    REQUIRE(in.is_open());
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if (c != '\r') {
            out.push_back(c);
        }
    }
    return out;
}

// Mirrors src/azri/resolve.cpp: builtin_type_names, reserved_type_names,
// constructor_names, builtin_functions, keywords and reserved_words (`hole` is
// one of its reserved words); src/azri/typecheck_tables.cpp: method_list; and
// src/azri/typecheck_builtins.cpp: the type-qualified operations of static_signature.
// A new built-in needs a line in azri-compact.md and an entry here.
const std::vector<std::string_view>& builtin_names() {
    static const std::vector<std::string_view> names{
        // built-in types
        "Int32", "Int64", "UInt64", "Int256", "UInt256", "Float64", "Bool", "String", "Unit",
        "Option", "Result", "List", "Own", "Shared", "Ref", "Mut", "ExitCode", "IoError",
        "Dictionary", "Bytes", "ProcessResult",
        // reserved type names and constructors
        "Weak", "Raw", "Mutex", "Some", "None", "Ok", "Error",
        // built-in functions
        "checked_add", "checked_sub", "checked_mul", "checked_div", "checked_rem", "checked_neg",
        "wrapping_add", "wrapping_sub", "wrapping_mul", "wrapping_neg", "print", "print_error",
        "read_text_file", "write_text_file", "args", "panic", "is_ascii_digit", "is_ascii_letter",
        "is_ascii_space", "exit", "read_stdin", "from_code_point", "env_var", "now_unix_millis",
        "monotonic_nanos", "file_exists", "remove_file", "rename_file", "append_text_file",
        "create_dir", "list_dir", "read_file_bytes", "write_file_bytes", "append_file_bytes",
        "read_stdin_bytes", "write_stdout", "write_stderr", "run_process",
        // methods
        "to_string", "length", "slice", "byte_at", "concat", "clone", "to_int32", "to_int64",
        "to_uint64", "to_int256", "to_uint256", "to_float64", "pop", "is_some", "is_none", "is_ok",
        "is_error",
        "ok_or", "map_error", "name", "raw", "split", "join", "contains", "starts_with",
        "ends_with", "find", "trim", "insert", "remove_at", "clear", "index_of", "add",
        "contains_key", "remove", "keys", "sqrt", "floor", "ceil", "trunc", "round", "abs", "exp",
        "ln", "log10", "log2", "sin", "cos", "tan", "asin", "acos", "atan", "pow", "atan2", "rem",
        "is_nan", "is_infinite", "is_finite", "to_string_fixed", "to_string_exponent",
        "to_string_general", "code_points", "push", "to_list", "to_utf8", "to_bytes",
        "to_bits",
        // type-qualified operations
        "from", "checked_from", "round_from", "wrapping_from", "from_bits", "empty", "create",
        "from_list",
        // keywords (`hole` is listed with the reserved words, as in resolve.cpp)
        "module", "fn", "struct", "enum", "type", "let", "mut", "ref", "move", "if", "else", "while",
        "for", "in", "match", "return", "try", "requires", "ensures", "effects", "true", "false",
        "pub", "use",
        // contextual words: keywords only in their one grammar position, names elsewhere
        "entry", "test", "case", "expect", "semantic",
        // reserved words
        "break", "continue", "loop", "hole", "unsafe", "interface", "impl", "async", "await", "as",
        "import", "self", "const", "static", "where"};
    return names;
}

// The bodies of the ```azri fences, each paired with its first line number and whether only
// blank lines separate it from the fence before it (the two are modules of one program).
struct Fence {
    std::size_t line;
    std::string body;
    bool joins_previous;
};

std::vector<Fence> azri_fences(const std::string& text) {
    std::vector<Fence> fences;
    std::istringstream lines(text);
    std::string line;
    std::size_t number = 0;
    bool inside = false;
    bool only_blank_since_fence = false;
    Fence current{0, {}, false};
    while (std::getline(lines, line)) {
        ++number;
        if (!inside && line == "```azri") {
            inside = true;
            current = Fence{number, {}, only_blank_since_fence};
        } else if (inside && line == "```") {
            inside = false;
            fences.push_back(current);
            only_blank_since_fence = true;
        } else if (inside) {
            current.body += line + "\n";
        } else if (!line.empty()) {
            only_blank_since_fence = false;
        }
    }
    return fences;
}

// `module WordCount` is checked as word_count.azr (reference §5.1).
std::string stem_of(const std::string& body) {
    constexpr std::string_view prefix = "module ";
    std::string name;
    if (body.rfind(prefix, 0) == 0) {
        for (std::size_t i = prefix.size();
             i < body.size() && std::isalnum(static_cast<unsigned char>(body[i])) != 0; ++i) {
            name.push_back(body[i]);
        }
    }
    std::string stem;
    for (const char c : name) {
        if (std::isupper(static_cast<unsigned char>(c)) != 0) {
            if (!stem.empty()) {
                stem.push_back('_');
            }
            stem.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else {
            stem.push_back(c);
        }
    }
    return stem.empty() ? "missing_module" : stem;
}

// Every built-in name is listed in `file` as inline code.
void check_inline_code(const char* file) {
    const std::string text = doc_text(file);
    REQUIRE_FALSE(text.empty());
    for (const std::string_view name : builtin_names()) {
        const std::string inline_code = "`" + std::string(name) + "`";
        CHECK_MESSAGE(text.find(inline_code) != std::string::npos,
                      (std::string(file) + " has no inline code " + inline_code));
    }
}

// One program of consecutive fences: each body is written to `<stem>.azr` in a scratch
// directory and the first is the root, checked with its `use` lines followed. Every
// diagnostic of every module of the program must be below error severity.
void check_program_fences(const char* file, const std::vector<const Fence*>& group) {
    const azri_test::ScratchDir scratch("reference_compact_test");
    std::string root_path;
    for (const Fence* fence : group) {
        const std::filesystem::path path = scratch.path() / (stem_of(fence->body) + ".azr");
        REQUIRE_FALSE(std::filesystem::exists(path));
        std::ofstream out(path, std::ios::binary);
        REQUIRE(out.is_open());
        out << fence->body;
        if (root_path.empty()) {
            root_path = path.generic_string();
        }
    }
    const azri::SourceFile root(root_path, group.front()->body);
    const azri::Program program = azri::check_program(root, azri::CheckMode::check);
    // Each fence of the group is a module the root reaches by `use`; one it does not
    // reach would never be checked.
    CHECK_MESSAGE(program.modules.size() == group.size(),
                  (std::string(file) + " azri fence at line " +
                   std::to_string(group.front()->line) +
                   ": a fence of this program is not reached by `use` from its first fence"));
    for (const azri::ProgramModule& module : program.modules) {
        for (const azri::Diagnostic& diagnostic : module.diagnostics) {
            CHECK_MESSAGE(diagnostic.severity != azri::Severity::error,
                          (std::string(file) + " azri fence at line " +
                           std::to_string(group.front()->line) + ", module " + module.name + ": " +
                           diagnostic.code + " " + diagnostic.message));
        }
    }
    CHECK_FALSE(program.has_errors());
}

// Every `azri` fence of `file` is a complete module; fences that follow one another with only
// blank lines between them are the modules of one program, rooted at the first. Each program
// passes the front end.
void check_fences(const char* file) {
    const std::string text = doc_text(file);
    const std::vector<Fence> fences = azri_fences(text);
    // A text without an azri fence has nothing to check; fragments live in inline code.
    std::vector<std::vector<const Fence*>> programs;
    for (const Fence& fence : fences) {
        if (!fence.joins_previous || programs.empty()) {
            programs.emplace_back();
        }
        programs.back().push_back(&fence);
    }
    for (const std::vector<const Fence*>& group : programs) {
        check_program_fences(file, group);
    }
}

}  // namespace

TEST_CASE("azri-compact.md lists every keyword, reserved word, type, constructor and built-in as inline code") {
    check_inline_code("azri-compact.md");
}

TEST_CASE("every azri fence of azri-compact.md passes parse, resolve and type check") {
    check_fences("azri-compact.md");
}
