// suite.json's optional "start" and the start programs (suite_start.hpp; bench/ai/README.md,
// section "Start suites"; card OWN-5).

#include "suite_start.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <system_error>

#include "cases.hpp"
#include "files.hpp"
#include "tasks.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::array<std::string_view, 2> start_keys{"step", "dir"};

// Why `start` is not an object of exactly the keys step and dir; nullopt when it is.
std::optional<std::string> start_shape_error(const Json& start) {
    if (!start.is_object()) {
        return "start " + azri::to_json(start) + " is not an object";
    }
    for (const Json::Member& member : start.members()) {
        if (std::find(start_keys.begin(), start_keys.end(), member.first) == start_keys.end()) {
            return "start: unknown key '" + member.first + "'";
        }
    }
    for (const std::string_view key : start_keys) {
        if (start.find(key) == nullptr) {
            return "start: missing key '" + std::string(key) + "'";
        }
    }
    return std::nullopt;
}

}  // namespace

bool is_plain_relative_dir(std::string_view text) {
    std::size_t begin = 0;
    while (true) {
        const std::size_t end = text.find('/', begin);
        const std::string_view part = text.substr(
            begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
        if (part == "." || !plain_file_name(part)) {
            return false;
        }
        if (end == std::string_view::npos) {
            return true;
        }
        begin = end + 1;
    }
}

std::optional<std::string> read_suite_start(const Json* start, bool local, const fs::path& problem,
                                            Suite& suite) {
    if (start == nullptr) {
        return std::nullopt;
    }
    if (!local) {  // a fetched suite has no problem directory of ours to hold start programs
        return std::string("unknown key 'start'");
    }
    if (std::optional<std::string> shape = start_shape_error(*start)) {
        return shape;
    }
    const Json& step_value = *start->find("step");
    const std::optional<std::int64_t> step = step_value.as_int64();
    if (!step) {
        return "start step " + azri::to_json(step_value) + " is not an integer";
    }
    const auto steps = static_cast<std::int64_t>(suite.steps);
    if (*step < 2 || *step > steps) {
        return "start step " + std::to_string(*step) + " is outside 2.." + std::to_string(steps);
    }
    const Json& dir_value = *start->find("dir");
    const std::optional<std::string_view> dir = dir_value.as_string();
    if (!dir) {
        return "start dir " + azri::to_json(dir_value) + " is not a string";
    }
    if (!is_plain_relative_dir(*dir)) {
        return "start dir '" + std::string(*dir) +
               "' is not a relative path of plain names joined by /";
    }
    std::error_code ignored;
    if (!fs::is_directory(problem / utf8_path(*dir), ignored)) {
        return "start directory '" + std::string(*dir) + "' does not exist in '" + suite.local +
               "'";
    }
    suite.start = SuiteStart{static_cast<std::size_t>(*step), std::string(*dir)};
    return std::nullopt;
}

std::size_t first_suite_step(const Suite& suite) {
    return suite.start ? suite.start->step : 1;
}

std::string before_start_message(const Suite& suite, std::size_t step) {
    return "step " + std::to_string(step) + " is before the start step " +
           std::to_string(first_suite_step(suite)) + " of " + suite.id;
}

fs::path suite_start_dir(const Suite& suite, const fs::path& data, Lang lang) {
    if (!suite.start) {
        return {};
    }
    return suite_problem_dir(suite, data) / utf8_path(suite.start->dir) /
           utf8_path(lang_name(lang));
}

std::optional<ProgramFiles> read_start_program(const Suite& suite, const fs::path& data,
                                               Lang lang, std::string& error) {
    const fs::path dir = suite_start_dir(suite, data, lang);
    std::error_code ignored;
    std::optional<ProgramFiles> program;
    // read_program_files reads a missing directory as an empty program: refuse it here.
    if (!dir.empty() && fs::is_directory(dir, ignored)) {
        program = read_program_files(dir, lang);
    }
    const std::string entry(source_name(lang));
    if (!program) {
        error = suite.id + ": cannot read the start program directory " + display_path(dir);
        return std::nullopt;
    }
    if (!program->contains(entry)) {
        error = suite.id + ": the start program directory " + display_path(dir) + " holds no " +
                entry;
        return std::nullopt;
    }
    return program;
}

}  // namespace azri::ai
