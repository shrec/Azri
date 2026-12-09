// The call-rule arms of the AI benchmark (call_rule.hpp).

#include "call_rule.hpp"

#include <cstddef>
#include <cstdlib>
#include <system_error>
#include <utility>

#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/source.hpp"
#include "files.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view fix_code = "AZ-E0107";

}  // namespace

std::optional<std::string_view> arm_call_rule(Arm arm) {
    if (arm == Arm::azri_named_all) {
        return std::string_view("named-all");
    }
    if (arm == Arm::azri_optional_names) {
        return std::string_view("optional-names");
    }
    return std::nullopt;
}

Environment arm_environment(Arm arm) {
    Environment environment;
    if (const std::optional<std::string_view> rule = arm_call_rule(arm)) {
        environment.emplace_back(std::string(call_rule_variable), std::string(*rule));
    }
    return environment;
}

Toolchain run_toolchain(Arm arm, const Toolchain& tools) {
    Toolchain own = tools;
    own.environment = arm_environment(arm);
    return own;
}

azri::CheckOptions arm_check_options(Arm arm) {
    azri::CheckOptions options;
    if (const std::optional<std::string_view> name = arm_call_rule(arm)) {
        if (const std::optional<azri::CallRule> rule = azri::parse_call_rule(*name)) {
            options.call_rule = *rule;
        }
    }
    return options;
}

std::optional<std::string> inherited_call_rule_error() {
    if (std::getenv(call_rule_variable.data()) == nullptr) {  // a literal: NUL-terminated
        return std::nullopt;
    }
    return std::string(call_rule_variable) +
           " is set in the environment of azri_ai_bench: unset it, because run sets it for the "
           "children of the call-rule arms only and the other arms must not inherit a rule";
}

std::optional<std::string> convert_to_named_calls(std::string_view text, std::string_view name,
                                                  std::string& error) {
    const azri::CheckOptions options = arm_check_options(Arm::azri_named_all);
    const std::string file(name);
    const std::size_t cap = text.size() + 1;
    std::string current(text);
    for (std::size_t applied = 0;; ++applied) {
        const azri::SourceFile source(file, current);
        const azri::CheckResult checked = azri::check_source(source, options);
        const azri::Diagnostic* fixable = nullptr;
        const azri::Diagnostic* unfixable = nullptr;
        for (const azri::Diagnostic& diagnostic : checked.diagnostics) {
            if (diagnostic.code != fix_code) {
                continue;
            }
            if (!diagnostic.fix) {
                unfixable = unfixable == nullptr ? &diagnostic : unfixable;
            } else if (fixable == nullptr) {
                fixable = &diagnostic;
            }
        }
        if (fixable == nullptr) {
            if (unfixable == nullptr) {
                return current;
            }
            error = "cannot convert " + file + " to named calls: " + std::string(fix_code) +
                    " without a fix remains at line " +
                    std::to_string(source.location(unfixable->span.start).line) + ": " +
                    unfixable->message;
            return std::nullopt;
        }
        if (applied >= cap) {
            error = "cannot convert " + file + " to named calls: " + std::string(fix_code) +
                    " fixes still remain after " + std::to_string(cap) + " rounds";
            return std::nullopt;
        }
        std::string next = azri::apply_fix(current, *fixable->fix);
        if (next == current) {
            error = "cannot convert " + file + " to named calls: the fix of " +
                    std::string(fix_code) + " at line " +
                    std::to_string(source.location(fixable->span.start).line) + " changes nothing";
            return std::nullopt;
        }
        current = std::move(next);
    }
}

std::optional<std::string> convert_start_program(Arm arm, const fs::path& program) {
    std::error_code ignored;
    if (arm != Arm::azri_named_all || !fs::exists(program, ignored)) {
        return std::nullopt;
    }
    const std::string shown = path_utf8(program);
    const std::optional<std::string> text = read_file(program);
    if (!text) {
        return "cannot read the starting code " + shown + " to convert it to named calls";
    }
    std::string error;
    const std::optional<std::string> converted = convert_to_named_calls(*text, shown, error);
    if (!converted) {
        return error;
    }
    if (*converted != *text && !write_file(program, *converted)) {
        return "cannot write the converted starting code " + shown;
    }
    return std::nullopt;
}

}  // namespace azri::ai
