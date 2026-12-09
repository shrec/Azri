#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "azri/typecheck_internal.hpp"

// Argument lists: the form (AZ-E0107), then the count (AZ-E0308), then the names
// (AZ-E0108); one code per call. There is one call rule, `named-all`: every call
// of a user function, built-in function, built-in method or string method names
// its arguments in declaration order (Docs/plans/2026-12-09-azri-r1-3-named-all.md).

namespace azri::typecheck_detail {

namespace {

constexpr std::size_t no_skip = std::numeric_limits<std::size_t>::max();

}  // namespace

bool Checker::check_arg_shape(const std::vector<ast::Arg>& args,
                              const std::vector<ParamSig>& params, const ast::Expr& call,
                              const std::string& callee) {
    // The first argument written without its name.
    const ast::Arg* wrong = nullptr;
    for (const ast::Arg& arg : args) {
        if (!arg.name.has_value()) {
            wrong = &arg;
            break;
        }
    }
    if (wrong != nullptr) {
        std::optional<Fix> fix;
        if (args.size() == params.size()) {
            Fix add{"add the parameter names", {}};
            bool fits = true;
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (args[i].name) {
                    fits = fits && args[i].name->name == params[i].name;
                } else if (args[i].value) {
                    const std::uint32_t at = args[i].value->span.start;
                    add.edits.push_back(TextEdit{Span{at, at}, params[i].name + ": "});
                }
            }
            if (fits) {
                fix = std::move(add);
            }
        }
        report("AZ-E0107",
               "positional argument where named ones are required: `" + callee +
                   "` takes named arguments",
               wrong->span, std::move(fix));
        return false;
    }
    if (args.size() != params.size()) {
        report("AZ-E0308",
               "wrong number of arguments: `" + callee + "` takes " +
                   std::to_string(params.size()) + ", found " + std::to_string(args.size()),
               call.span);
        return false;
    }
    if (args.empty()) {
        return true;
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i].name->name != params[i].name) {
            std::vector<Span> spans;
            std::vector<std::string> names;
            for (const ast::Arg& arg : args) {
                spans.push_back(arg.span);
                names.push_back(arg.name->name);
            }
            report("AZ-E0108",
                   "named arguments missing, unknown, duplicated or out of order: `" + callee +
                       "` expects " + name_list(params),
                   args[i].name->span, reorder_fix(spans, names, params));
            return false;
        }
    }
    return true;
}

void Checker::check_arg_values(const std::vector<ast::Arg>& args,
                               const std::vector<ParamSig>& params, bool shape_ok,
                               std::size_t skip) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i == skip) {
            continue;
        }
        const ast::Arg& arg = args[i];
        const ParamSig* target = nullptr;
        if (shape_ok && i < params.size()) {
            target = &params[i];
        } else if (arg.name) {
            for (const ParamSig& candidate : params) {
                if (candidate.name == arg.name->name) {
                    target = &candidate;
                    break;
                }
            }
        } else if (i < params.size()) {
            target = &params[i];
        }
        if (target != nullptr) {
            check_value(arg.value, target->type);
        } else {
            expr_ptr(arg.value, &error_);
        }
    }
}

bool Checker::check_args(const std::vector<ast::Arg>& args, const std::vector<ParamSig>& params,
                         const ast::Expr& call, const std::string& callee) {
    const bool shape_ok = check_arg_shape(args, params, call, callee);
    check_arg_values(args, params, shape_ok, no_skip);
    return shape_ok;
}

// Reorders the written items into declaration order when the name set matches
// exactly (AZ-E0108, AZ-E0109); needs the source bytes.
std::optional<Fix> Checker::reorder_fix(const std::vector<Span>& spans,
                                        const std::vector<std::string>& names,
                                        const std::vector<ParamSig>& params) const {
    if (source_ == nullptr || names.size() != params.size() || spans.size() != names.size()) {
        return std::nullopt;
    }
    std::vector<std::size_t> written(params.size(), no_skip);
    for (std::size_t i = 0; i < names.size(); ++i) {
        std::size_t slot = no_skip;
        for (std::size_t j = 0; j < params.size(); ++j) {
            if (params[j].name == names[i]) {
                slot = j;
                break;
            }
        }
        if (slot == no_skip || written[slot] != no_skip) {
            return std::nullopt;
        }
        written[slot] = i;
    }
    Fix fix{"reorder to declaration order", {}};
    for (std::size_t j = 0; j < params.size(); ++j) {
        if (written[j] != j) {
            fix.edits.push_back(TextEdit{spans[j], text_of(spans[written[j]])});
        }
    }
    if (fix.edits.empty()) {
        return std::nullopt;
    }
    return fix;
}

}  // namespace azri::typecheck_detail
