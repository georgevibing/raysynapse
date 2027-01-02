#include <raysynapse/render/lights.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <iostream>
#include <numeric>
#include <ranges>
#include <vector>

namespace render = raysynapse::render;
namespace lights = render::lights;
using Ids = std::vector<std::uint32_t>;

// Read the primary grid for one in-bounds pixel at positive clip W.
Ids candidates(const lights::Set& set, unsigned x, unsigned y, float clipW) {
    const auto words = set.words();
    const auto count = words[0], stride = words[1];
    if (!count)
        return {};
    const auto tileIndex = (y >> words[4]) * words[2] + (x >> words[4]);
    const auto tile = words[6] + tileIndex * stride;
    if (!stride || words[tile] == UINT32_MAX) {
        Ids all(count);
        std::iota(all.begin(), all.end(), 0u);
        return all;
    }

    // The clustered grid uses eight slices per power of two, starting at 2^-10.
    const auto bin = std::bit_cast<std::uint32_t>(clipW) >> 20;
    constexpr unsigned first = (127 - 10) * 8;
    const auto slice = std::clamp(bin, first, first + 255) - first;
    const auto depth = words[5] + slice * stride;

    Ids ids;
    for (unsigned lane = 0; lane + 1 < stride; ++lane) {
        // Each tile or depth slice starts with a header, then 32 IDs per word.
        auto bits = words[tile + 1 + lane];
        if (words[5])
            bits &= words[depth + 1 + lane];
        while (bits) {
            ids.push_back(32 * lane + std::countr_zero(bits));
            bits &= bits - 1;
        }
    }
    return ids;
}

int main() {
    const render::Perspective camera{{0, 0, 0}, {0, 0, -1}, glm::radians(90.f), 1, .1f, 50};
    render::FrameView view{.viewProjection = camera.projection() * camera.view(),
                           .screen = {256, 256, 1.f / 256, 1.f / 256}};

    // A bank of point lights to the right. Move three into the centre tile.
    std::array<lights::Light, 64> sources;
    for (unsigned i = 0; i < sources.size(); ++i)
        sources[i] = {{2.f + .2f * (i % 8), -1.75f + .5f * (i / 8), -4}, .25f, {10, 10, 10}};
    sources[7].position = {-.1f, 0, -4};
    sources[23].position = {0, 0, -12};
    sources[42].position = {.1f, 0, -4};

    lights::Set set;
    set.build(view, sources, {.method = lights::Method::tiled});
    const auto tiled = candidates(set, 128, 128, 4);
    set.build(view, sources, {.method = lights::Method::clustered});
    const auto clustered = candidates(set, 128, 128, 4);
    if (tiled != Ids{7, 23, 42} || clustered != Ids{7, 42} || set.stats().overflow) {
        std::cerr << "Unexpected tile or depth mask at the centre pixel\n";
        return 1;
    }

    // The overlap limit applies before depth filtering. Three exceeds two.
    set.build(view, sources, {.method = lights::Method::clustered, .maxPerTile = 2});
    const auto fallback = candidates(set, 128, 128, 4);
    if (!set.stats().overflow || set.stats().gridFallback ||
        !std::ranges::equal(fallback, std::views::iota(0u, unsigned(sources.size())))) {
        std::cerr << "Expected tile overflow and all source IDs in order\n";
        return 1;
    }
    std::cout << "Tiled IDs     " << tiled[0] << ' ' << tiled[1] << ' ' << tiled[2] << '\n'
              << "Clustered IDs " << clustered[0] << ' ' << clustered[1] << '\n'
              << "Overflow      " << fallback.size() << " IDs in source order\n";
}
