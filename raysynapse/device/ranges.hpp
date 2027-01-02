#pragma once
// Checks of the numbers that a caller sets. An error names the field, its value and the range.

#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace raysynapse::gpu::detail {
[[nodiscard]] inline std::string shortNumber(double value) {
    char text[32];
    std::snprintf(text, sizeof(text), "%g", value);
    return text;
}

// Throws std::invalid_argument unless `value` is finite and within [low, high]. `unit`: text after the range, such as
// " pixels". Without `high` only the lower end counts.
inline void requireRange(std::string_view field, double value, double low,
                         double high = std::numeric_limits<double>::infinity(), const char* unit = "") {
    if (std::isfinite(value) && value >= low && value <= high)
        return;
    const auto range = std::isfinite(high) ? shortNumber(low) + " to " + shortNumber(high) + unit
                                           : "a finite number of at least " + shortNumber(low) + unit;
    throw std::invalid_argument(std::string(field) + " is " + shortNumber(value) + ". Use " + range);
}
} // namespace raysynapse::gpu::detail
