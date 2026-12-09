// The arms of the AI benchmark (driver.hpp): their names, languages and which of
// them read the AZRI reference. Split from driver.cpp to keep both files small.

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
        break;
    }
    return "azri-compact";
}

std::optional<Arm> parse_arm(std::string_view name) {
    for (const Arm arm : known_arms) {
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
    return arm == Arm::cpp ? Lang::cpp : Lang::azri;
}

bool is_mcp_arm(Arm arm) {
    return arm == Arm::azri_mcp || arm == Arm::azri_skel;
}

bool is_azri_arm(Arm arm) {
    return arm == Arm::azri_text || arm == Arm::azri_compact || is_mcp_arm(arm);
}

const std::string& reference_text(Arm arm, const RunSettings& settings) {
    if (arm == Arm::azri_compact) {
        return settings.compact_reference;
    }
    return settings.reference;
}

}  // namespace azri::ai
