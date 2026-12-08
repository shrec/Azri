// The cells shared by the sections of the report (report_format.hpp), and the two
// statistics that report.hpp declares: the Wilson interval and the quartiles.

#include "report_format.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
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
