// Guards of the compact language reference Docs/reference/azri-compact.md
// (Docs/specs/2026-12-08-azri-compact-reference.md §3): every built-in name is
// listed in it as inline code, and every `azri` fence is a complete module that
// passes the front end. The byte budget is in reference_budget_test.cpp.

#include <cctype>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <doctest.h>

#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/source.hpp"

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
// one of its reserved words); and src/azri/typecheck_builtins.cpp: method_list
// and the type-qualified operations of static_signature. A new built-in needs a
// line in azri-compact.md and an entry here.
const std::vector<std::string_view>& builtin_names() {
    static const std::vector<std::string_view> names{
        // built-in types
        "Int32", "Int64", "UInt64", "Float64", "Bool", "String", "Unit", "Option", "Result",
        "Vector", "Own", "Shared", "Ref", "Mut", "ExitCode", "IoError",
        // reserved type names and constructors
        "Weak", "Raw", "Mutex", "Some", "None", "Ok", "Error",
        // built-in functions
        "checked_add", "checked_sub", "checked_mul", "checked_div", "checked_rem", "checked_neg",
        "wrapping_add", "wrapping_sub", "wrapping_mul", "wrapping_neg", "print", "print_error",
        "read_text_file", "write_text_file", "args", "panic", "is_ascii_digit", "is_ascii_letter",
        "is_ascii_space",
        // methods
        "to_string", "length", "slice", "byte_at", "concat", "clone", "to_int32", "to_int64",
        "to_uint64", "to_float64", "push", "pop", "is_some", "is_none", "is_ok", "is_error",
        "ok_or", "map_error", "name", "raw", "split", "join", "contains", "starts_with",
        "ends_with", "find", "trim",
        // type-qualified operations
        "from", "checked_from", "round_from", "empty", "create",
        // keywords
        "module", "fn", "entry", "struct", "enum", "type", "semantic", "test", "case", "expect",
        "let", "mut", "ref", "move", "if", "else", "while", "for", "in", "match", "return", "try",
        "requires", "ensures", "effects", "true", "false",
        // reserved words
        "break", "continue", "loop", "hole", "unsafe", "interface", "impl", "async", "await", "as",
        "pub", "use", "import", "self", "const", "static", "where"};
    return names;
}

// The bodies of the ```azri fences, each paired with its first line number.
struct Fence {
    std::size_t line;
    std::string body;
};

std::vector<Fence> azri_fences(const std::string& text) {
    std::vector<Fence> fences;
    std::istringstream lines(text);
    std::string line;
    std::size_t number = 0;
    bool inside = false;
    Fence current{0, {}};
    while (std::getline(lines, line)) {
        ++number;
        if (!inside && line == "```azri") {
            inside = true;
            current = Fence{number, {}};
        } else if (inside && line == "```") {
            inside = false;
            fences.push_back(current);
        } else if (inside) {
            current.body += line + "\n";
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

// Every `azri` fence of `file` is a complete module that passes the front end under `options`.
void check_fences(const char* file, const azri::CheckOptions& options) {
    const std::string text = doc_text(file);
    const std::vector<Fence> fences = azri_fences(text);
    // A text without an azri fence has nothing to check; fragments live in inline code.
    for (const Fence& fence : fences) {
        const azri::SourceFile source(stem_of(fence.body) + ".azr", fence.body);
        const azri::CheckResult checked = azri::check_source(source, options);
        for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
            CHECK_MESSAGE(diagnostic.severity != azri::Severity::error,
                          (std::string(file) + " azri fence at line " +
                           std::to_string(fence.line) + ": " + diagnostic.code + " " +
                           diagnostic.message));
        }
        CHECK_FALSE(checked.has_errors());
    }
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        lines.push_back(line);
    }
    return lines;
}

// A variant reference is a copy of azri-compact.md that changes only the call rule
// (the §2 bullet on call arguments) and the built-in signatures (§4).
void check_copy_of_compact(const char* variant) {
    const std::vector<std::string> base = lines_of(doc_text("azri-compact.md"));
    const std::vector<std::string> copy = lines_of(doc_text(variant));
    REQUIRE(base.size() == copy.size());
    std::size_t types_start = base.size();
    std::size_t types_end = base.size();
    for (std::size_t i = 0; i < base.size(); ++i) {
        if (base[i] == "## 4. Types") {
            types_start = i;
        } else if (base[i] == "## 5. Static semantics") {
            types_end = i;
        }
    }
    REQUIRE(types_start < types_end);
    std::size_t changed = 0;
    for (std::size_t i = 0; i < base.size(); ++i) {
        if (base[i] == copy[i]) {
            continue;
        }
        ++changed;
        const bool call_rule = base[i].rfind("- User functions and `Own<T>.create`", 0) == 0;
        const bool signatures = i > types_start && i < types_end;
        CHECK_MESSAGE((call_rule || signatures),
                      (std::string(variant) + " line " + std::to_string(i + 1) +
                       " differs outside the call rule and the built-in signatures"));
    }
    CHECK(changed > 0);
}

}  // namespace

TEST_CASE("azri-compact.md lists every keyword, reserved word, type, constructor and built-in as inline code") {
    check_inline_code("azri-compact.md");
}

TEST_CASE("every azri fence of azri-compact.md passes parse, resolve and type check") {
    check_fences("azri-compact.md", azri::CheckOptions{});
}

TEST_CASE("azri-compact-named-all.md lists every built-in as inline code and its fences pass under named-all") {
    check_inline_code("azri-compact-named-all.md");
    check_fences("azri-compact-named-all.md", azri::CheckOptions{azri::CallRule::named_all});
}

TEST_CASE("azri-compact-optional-names.md lists every built-in as inline code and its fences pass under optional-names") {
    check_inline_code("azri-compact-optional-names.md");
    check_fences("azri-compact-optional-names.md",
                 azri::CheckOptions{azri::CallRule::optional_names});
}

TEST_CASE("the two variant references differ from azri-compact.md only in the call rule and built-in signatures") {
    check_copy_of_compact("azri-compact-named-all.md");
    check_copy_of_compact("azri-compact-optional-names.md");
}
