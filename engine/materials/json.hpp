#pragma once
#include "io.hpp"
#include <nlohmann/json.hpp>

namespace engine::materials::detail {
using Json = nlohmann::json;
Json parse(std::string_view text, size_t maxBytes);
Json values(const Surface& value);
Patch patch(const Json& value);
} // namespace engine::materials::detail
