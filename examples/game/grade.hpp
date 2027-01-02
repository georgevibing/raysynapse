// SPDX-License-Identifier: MIT
// Night Shift owns the starting look. The Pipeline owns the colour transform.
#pragma once

#include <raysynapse/device/pipeline.hpp>

#include <cmath>
#ifndef __EMSCRIPTEN__
#include <array>
#include <charconv>
#include <string_view>
#endif

namespace shift {
struct Grade {
    float ev = 0, temperature = 0, contrast = 1.13f, saturation = 1.07f;
    bool operator==(const Grade&) const = default;

    [[nodiscard]] bool valid() const {
        return std::isfinite(ev) && ev >= -4 && ev <= 4 && std::isfinite(temperature) &&
               temperature >= -1 && temperature <= 1 && std::isfinite(contrast) && contrast >= .5f &&
               contrast <= 1.8f && std::isfinite(saturation) && saturation >= 0 && saturation <= 2;
    }

    // EV is relative to the authored photometric exposure. The remaining
    // controls replace the corresponding finish fields, preserving lens and bloom.
    [[nodiscard]] float exposure() const { return ev == 0 ? 1.12f : 1.12f * std::exp2(ev); }
    void apply(raysynapse::gpu::Finish& finish) const {
        finish.temperature = temperature;
        finish.contrast = contrast;
        finish.saturation = saturation;
    }
};

#ifndef __EMSCRIPTEN__
// Check the full native token before narrowing. A value just outside a bound
// must not round into the supported interval and replace the old setting.
struct GradeOption {
    std::wstring_view flag;
    float Grade::*member;
    double low, high;

    [[nodiscard]] bool parse(Grade& grade, std::string_view token) const {
        if (token.empty())
            return false;
        double value{};
        const auto end = token.data() + token.size();
        const auto [ptr, error] = std::from_chars(token.data(), end, value);
        if (error != std::errc{} || ptr != end || !std::isfinite(value) || value < low || value > high)
            return false;
        grade.*member = static_cast<float>(value);
        return true;
    }
};
inline constexpr std::array gradeOptions{
    GradeOption{L"--exposure", &Grade::ev, -4, 4},
    GradeOption{L"--temperature", &Grade::temperature, -1, 1},
    GradeOption{L"--contrast", &Grade::contrast, .5, 1.8},
    GradeOption{L"--saturation", &Grade::saturation, 0, 2},
};
#endif
} // namespace shift
