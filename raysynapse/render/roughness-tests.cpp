// SPDX-License-Identifier: MIT
#include "roughness.hpp"

#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>

namespace {
using namespace raysynapse::render;
using Bytes = std::initializer_list<std::uint8_t>;

Texture surface(unsigned w, unsigned h, unsigned levels, Bytes green) {
    Texture t{"surface", w, h, levels, Format::rgba8, {}};
    std::uint8_t i = 0;
    for (auto g : green) {
        t.bytes.insert(t.bytes.end(), {255, g, i, static_cast<std::uint8_t>(193 - i)});
        ++i;
    }
    return t;
}

void same(const Texture& a, const Texture& b, const char* message) {
    if (a.name != b.name || a.width != b.width || a.height != b.height || a.format != b.format ||
        a.levels != b.levels || a.bytes != b.bytes)
        throw std::runtime_error(message);
}

void paint(Texture& t, Bytes mask, float value, Bytes expected, const char* message) {
    const auto reference = surface(t.width, t.height, t.levels, expected);
    applyRoughnessMask(t, mask, value);
    same(t, reference, message);
}

void coverage() {
    // Two texels' worth of coverage over six. Blend the authored mip's 12
    // towards 127.5, yielding 50.5. Round only once, including at the base.
    auto wide = surface(3, 2, 2, {0, 80, 40, 255, 170, 30, 12});
    paint(wide, {255, 0, 85, 0, 0, 170}, .5f, {128, 80, 69, 255, 170, 95, 51}, "3x2 partial coverage");

    // The middle texel straddles the boundary. The two mip footprints
    // cover 1/5 and 3/5 respectively. The last covers 2/5.
    auto strip = surface(5, 1, 3, {7, 11, 45, 19, 23, 30, 110, 70});
    paint(strip, {0, 0, 255, 0, 255}, 1, {7, 11, 255, 19, 255, 75, 197, 144}, "5x1 split texel");

    auto tall = surface(1, 5, 3, {255, 255, 42, 18, 98, 100, 215, 90});
    paint(tall, {128, 191, 0, 0, 0}, 0, {127, 64, 42, 18, 98, 50, 215, 67}, "1x5 untouched coarse texel");
    const auto before = tall;
    constexpr std::uint8_t empty[5]{};
    applyRoughnessMask(tall, empty, 1);
    same(tall, before, "zero mask changed texture");

    auto layers = surface(2, 1, 2, {0, 249, 0});
    paint(layers, {255, 0}, 1, {255, 249, 128}, "half coverage tie");
    paint(layers, {85, 0}, 0, {170, 249, 107}, "second mask must blend over first");

    // 51 * (510 - 265) / 510 is exactly 24.5. Dividing coverage first loses the tie.
    auto tie = surface(2, 1, 2, {111, 255, 51});
    paint(tie, {255, 10}, 0, {0, 245, 25}, "downward blend tie");

    // The first write replaces the byte used as the second coverage sample.
    auto alias = surface(4, 1, 2, {0, 33, 61, 93, 10, 78});
    auto copy = alias;
    applyRoughnessMask(alias, std::span{alias.bytes}.first(4), 1);
    constexpr std::uint8_t original[]{255, 0, 0, 193};
    applyRoughnessMask(copy, original, 1);
    same(alias, copy, "aliased mask or partial chain");
}

void rejects(Texture t, Bytes mask, float value, const char* message) {
    const auto before = t;
    try {
        applyRoughnessMask(t, mask, value);
    } catch (const std::invalid_argument&) {
        same(t, before, "rejected mask changed texture");
        return;
    }
    throw std::runtime_error(message);
}

void invalidInputs() {
    const auto t = surface(2, 1, 2, {11, 17, 61});
    const Bytes mask{255, 255};
    rejects(t, {255}, 1, "short mask");
    rejects(t, {255, 255, 255}, 1, "long mask");
    using Limits = std::numeric_limits<float>;
    for (float v : {-.01f, 1.01f, Limits::quiet_NaN(), Limits::infinity()})
        rejects(t, mask, v, "invalid multiplier");
    for (auto format : {Format::srgb8, Format::rgba16f, Format::bc7, Format::bc7srgb}) {
        auto wrong = t;
        wrong.format = format;
        rejects(wrong, mask, 1, "nonlinear or unsupported format");
    }
    rejects(surface(0, 1, 1, {}), {}, 1, "zero width");
    rejects(surface(1, 0, 1, {}), {}, 1, "zero height");
    rejects(surface(2, 1, 0, {}), mask, 1, "no mip levels");
    rejects(surface(2, 1, 3, {11, 17, 61, 63}), mask, 1, "surplus mip level");
    auto damaged = t;
    damaged.bytes.pop_back();
    rejects(damaged, mask, 1, "short payload");
    damaged.bytes.resize(t.bytes.size() + 1);
    rejects(damaged, mask, 1, "long payload");
}
} // namespace

int main() try {
    coverage();
    invalidInputs();
    std::cout << "roughness tests passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
