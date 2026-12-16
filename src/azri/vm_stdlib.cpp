#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <filesystem>
#endif

#include "azri/vm.hpp"

// The STD-1 built-ins of reference §4.6 that touch no file: Float64 math and
// formatting, code points, env_var and the two clocks. Machine::host_builtin
// (vm_files.cpp) runs them after popping their operands, so they live outside the
// fused loop and add no per-instruction check; the io.fs ones are file_builtin's.
namespace azri::vm_detail {

namespace {

using ir::Builtin;
using ir::Num;

// The to_string_fixed, to_string_exponent and to_string_general argument range;
// outside it they panic with the argument panic of string_slice-style range errors.
constexpr std::string_view kArgumentRange = "AZ-P0007";
constexpr std::int64_t kMaxPrecision = 1000;

double real_of(const Value& operand) {
    return view(operand).real();
}

// The one-operand <cmath> functions, float_sqrt to float_atan.
double unary_math(Builtin builtin, double x) {
    switch (builtin) {
        case Builtin::float_sqrt: return std::sqrt(x);
        case Builtin::float_floor: return std::floor(x);
        case Builtin::float_ceil: return std::ceil(x);
        case Builtin::float_trunc: return std::trunc(x);
        case Builtin::float_round: return std::round(x);
        case Builtin::float_abs: return std::fabs(x);
        case Builtin::float_exp: return std::exp(x);
        case Builtin::float_ln: return std::log(x);
        case Builtin::float_log10: return std::log10(x);
        case Builtin::float_log2: return std::log2(x);
        case Builtin::float_sin: return std::sin(x);
        case Builtin::float_cos: return std::cos(x);
        case Builtin::float_tan: return std::tan(x);
        case Builtin::float_asin: return std::asin(x);
        case Builtin::float_acos: return std::acos(x);
        case Builtin::float_atan: return std::atan(x);
        default: fault("not a one-operand Float64 built-in");
    }
}

// The digits or precision of a to_string_* call, 0..1000; else AZ-P0007 at `span`.
int precision_of(const Value& operand, Span span, std::string_view what) {
    const std::int64_t value = view(operand).integer();
    if (value < 0 || value > kMaxPrecision) {
        throw Panic{std::string(kArgumentRange),
                    std::string(what) + " " + std::to_string(value) + " outside 0..1000", span};
    }
    return static_cast<int>(value);
}

// float_pow to float_to_string_general: the receiver x, then the argument.
Value float_builtin(const ir::Instruction& in, const Value* operands) {
    const double x = real_of(operands[0]);
    switch (in.builtin) {
        case Builtin::float_pow:
            return make_float(std::pow(x, real_of(operands[1])));
        case Builtin::float_atan2:  // y.atan2(x: x): the receiver is y
            return make_float(std::atan2(x, real_of(operands[1])));
        case Builtin::float_rem:
            return make_float(std::fmod(x, real_of(operands[1])));
        case Builtin::float_is_nan:
            return make_bool(std::isnan(x));
        case Builtin::float_is_infinite:
            return make_bool(std::isinf(x));
        case Builtin::float_is_finite:
            return make_bool(std::isfinite(x));
        case Builtin::float_to_string_fixed:
            return make_string(
                format_float('f', precision_of(operands[1], in.span, "to_string_fixed digits"), x));
        case Builtin::float_to_string_exponent:
            return make_string(format_float(
                'e', precision_of(operands[1], in.span, "to_string_exponent digits"), x));
        case Builtin::float_to_string_general:
            return make_string(format_float(
                'g', precision_of(operands[1], in.span, "to_string_general precision"), x));
        default:
            fault("not a Float64 built-in");
    }
}

// The Unicode scalars of `text`. A String is UTF-8, so every sequence is complete; a
// byte that starts none would count as itself.
Value code_points(const std::string& text) {
    std::vector<Value> scalars;
    scalars.reserve(text.size());
    std::size_t index = 0;
    while (index < text.size()) {
        const auto lead = static_cast<unsigned char>(text[index]);
        std::size_t length = 1;
        std::uint32_t code = lead;
        if (lead >= 0xF0U) {
            length = 4;
            code = lead & 0x07U;
        } else if (lead >= 0xE0U) {
            length = 3;
            code = lead & 0x0FU;
        } else if (lead >= 0xC0U) {
            length = 2;
            code = lead & 0x1FU;
        }
        if (index + length > text.size()) {
            length = 1;
            code = lead;
        }
        for (std::size_t next = 1; next < length; ++next) {
            code = (code << 6U) | (static_cast<unsigned char>(text[index + next]) & 0x3FU);
        }
        scalars.push_back(make_signed(Num::int64, static_cast<std::int64_t>(code)));
        index += length;
    }
    return make_vector(std::move(scalars));
}

#ifdef _WIN32
// UTF-8 to the UTF-16 of the Windows environment, through std::filesystem as the file
// built-ins convert their paths.
std::wstring wide_text(const std::string& text) {
    std::u8string bytes;
    bytes.reserve(text.size());
    for (const char c : text) {
        bytes.push_back(static_cast<char8_t>(c));
    }
    return std::filesystem::path(bytes).wstring();
}
#endif

// env_var: the value as UTF-8; nullopt when unset, for a name no environment can hold
// (empty, `=` or NUL in it), or for a value without a UTF-8 form.
std::optional<std::string> environment_variable(const std::string& name) {
    if (name.empty() || name.find('=') != std::string::npos ||
        name.find('\0') != std::string::npos) {
        return std::nullopt;
    }
#ifdef _WIN32
    try {
        const wchar_t* value = _wgetenv(wide_text(name).c_str());
        if (value == nullptr) {
            return std::nullopt;
        }
        const std::u8string bytes = std::filesystem::path(value).u8string();
        return std::string(bytes.begin(), bytes.end());
    } catch (const std::system_error&) {
        return std::nullopt;  // a value that is no UTF-16 has no UTF-8 form
    }
#else
    const char* value = std::getenv(name.c_str());
    if (value == nullptr || !valid_utf8(value)) {
        return std::nullopt;
    }
    return std::string(value);
#endif
}

std::int64_t wall_millis() {
    const auto since = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(since).count());
}

std::int64_t steady_nanos() {
    const auto since = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(since).count());
}

Value some_text(std::optional<std::string> text) {
    return text ? make_some(make_string(std::move(*text))) : make_none();
}

}  // namespace

std::string format_float(char conversion, int precision, double value) {
    const auto print = [conversion, precision, value](char* buffer, std::size_t size) {
        if (conversion == 'f') {
            return std::snprintf(buffer, size, "%.*f", precision, value);
        }
        if (conversion == 'e') {
            return std::snprintf(buffer, size, "%.*e", precision, value);
        }
        return std::snprintf(buffer, size, "%.*g", precision, value);
    };
    const int length = print(nullptr, 0);
    if (length < 0) {
        fault("snprintf refused a Float64");
    }
    std::string text(static_cast<std::size_t>(length) + 1, '\0');
    print(text.data(), text.size());
    text.resize(static_cast<std::size_t>(length));
    return text;
}

std::optional<std::string> encode_code_point(std::int64_t code) {
    if (code < 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
        return std::nullopt;
    }
    const auto scalar = static_cast<std::uint32_t>(code);
    std::string out;
    const auto put = [&out](std::uint32_t byte) { out.push_back(static_cast<char>(byte)); };
    if (scalar < 0x80U) {
        put(scalar);
    } else if (scalar < 0x800U) {
        put(0xC0U | (scalar >> 6U));
        put(0x80U | (scalar & 0x3FU));
    } else if (scalar < 0x10000U) {
        put(0xE0U | (scalar >> 12U));
        put(0x80U | ((scalar >> 6U) & 0x3FU));
        put(0x80U | (scalar & 0x3FU));
    } else {
        put(0xF0U | (scalar >> 18U));
        put(0x80U | ((scalar >> 12U) & 0x3FU));
        put(0x80U | ((scalar >> 6U) & 0x3FU));
        put(0x80U | (scalar & 0x3FU));
    }
    return out;
}

Value stdlib_builtin(const ir::Instruction& instruction, Value* operands) {
    const Builtin builtin = instruction.builtin;
    if (builtin >= Builtin::float_sqrt && builtin <= Builtin::float_atan) {
        return make_float(unary_math(builtin, real_of(operands[0])));
    }
    if (builtin >= Builtin::float_pow && builtin <= Builtin::float_to_string_general) {
        return float_builtin(instruction, operands);
    }
    switch (builtin) {
        case Builtin::float_to_bits:  // STD-4: the binary64 bits as held, a NaN's payload kept
            return make_unsigned(std::bit_cast<std::uint64_t>(real_of(operands[0])));
        case Builtin::float_from_bits:
            return make_float(std::bit_cast<double>(view(operands[0]).natural()));
        case Builtin::from_code_point:
            return some_text(encode_code_point(view(operands[0]).integer()));
        case Builtin::string_code_points:
            return code_points(view(operands[0]).text());
        case Builtin::env_var:
            return some_text(environment_variable(view(operands[0]).text()));
        case Builtin::now_unix_millis:
            return make_signed(Num::int64, wall_millis());
        case Builtin::monotonic_nanos:
            return make_signed(Num::int64, steady_nanos());
        case Builtin::bytes_push:  // STD-2: no path, so never file_builtin's NUL check
        case Builtin::bytes_from_list:
        case Builtin::bytes_to_list:
        case Builtin::bytes_to_utf8:
            return bytes_builtin(instruction, operands);
        case Builtin::run_process:  // STD-3: its own NUL checks (vm_process.cpp)
            return process_builtin(operands[0]);
        default:
            return file_builtin(instruction, operands);
    }
}

}  // namespace azri::vm_detail
