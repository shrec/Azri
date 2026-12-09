#pragma once

// Black-box test cases of the AI benchmark (Docs/plans/2026-12-07-azri-p3.md,
// Contract "Case"). A case file is a JSON array of objects with exactly the keys
// name, args, files, stdout and exit.

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace azri::ai {

struct Case {
    std::string name;
    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> files;  // plain file name, text
    std::string stdout_text;
    int exit_code = 0;
};

// Strict parse of a case file. Rejected, with a message naming the case: a
// value that is not an array of objects; a missing, unknown or wrongly typed
// key; an empty or duplicate name; a file name that is empty or contains `/`,
// `\`, `:` or `..`; an expected stdout containing `\r`; an exit code outside int.
std::optional<std::vector<Case>> parse_cases(std::string_view json, std::string* error);

std::string normalize_newlines(std::string_view text);  // \r\n -> \n

// A plain file name: not empty, and no `/`, `\`, `:` or `..` anywhere in it. The
// rule of a case's file names and of a program's file names (program.hpp).
bool plain_file_name(std::string_view name);

}  // namespace azri::ai
