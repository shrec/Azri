// The arms of the AI benchmark (driver.hpp): their names, languages and which of
// them read the AZRI reference. Split from driver.cpp to keep both files small.

#include <algorithm>
#include <string>
#include <utility>

#include "driver.hpp"

namespace azri::ai {

std::string_view arm_name(Arm arm) {
    switch (arm) {
    case Arm::python:
        return "python";
    case Arm::cpp:
        return "cpp";
    case Arm::azri_text:
        return "azri-text";
    case Arm::azri_mcp:
        return "azri-mcp";
    case Arm::azri_skel:
        return "azri-skel";
    case Arm::azri_compact:
        return "azri-compact";
    case Arm::c:
        return "c";
    case Arm::azri_inferred:
        return "azri-inferred";  // retired: only the report names it
    case Arm::azri_named_all:
        return "azri-named-all";  // retired
    case Arm::azri_optional_names:
        break;
    }
    return "azri-optional-names";  // retired
}

std::optional<Arm> parse_run_arm(std::string_view name) {
    for (const Arm arm : known_arms) {
        if (arm_name(arm) == name) {
            return arm;
        }
    }
    return std::nullopt;
}

std::optional<Arm> parse_arm(std::string_view name) {
    if (const std::optional<Arm> arm = parse_run_arm(name)) {
        return arm;
    }
    for (const Arm arm : retired_arms) {
        if (arm_name(arm) == name) {
            return arm;
        }
    }
    return std::nullopt;
}

Lang arm_lang(Arm arm) {
    if (arm == Arm::python) {
        return Lang::python;
    }
    if (arm == Arm::c) {
        return Lang::c;
    }
    return arm == Arm::cpp ? Lang::cpp : Lang::azri;
}

std::optional<std::string> suite_only_arm_error(const std::vector<Arm>& arms, bool suites) {
    for (const Arm arm : arms) {
        if (!suites && !is_task_lang(arm_lang(arm))) {
            return "arm '" + std::string(arm_name(arm)) +
                   "' runs suites only: give --suites <id,...> (tasks and chains have no " +
                   std::string(lang_name(arm_lang(arm))) + " programs)";
        }
    }
    return std::nullopt;
}

bool is_mcp_arm(Arm arm) {
    return arm == Arm::azri_mcp || arm == Arm::azri_skel;
}

bool is_azri_arm(Arm arm) {
    return arm == Arm::azri_text || arm == Arm::azri_compact || is_mcp_arm(arm) ||
           std::find(retired_arms.begin(), retired_arms.end(), arm) != retired_arms.end();
}

const std::string& reference_text(Arm arm, const RunSettings& settings) {
    if (arm == Arm::azri_compact) {
        return settings.compact_reference;
    }
    return settings.reference;
}

// No arm sets a variable today; the retired azri-inferred was the only one.
Environment arm_environment(Arm /*arm*/) {
    return {};
}

Toolchain graded_toolchain(const Toolchain& base, Arm arm) {
    Toolchain tools = base;
    for (std::pair<std::string, std::string>& entry : arm_environment(arm)) {
        tools.environment.push_back(std::move(entry));
    }
    return tools;
}

}  // namespace azri::ai
