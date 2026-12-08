// The cells shared by the sections of the report (report_format.hpp), and the two
// statistics that report.hpp declares: the Wilson interval and the quartiles.

#include "report_format.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <system_error>
#include <vector>

#include "report.hpp"

namespace azri::ai::report_text {

std::string number(double value, int decimals) {
    std::array<char, 64> buffer{};
    const int length = std::snprintf(buffer.data(), buffer.size(), "%.*f", decimals, value);
    return std::string(buffer.data(), length > 0 ? static_cast<std::size_t>(length) : 0U);
}

std::string count_text(std::int64_t value) {
    return std::to_string(value);
}

std::string not_reported(std::int64_t n) {
    return "n=" + count_text(n) + " (< 20, not reported)";
}

std::string rate_cell(std::int64_t k, std::int64_t n) {
    if (n < min_reported) {
        return not_reported(n);
    }
    const Interval interval = wilson(k, n);
    return count_text(k) + "/" + count_text(n) + " = " +
           number(static_cast<double>(k) / static_cast<double>(n), 4) + " [" +
           number(interval.low, 4) + ", " + number(interval.high, 4) + "]";
}

std::string fraction_cell(std::int64_t k, std::int64_t n) {
    return n == 0 ? std::string("-") : count_text(k) + "/" + count_text(n);
}

bool field_error(std::string& error, std::string_view key, std::string_view wanted) {
    error = "field '" + std::string(key) + "' must be " + std::string(wanted);
    return false;
}

bool get_string(const Json& record, std::string_view key, std::string& out, std::string& error) {
    const Json* value = record.find(key);
    if (value == nullptr || !value->is_string()) {
        return field_error(error, key, "a string");
    }
    out = std::string(*value->as_string());
    return true;
}

bool get_bool(const Json& record, std::string_view key, bool& out, std::string& error) {
    const Json* value = record.find(key);
    if (value == nullptr || !value->is_bool()) {
        return field_error(error, key, "a boolean");
    }
    out = *value->as_bool();
    return true;
}

bool get_count(const Json& record, std::string_view key, std::int64_t& out, std::string& error) {
    const Json* value = record.find(key);
    const std::optional<std::int64_t> count =
        value == nullptr ? std::optional<std::int64_t>() : value->as_int64();
    if (!count || *count < 0) {
        return field_error(error, key, "a non-negative integer");
    }
    out = *count;
    return true;
}

bool get_seconds(const Json& record, std::string_view key, double& out, std::string& error) {
    const Json* value = record.find(key);
    const std::optional<std::string_view> text =
        value == nullptr ? std::optional<std::string_view>() : value->as_number_text();
    double parsed = 0.0;
    if (text) {
        const char* const last = text->data() + text->size();
        const auto [end, code] = std::from_chars(text->data(), last, parsed);
        if (code == std::errc() && end == last && std::isfinite(parsed) && parsed >= 0.0) {
            out = parsed;
            return true;
        }
    }
    return field_error(error, key, "a non-negative number");
}

}  // namespace azri::ai::report_text

namespace azri::ai {

namespace {

constexpr double z_value = 1.959963984540054;

}  // namespace

Interval wilson(std::int64_t k, std::int64_t n) {
    if (n <= 0 || k < 0 || k > n) {
        return {0.0, 1.0};
    }
    const double count = static_cast<double>(n);
    const double p = static_cast<double>(k) / count;
    const double z_squared = z_value * z_value;
    const double scale = 1.0 + z_squared / count;
    const double center = (p + z_squared / (2.0 * count)) / scale;
    const double half =
        z_value * std::sqrt(p * (1.0 - p) / count + z_squared / (4.0 * count * count)) / scale;
    return {std::clamp(center - half, 0.0, 1.0), std::clamp(center + half, 0.0, 1.0)};
}

Quartiles quartiles(std::vector<double> values) {
    Quartiles result;
    if (values.empty()) {
        return result;
    }
    std::sort(values.begin(), values.end());
    const std::size_t count = values.size();
    // The 1-based nearest rank ceil(q * count) for q = 1/4 and 3/4, in integers.
    result.q1 = values[std::max<std::size_t>(1, (count + 3) / 4) - 1];
    result.q3 = values[std::max<std::size_t>(1, (3 * count + 3) / 4) - 1];
    const std::size_t middle = count / 2;
    result.median = count % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) / 2.0;
    return result;
}

}  // namespace azri::ai
