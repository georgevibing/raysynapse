// SPDX-License-Identifier: MIT
#pragma once
#include <stdexcept>
#include <string>
#include <algorithm>
#include <array>
#include <string_view>

namespace raysynapse::gpu::detail {
// Boolean features and non-default modes. Value ranges, scene lifetimes and
// caller-owned data are validated separately. No adapter or allocation needed.
enum class Option : unsigned {
#define RS_OPTION(owner, field, active, use) owner##_##field,
#define RS_CONFLICT(a, b)
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
    count
};
inline constexpr std::string_view optionNames[]{
#define RS_OPTION(owner, field, active, use) #owner "::" #field,
#define RS_CONFLICT(a, b)
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
};
struct Conflict {
    Option a, b;
};
inline constexpr Conflict conflicts[]{
#define RS_OPTION(owner, field, active, use)
#define RS_CONFLICT(a, b) {Option::a, Option::b},
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
};

struct Requirement {
    Option option, needed;
    std::string_view recovery;
};
inline constexpr Requirement requirements[]{
#define RS_OPTION(owner, field, active, use)
#define RS_CONFLICT(a, b)
#define RS_REQUIRES(option, needed, recovery) {Option::option, Option::needed, recovery},
#include "raster-options.def"
#undef RS_OPTION
#undef RS_CONFLICT
#undef RS_REQUIRES
};

struct RasterOptions {
    bool active[unsigned(Option::count)]{};
    bool& operator[](Option option) { return active[unsigned(option)]; }

    void checkRequirements() const {
        for (auto [option, needed, recovery] : requirements)
            if (active[unsigned(option)] && !active[unsigned(needed)])
                throw std::invalid_argument(std::string(optionNames[unsigned(option)]) + " requires " +
                                            std::string(optionNames[unsigned(needed)]) + ". " + std::string(recovery));
    }

    void validate() const {
        for (auto [a, b] : conflicts) {
            if (!(active[unsigned(a)] && active[unsigned(b)]))
                continue;
            std::string message = std::string(optionNames[unsigned(a)]) + " cannot be combined with " +
                                  std::string(optionNames[unsigned(b)]) + ". ";
            if (a == Option::Pipeline_setTerrainLayers)
                message += "Remove terrain_layers from Quality::shaders or disable the other option.";
            else if (a == Option::Quality_pageFilter || b == Option::Quality_pageFilter)
                message += "Replace PageFilter::compact or PageFilter::hard with PageFilter::soft.";
            else
                message += "Choose one setting and turn one of them off.";
            throw std::invalid_argument(message);
        }
    }

    void check() const {
        validate();
        checkRequirements();
    }
    void call(Option operation) const {
        auto request = *this;
        request[operation] = true;
        request.check();
    }
    // Whether every active option is compatible with a call, as far as call() checks it.
    [[nodiscard]] bool takes(Option operation) const {
        return std::ranges::none_of(conflicts, [&](const Conflict& pair) {
            return (pair.a == operation && active[unsigned(pair.b)]) || (pair.b == operation && active[unsigned(pair.a)]);
        });
    }
};
} // namespace raysynapse::gpu::detail
