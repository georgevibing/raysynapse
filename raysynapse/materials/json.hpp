#pragma once
#include "io.hpp"
#include <nlohmann/json.hpp>

namespace raysynapse::materials::detail {
using Json = nlohmann::json;
Json parse(std::string_view text, size_t maxBytes);
Json values(const Surface& value);
Patch patch(const Json& value);
} // namespace raysynapse::materials::detail
