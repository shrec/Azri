// The first and repair messages of `run` (driver.hpp) and the parts other messages share
// with them (messages.hpp).

#include "messages.hpp"

#include <cstddef>
#include <utility>

#include "azri/json.hpp"
#include "files.hpp"
#include "sanitize.hpp"

namespace azri::ai {

namespace {

constexpr std::size_t build_output_limit = 8000;
constexpr std::size_t stdout_limit = 2000;
constexpr std::size_t shown_failures = 3;

constexpr std::string_view reference_intro =
    "The program is written in AZRI, a new language. Its reference follows between the lines "
    "BEGIN REFERENCE and END REFERENCE.\n";
constexpr std::string_view run_line =
    "The program is run with command-line arguments from a directory holding its input files; "
    "it writes its answer to stdout, and its exit code is checked.\n";
constexpr std::string_view text_tool_line = "Use the Read, Edit and Write tools for the source.\n";
constexpr std::string_view mcp_tool_line =
    "Read and change the program only through the azri tools (read, edit, transaction, check, "
    "test, run, explain); you have no file tools.\n";
// The azri-skel arm (Docs/measurements/2026-12-07-p3.md): azri-mcp plus the
// skeleton tool, its name in the tool line, and the templates paragraph.
constexpr std::string_view skel_tool_line =
    "Read and change the program only through the azri tools (read, edit, transaction, check, "
    "test, run, explain, skeleton); you have no file tools.\n";
constexpr std::string_view templates_paragraph =
    "Templates: for a function whose structure is routine, first write only its signature with "
    "the body `hole` and call the check tool. If that function's AZ-H0001 task lists "
    "`templates:`, call the skeleton tool with the file and the function name: it inserts "
    "tested structure and new part functions whose bodies are `hole`. Then write only those "
    "bodies. `run` and `test` refuse a program that still has a hole.\n";
constexpr std::string_view last_line =
    "Run `bash test.sh` to build the program and run the visible tests; it is the only shell "
    "command allowed, and other shell commands are refused. Stop when you are done.\n";

using message_parts::append_block;
using message_parts::join_parts;

std::string_view language_title(Lang lang) {
    switch (lang) {
    case Lang::azri:
        return "AZRI";
    case Lang::python:
        return "Python 3";
    case Lang::c:
        return "C11";
    case Lang::cpp:
        break;
    }
    return "C++23";
}

// The kind of file that is part of a directory-form program, as the first message names it.
std::string_view file_kinds(Lang lang) {
    switch (lang) {
    case Lang::azri:
        return ".azr file";
    case Lang::python:
        return ".py file";
    case Lang::c:
        return ".c and .h file";
    case Lang::cpp:
        break;
    }
    return ".cpp and .hpp file";
}

std::string args_json(const std::vector<std::string>& args) {
    Json array = Json::make_array();
    for (const std::string& arg : args) {
        array.push_back(Json::make_string(arg));
    }
    return to_json(array);
}

std::string visible_part(const std::vector<Case>& cases) {
    std::string part = "Visible tests (hidden tests check more cases):\n";
    for (const Case& item : cases) {
        part += "- " + item.name + ": args " + args_json(item.args) + "; exit " +
                std::to_string(item.exit_code) + "\n";
        for (const auto& [name, text] : item.files) {
            part += "  file " + name + ":\n";
            append_block(part, text);
        }
        part += "  stdout:\n";
        append_block(part, item.stdout_text);
    }
    return part;
}

std::string failure_block(const Case& expected, const CaseResult& actual) {
    const std::string got = actual.timed_out
                                ? "a timeout after " + std::to_string(case_timeout.count()) + " s"
                                : std::to_string(actual.exit_code);
    std::string block = "- " + actual.name + ": args " + args_json(expected.args) +
                        "; expected exit " + std::to_string(expected.exit_code) + ", got " + got +
                        "\n";
    block += "  expected stdout:\n";
    append_block(block, cut(expected.stdout_text, stdout_limit));
    block += "  actual stdout:\n";
    append_block(block, cut(actual.stdout_text, stdout_limit));
    append_sanitizer_report(block, actual);  // nothing unless a sanitizer report failed it
    return block;
}

}  // namespace

namespace message_parts {

void append_block(std::string& out, std::string_view text) {
    out += text;
    if (!text.empty() && text.back() != '\n') {
        out += '\n';
    }
}

std::string join_parts(const std::vector<std::string>& parts) {
    std::string out;
    for (const std::string& part : parts) {
        if (part.empty()) {
            continue;
        }
        if (!out.empty()) {
            out += '\n';
        }
        out += part;
    }
    return out;
}

std::string reference_part(std::string_view reference) {
    std::string part = std::string(reference_intro) + "BEGIN REFERENCE\n";
    append_block(part, reference);
    part += "END REFERENCE\n";
    return part;
}

std::vector<std::string> tool_parts(Arm arm) {
    if (arm == Arm::azri_skel) {
        return {std::string(skel_tool_line), std::string(templates_paragraph)};
    }
    return {std::string(arm == Arm::azri_mcp ? mcp_tool_line : text_tool_line)};
}

std::string build_failure_part(std::string_view build_output) {
    std::string part = "The program does not build:\n";
    append_block(part, cut(build_output, build_output_limit));
    return part;
}

}  // namespace message_parts

std::string first_message(Arm arm, const Task& task, std::string_view description,
                          std::string_view reference, const std::vector<std::string>* files) {
    const Lang lang = arm_lang(arm);
    const std::string file(source_name(lang));
    const std::string language(language_title(lang));
    std::vector<std::string> parts;
    if (is_azri_arm(arm)) {
        parts.push_back(message_parts::reference_part(reference));
    }
    if (task.kind == "brownfield" && files != nullptr && !files->empty()) {
        // A directory-form program: the files and the entry, and which files count.
        std::string list;
        for (const std::string& name : *files) {
            list += (list.empty() ? "" : ", ") + name;
        }
        const std::string_view kinds = file_kinds(lang);
        std::string part = "The current directory holds a program in " + language + ": the files " +
                           list + ", with " + file + " as the entry. Every " + std::string(kinds) +
                           " in the directory is part of the program.\n";
        append_block(part, description);
        parts.push_back(std::move(part));
    } else if (task.kind == "brownfield") {
        std::string part = "The current directory holds a program in " + language + ": " + file + ".\n";
        append_block(part, description);
        parts.push_back(std::move(part));
    } else {
        parts.push_back("Write a program in " + language + " as the single file " + file +
                        " in the current directory.\n");
    }
    parts.emplace_back(run_line);
    std::string task_part = "Task: ";
    append_block(task_part, task.prompt);
    parts.push_back(std::move(task_part));
    parts.push_back(visible_part(task.visible));
    for (std::string& part : message_parts::tool_parts(arm)) {
        parts.push_back(std::move(part));
    }
    parts.emplace_back(last_line);
    return join_parts(parts);
}

std::string repair_message(const Evaluation& evaluation, const std::vector<Case>& hidden) {
    std::vector<std::string> parts{"Hidden tests failed on your program:\n"};
    if (!evaluation.build_ok) {
        parts.push_back(message_parts::build_failure_part(evaluation.build_output));
    } else {
        std::string shown;
        std::size_t failing = 0;
        std::size_t listed = 0;
        for (std::size_t index = 0; index < evaluation.results.size() && index < hidden.size();
             ++index) {
            if (evaluation.results[index].passed) {
                continue;
            }
            ++failing;
            if (listed < shown_failures) {
                ++listed;
                shown += failure_block(hidden[index], evaluation.results[index]);
            }
        }
        parts.push_back(std::move(shown));
        if (failing > listed) {
            parts.push_back("(" + std::to_string(failing - listed) +
                            " more failing cases not shown)\n");
        }
    }
    parts.emplace_back("Fix the program. Run `bash test.sh` to check the visible tests.\n");
    return join_parts(parts);
}

}  // namespace azri::ai
