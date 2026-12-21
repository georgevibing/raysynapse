// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace kit_record {
inline bool pilot() {
#ifdef __EMSCRIPTEN__
    return EM_ASM_INT({ return window.kitPilot ? 1 : 0; }) != 0;
#elif defined(_MSC_VER)
    std::size_t length{};
    return getenv_s(&length, nullptr, 0, "KIT_RECORD_PILOT") == 0 && length != 0;
#else
    return std::getenv("KIT_RECORD_PILOT") != nullptr;
#endif
}

struct Header {
    std::uint32_t width, height, samples, target, tick, hostCut, reset, linear, sceneWidth, sceneHeight;
    char name[88];
    unsigned bytes() const { return width * height * samples * 20 + 32; }
    bool isChart() const { return width <= 320 && height <= 180; }
};
static_assert(sizeof(Header) == 128);
constexpr unsigned capacity = 320 * 180 * 4 * 20 + 32;
inline Header step{};

inline void begin(const std::string& name, unsigned tick) {
    if (name.size() >= sizeof(step.name))
        throw std::invalid_argument("Temporal fixture label too long");
    step = {};
    std::memcpy(step.name, name.c_str(), name.size());
    step.tick = tick;
}
} // namespace kit_record
