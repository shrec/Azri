#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "azri/typecheck_internal.hpp"
#include "azri/wide_int.hpp"

// Type values, identity and capabilities (reference §4.1-§4.3), type
// expressions (AZ-E0317), literal typing (§1.4) and assignability (§4.2,
// AZ-E0301 and its fixes).

namespace azri {
namespace {

struct TagRow {
    TypeTag tag;
    std::string_view name;
    std::size_t arity;
};

constexpr std::array<TagRow, 21> builtin_types{{
    {TypeTag::int32, "Int32", 0},
    {TypeTag::int64, "Int64", 0},
    {TypeTag::uint64, "UInt64", 0},
    {TypeTag::int256, "Int256", 0},
    {TypeTag::uint256, "UInt256", 0},
    {TypeTag::float64, "Float64", 0},
    {TypeTag::boolean, "Bool", 0},
    {TypeTag::string, "String", 0},
    {TypeTag::unit, "Unit", 0},
    {TypeTag::exit_code, "ExitCode", 0},
    {TypeTag::io_error, "IoError", 0},
    {TypeTag::option, "Option", 1},
    {TypeTag::result, "Result", 2},
    {TypeTag::vector, "List", 1},
    {TypeTag::dictionary, "Dictionary", 2},
    {TypeTag::own, "Own", 1},
    {TypeTag::shared, "Shared", 1},
    {TypeTag::ref, "Ref", 1},
    {TypeTag::mut, "Mut", 1},
    {TypeTag::bytes, "Bytes", 0},  // STD-2
    {TypeTag::process_result, "ProcessResult", 0},  // STD-3
}};

enum class Capability : std::uint8_t { copy, equality };

// §4.3. A user type met again while its members are being checked is assumed
// capable: the members already on the path decide.
bool capable(const TypedProgram& typed, const Type& type, Capability capability,
             std::vector<const ast::Item*>& visiting) {
    const auto all_args = [&]() {
        for (const Type& arg : type.args) {
            if (!capable(typed, arg, capability, visiting)) {
                return false;
            }
        }
        return true;
    };
    switch (type.tag) {
    case TypeTag::error:
    case TypeTag::int32:
    case TypeTag::int64:
    case TypeTag::uint64:
    case TypeTag::int256:   // Copy and `==` as the 64-bit integers (§4.3)
    case TypeTag::uint256:
    case TypeTag::float64:
    case TypeTag::boolean:
    case TypeTag::unit:
    case TypeTag::exit_code:
    case TypeTag::io_error:
        return true;
    case TypeTag::string:
    case TypeTag::bytes:  // STD-2: as String, `==` and ordering bytewise, not copy
    case TypeTag::process_result:  // STD-3: as a struct of two Option<Int64> and two Bytes
        return capability == Capability::equality;
    case TypeTag::option:
    case TypeTag::result:
        return all_args();
    case TypeTag::vector:
    case TypeTag::dictionary:  // keys always have `==`, so it is `V` that decides
        return capability == Capability::equality && all_args();
    case TypeTag::own:
    case TypeTag::shared:
    case TypeTag::mut:
        return false;
    case TypeTag::ref:
        return capability == Capability::copy;
    case TypeTag::structure:
    case TypeTag::enumeration:
    case TypeTag::semantic: {
        for (const ast::Item* item : visiting) {
            if (item == type.item) {
                return true;
            }
        }
        const auto found = typed.members.find(type.item);
        if (found == typed.members.end()) {
            return true;
        }
        visiting.push_back(type.item);
        bool result = true;
        for (const std::optional<Type>& member : found->second) {
            if (member && !capable(typed, *member, capability, visiting)) {
                result = false;
                break;
            }
        }
        visiting.pop_back();
        return result;
    }
    }
    return false;
}

// C3: a dictionary key type other than a semantic one: `Int32`, `Int64`,
// `UInt64`, `Int256`, `UInt256`, `String`, `Bytes`, `Bool` or a payload-less enum (`ExitCode`
// and `IoError` included). The error type passes, so a reported error never causes a
// second one.
bool hashable_key(const Type& type) {
    switch (type.tag) {
    case TypeTag::error:
    case TypeTag::int32:
    case TypeTag::int64:
    case TypeTag::uint64:
    case TypeTag::int256:
    case TypeTag::uint256:
    case TypeTag::string:
    case TypeTag::bytes:  // STD-2
    case TypeTag::boolean:
    case TypeTag::exit_code:
    case TypeTag::io_error:
        return true;
    case TypeTag::enumeration: {
        const auto* decl =
            type.item != nullptr ? std::get_if<ast::EnumDecl>(&type.item->node) : nullptr;
        if (decl == nullptr) {
            return false;
        }
        for (const ast::VariantDecl& variant : decl->variants) {
            if (variant.payload) {
                return false;
            }
        }
        return true;
    }
    default:
        return false;
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Public type helpers.

bool identical(const Type& a, const Type& b) {
    if (a.tag == TypeTag::error || b.tag == TypeTag::error) {
        return false;
    }
    if (a.tag != b.tag || a.name != b.name || a.args.size() != b.args.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.args.size(); ++i) {
        if (!identical(a.args[i], b.args[i])) {
            return false;
        }
    }
    return true;
}

bool is_integer(const Type& type) {
    return type.tag == TypeTag::int32 || type.tag == TypeTag::int64 ||
           type.tag == TypeTag::uint64 || type.tag == TypeTag::int256 ||
           type.tag == TypeTag::uint256;
}

bool is_handle(const Type& type) {
    return (type.tag == TypeTag::ref || type.tag == TypeTag::mut || type.tag == TypeTag::own ||
            type.tag == TypeTag::shared) &&
           type.args.size() == 1;
}

std::string type_text(const Type& type) {
    if (type.tag == TypeTag::error) {
        return "?";
    }
    std::string out = type.name;
    if (!type.args.empty()) {
        out += '<';
        for (std::size_t i = 0; i < type.args.size(); ++i) {
            if (i != 0) {
                out += ", ";
            }
            out += type_text(type.args[i]);
        }
        out += '>';
    }
    return out;
}

std::string effects_text(EffectSet effects) {
    if (effects == 0) {
        return "none";
    }
    constexpr std::array<std::pair<Effect, std::string_view>, 5> names{{
        {Effect::io_stdout, "io.stdout"},
        {Effect::io_stderr, "io.stderr"},
        {Effect::io_fs, "io.fs"},
        {Effect::process, "process"},
        {Effect::process_spawn, "process.spawn"},  // STD-3
    }};
    std::string out;
    for (const auto& [effect, name] : names) {
        if ((effects & static_cast<EffectSet>(effect)) != 0) {
            if (!out.empty()) {
                out += ", ";
            }
            out += name;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// TypedProgram lookups and capabilities.

const Type* TypedProgram::type_of(const ast::Expr& expr) const {
    const auto found = expr_types.find(&expr);
    return found == expr_types.end() ? nullptr : &found->second;
}

const Signature* TypedProgram::call(const ast::Expr& expr) const {
    const auto found = calls.find(&expr);
    return found == calls.end() ? nullptr : &found->second;
}

const Type* TypedProgram::local_type(std::uint32_t local) const {
    return local < local_types.size() ? &local_types[local] : nullptr;
}

bool TypedProgram::is_copy(const Type& type) const {
    std::vector<const ast::Item*> visiting;
    return capable(*this, type, Capability::copy, visiting);
}

bool TypedProgram::has_equality(const Type& type) const {
    std::vector<const ast::Item*> visiting;
    return capable(*this, type, Capability::equality, visiting);
}

bool TypedProgram::is_orderable(const Type& type) {
    return is_integer(type) || type.tag == TypeTag::float64 || type.tag == TypeTag::string ||
           type.tag == TypeTag::bytes || type.tag == TypeTag::error;
}

const Type* TypedProgram::semantic_base(const Type& type) const {
    if (type.tag != TypeTag::semantic) {
        return nullptr;
    }
    const auto found = members.find(type.item);
    if (found == members.end() || found->second.empty() || !found->second.front()) {
        return nullptr;
    }
    return &*found->second.front();
}

namespace typecheck_detail {

// ---------------------------------------------------------------------------
// Type values.

Type make_type(TypeTag tag, std::vector<Type> args) {
    Type type;
    type.tag = tag;
    type.args = std::move(args);
    for (const TagRow& row : builtin_types) {
        if (row.tag == tag) {
            type.name = std::string(row.name);
        }
    }
    return type;
}

Type error_type() { return Type{}; }

// A type is in error when any part of it could not be computed.
bool is_error(const Type& type) {
    if (type.tag == TypeTag::error) {
        return true;
    }
    for (const Type& arg : type.args) {
        if (is_error(arg)) {
            return true;
        }
    }
    return false;
}

std::optional<TypeTag> builtin_tag(std::string_view name) {
    for (const TagRow& row : builtin_types) {
        if (row.name == name) {
            return row.tag;
        }
    }
    return std::nullopt;
}

std::size_t builtin_arity(TypeTag tag) {
    for (const TagRow& row : builtin_types) {
        if (row.tag == tag) {
            return row.arity;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Literal text (§1.4).

IntText parse_int_text(std::string_view text) {
    IntText out;
    unsigned base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'b')) {
        base = text[1] == 'x' ? 16 : 2;
        text.remove_prefix(2);
        out.decimal = false;
    }
    if (const std::optional<wide::UInt256> value = wide::parse_uint256_digits(text, base)) {
        out.valid = true;
        std::copy_n(value->limb, 4, out.magnitude.begin());
    }
    return out;
}

bool int_fits(const Type& type, const std::array<std::uint64_t, 4>& magnitude, bool negative) {
    const bool small = (magnitude[1] | magnitude[2] | magnitude[3]) == 0;
    const std::uint64_t low = magnitude[0];
    switch (type.tag) {
    case TypeTag::int32:
        return small && (negative ? low <= 2147483648ULL : low <= 2147483647ULL);
    case TypeTag::int64:
        return small && (negative ? low <= 9223372036854775808ULL : low <= 9223372036854775807ULL);
    case TypeTag::uint64:
        return small && !negative;
    case TypeTag::int256: {
        // Below 2^255, or exactly 2^255 when negative: -2^255 is MIN.
        const std::uint64_t sign = std::uint64_t{1} << 63;
        const bool exactly_min = magnitude[3] == sign && (magnitude[0] | magnitude[1] | magnitude[2]) == 0;
        return (magnitude[3] & sign) == 0 || (negative && exactly_min);
    }
    case TypeTag::uint256:
        return !negative;
    default:
        return false;
    }
}

Fix insertion_fix(std::string title, std::vector<std::pair<std::uint32_t, std::string>> inserts) {
    Fix fix{std::move(title), {}};
    for (auto& [at, text] : inserts) {
        fix.edits.push_back(TextEdit{Span{at, at}, std::move(text)});
    }
    return fix;
}

// ---------------------------------------------------------------------------
// Type expressions (§4.1, AZ-E0317). Each TypeExpr is resolved once, so its
// diagnostic is reported once however often it is consulted.

Type Checker::resolve_type(const ast::TypeExpr& type_expr) {
    if (const auto found = out_.type_exprs.find(&type_expr); found != out_.type_exprs.end()) {
        return found->second;
    }
    if (resolved_.count(&type_expr) != 0) {
        return error_;
    }
    resolved_[&type_expr] = true;
    Type type = resolve_type_node(type_expr);
    if (!is_error(type)) {
        out_.type_exprs[&type_expr] = type;
    }
    return type;
}

Type Checker::resolve_type_node(const ast::TypeExpr& type_expr) {
    std::vector<Type> args;
    bool args_ok = true;
    for (const ast::TypeExpr& arg : type_expr.args) {
        Type resolved = resolve_type(arg);
        args_ok = args_ok && !is_error(resolved);
        args.push_back(std::move(resolved));
    }
    const TypeBinding* binding = program_.type(type_expr);
    if (binding == nullptr && type_expr.name.name == "Vector") {
        // COL1 C1: the list type is `List`, with no alias. The fix renames only
        // the name, so the type arguments stay as written.
        report("AZ-E0201", "unresolved type `Vector`: the list type is `List`", type_expr.name.span,
               Fix{"replace `Vector` with `List`", {TextEdit{type_expr.name.span, "List"}}});
        return error_;
    }
    if (binding == nullptr) {
        // In a module of a program the resolver gives the fix (M1, §5.1).
        std::optional<Fix> fix;
        if (const auto found = program_.unresolved_type_fixes.find(&type_expr);
            found != program_.unresolved_type_fixes.end()) {
            fix = found->second;
        }
        report("AZ-E0317", "unknown type `" + type_expr.name.name + "`", type_expr.name.span,
               std::move(fix));
        return error_;
    }
    Type type = binding_type(*binding);
    const std::size_t arity = binding->kind == TypeKind::builtin ? builtin_arity(type.tag) : 0;
    if (args.size() != arity) {
        report("AZ-E0317",
               "wrong type-argument count: `" + type_expr.name.name + "` takes " +
                   std::to_string(arity) + " type argument" + (arity == 1 ? "" : "s") +
                   ", found " + std::to_string(args.size()),
               type_expr.span);
        return error_;
    }
    if (!args_ok || is_error(type)) {
        return error_;
    }
    if ((type.tag == TypeTag::own || type.tag == TypeTag::shared) &&
        args.front().tag != TypeTag::structure) {
        report("AZ-E0317",
               "broken type-argument rule: `" + type.name + "<T>` needs a struct type, found `" +
                   type_text(args.front()) + "`",
               type_expr.args.front().span);
        return error_;
    }
    // C3: a semantic key is judged by its base, read from the declaration so a
    // semantic type declared later in the file is judged the same way. A base
    // already checked (always, for a type of another module, M1) is used as is.
    const auto key_ok = [this](const Type& key) {
        if (key.tag != TypeTag::semantic) {
            return hashable_key(key);
        }
        if (const Type* base = out_.semantic_base(key)) {
            return hashable_key(*base);
        }
        const auto* decl =
            key.item != nullptr ? std::get_if<ast::TypeDecl>(&key.item->node) : nullptr;
        return decl != nullptr && hashable_key(resolve_type(decl->base));
    };
    if (type.tag == TypeTag::dictionary && !key_ok(args.front())) {
        report("AZ-E0317",
               "broken type-argument rule: the key of `Dictionary<K, V>` is `Int32`, `Int64`, "
               "`UInt64`, `Int256`, `UInt256`, `String`, `Bytes`, `Bool`, a payload-less enum or a "
               "semantic type over one of those, found `" +
                   type_text(args.front()) + "`",
               type_expr.args.front().span);
        return error_;
    }
    type.args = std::move(args);
    return type;
}

Type Checker::binding_type(const TypeBinding& binding) const {
    Type type;
    switch (binding.kind) {
    case TypeKind::builtin:
        if (const std::optional<TypeTag> tag = builtin_tag(binding.name)) {
            return make_type(*tag);
        }
        return error_;
    case TypeKind::structure:
        type.tag = TypeTag::structure;
        break;
    case TypeKind::enumeration:
        type.tag = TypeTag::enumeration;
        break;
    case TypeKind::semantic:
        type.tag = TypeTag::semantic;
        break;
    }
    type.name = binding.name;
    type.item = binding.item;
    return type;
}

Type Checker::named_type(std::string_view name) const {
    const auto found = program_.types.find(name);
    return found == program_.types.end() ? error_ : binding_type(found->second);
}

std::string Checker::text_of(Span span) const {
    return source_ == nullptr ? std::string() : std::string(source_->slice(span));
}

// ---------------------------------------------------------------------------
// Literals (§1.4). `literal` is the INT node; `whole` is the expression typed,
// the UnaryExpr of a negative constant or the literal itself.

Type Checker::int_literal(const ast::Expr& literal, const ast::Expr& whole, bool negative,
                          const Type* hint) {
    if (hint == nullptr) {
        report("AZ-E0306",
               "type of a literal or constructor cannot be determined: the integer literal has no "
               "expected type",
               whole.span);
        return error_;
    }
    if (is_error(*hint)) {
        return error_;
    }
    const IntText value = parse_int_text(text_of(literal.span));
    if (hint->tag == TypeTag::float64) {
        std::optional<Fix> fix;
        if (source_ != nullptr && value.decimal) {
            fix = insertion_fix("append `.0`", {{literal.span.end, ".0"}});
        }
        report("AZ-E0307", "integer literal where `Float64` is expected", whole.span,
               std::move(fix));
        return error_;
    }
    if (!is_integer(*hint)) {
        std::optional<Fix> fix;
        const Type* base = out_.semantic_base(*hint);
        if (source_ != nullptr && base != nullptr && is_integer(*base) && value.valid &&
            int_fits(*base, value.magnitude, negative)) {
            fix = insertion_fix("wrap in `" + hint->name + ".from`",
                                {{whole.span.start, hint->name + ".from(x: "}, {whole.span.end, ")"}});
        }
        report("AZ-E0301",
               "type mismatch: expected `" + type_text(*hint) + "`, found an integer literal",
               whole.span, std::move(fix));
        return error_;
    }
    if (source_ != nullptr) {
        if (!value.valid || !int_fits(*hint, value.magnitude, negative)) {
            report("AZ-E0305",
                   "literal out of range for its type: `" + text_of(whole.span) +
                       "` does not fit `" + type_text(*hint) + "`",
                   whole.span);
            return *hint;
        }
        // Two's complement over 256 bits; `bits` is its low 64, as before INT-2.
        wide::UInt256 bits{{value.magnitude[0], value.magnitude[1], value.magnitude[2],
                            value.magnitude[3]}};
        if (negative) {
            bits = wide::detail::negate(bits);
        }
        Constant constant;
        std::copy_n(bits.limb, 4, constant.wide.begin());
        constant.bits = bits.limb[0];
        out_.constants[&whole] = constant;
    }
    return *hint;
}

Type Checker::float_literal(const ast::Expr& literal) {
    Type type = make_type(TypeTag::float64);
    if (source_ == nullptr) {
        return type;
    }
    const std::string text = text_of(literal.span);
    const double value = std::strtod(text.c_str(), nullptr);
    if (std::isinf(value)) {
        report("AZ-E0305",
               "literal out of range for its type: `" + text + "` rounds to infinity in `Float64`",
               literal.span);
        return type;
    }
    Constant constant;
    constant.real = value;
    out_.constants[&literal] = constant;
    return type;
}

// ---------------------------------------------------------------------------
// Assignability (§4.2, §5.2): AZ-E0301 and its three fixes.

void Checker::mismatch(const ast::Expr& value, const Type& found, const Type& expected) {
    std::optional<Fix> fix;
    if (expected.tag == TypeTag::ref && expected.args.size() == 1 &&
        identical(expected.args.front(), found) && ast::is_place(value)) {
        fix = insertion_fix("insert `ref `", {{value.span.start, "ref "}});
    } else if (!std::holds_alternative<ast::TryExpr>(value.node)) {
        std::string wrapper;
        const Type* base = out_.semantic_base(expected);
        // The lossless `from`s: Int64 and Float64 from Int32, Int256 from Int32, Int64
        // and UInt64, UInt256 from UInt64 (§4.6).
        const bool narrow = found.tag == TypeTag::int32 || found.tag == TypeTag::int64 ||
                            found.tag == TypeTag::uint64;
        if (found.tag == TypeTag::int32 &&
            (expected.tag == TypeTag::int64 || expected.tag == TypeTag::float64)) {
            wrapper = expected.name;
        } else if ((expected.tag == TypeTag::int256 && narrow) ||
                   (expected.tag == TypeTag::uint256 && found.tag == TypeTag::uint64)) {
            wrapper = expected.name;
        } else if (base != nullptr && identical(*base, found)) {
            wrapper = expected.name;
        }
        if (!wrapper.empty()) {
            fix = insertion_fix("wrap in `" + wrapper + ".from`",
                                {{value.span.start, wrapper + ".from(x: "}, {value.span.end, ")"}});
        }
    }
    report("AZ-E0301",
           "type mismatch: expected `" + type_text(expected) + "`, found `" + type_text(found) +
               "`",
           value.span, std::move(fix));
}

Type Checker::check_value(const ast::ExprPtr& value, const Type& expected) {
    if (!value) {
        return error_;
    }
    Type found = expr(*value, &expected);
    if (!is_error(found) && !is_error(expected) && !identical(found, expected)) {
        mismatch(*value, found, expected);
    }
    return found;
}

// D10 (M1): a diagnostic at a call of another module's function, or at one of
// its arguments, also names the definition's `path:line`.
void Checker::report(std::string code, std::string message, Span span, std::optional<Fix> fix,
                     std::vector<Note> notes, Severity severity) {
    if (foreign_call_) {
        for (const Span& at : foreign_call_->spans) {
            if (at.start == span.start && at.end == span.end) {
                message += " (`" + foreign_call_->name + "` is declared at " +
                           foreign_call_->location + ")";
                break;
            }
        }
    }
    sink_.report(Diagnostic{std::move(code), severity, std::move(message), span, std::move(notes),
                            std::move(fix)});
}

}  // namespace typecheck_detail
}  // namespace azri
