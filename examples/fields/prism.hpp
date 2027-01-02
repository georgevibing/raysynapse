#pragma once

#include <raysynapse/device/pipeline.hpp>
#include <glm/gtc/packing.hpp>
#include <array>

namespace prism {
// A pair of emission ramps in linear RGB. Each layer has eight samples
// followed by the four pairwise averages at mip 1.
inline const raysynapse::gpu::ResolveProgram& program() {
    using namespace raysynapse;
    static const std::array layers{
        render::Texture{"Spectrum", 8, 1, 2, render::Format::rgba8, {248, 8,   4,   255, 252, 68,  0,   255,
                                                                     252, 208, 0,   255, 96,  236, 4,   255,
                                                                     0,   220, 64,  255, 0,   148, 236, 255,
                                                                     28,  16,  248, 255, 144, 8,   216, 255,
                                                                     250, 38,  2,   255, 174, 222, 2,   255,
                                                                     0,   184, 150, 255, 86,  12,  232, 255}},
        render::Texture{"Echo", 8, 1, 2, render::Format::rgba8, {16,  80,  224, 255, 32,  192, 224, 255,
                                                                 40,  232, 168, 255, 144, 244, 72,  255,
                                                                 248, 188, 16,  255, 252, 64,  16,  255,
                                                                 236, 24,  96,  255, 152, 8,   180, 255,
                                                                 24,  136, 224, 255, 92,  238, 120, 255,
                                                                 250, 126, 16,  255, 194, 16,  138, 255}}};
    // A repeating HDR transmission profile, supplied directly as half-floats.
    static const auto profile = [] {
        constexpr std::array values{1.f,  0.f, .25f, 1.f, 1.75f, 1.f, 1.5f, 1.f,
                                    .25f, .5f, .25f, 1.f, 0.f,   .5f, .5f,  1.f};
        std::array<uint16_t, values.size()> halves{};
        for (size_t i = 0; i < halves.size(); ++i)
            halves[i] = glm::packHalf1x16(values[i]);
        return halves;
    }();
    static const std::array images{gpu::ResolveTexture{.layers = layers},
                                   gpu::ResolveTexture{.width = 4, .height = 1, .rgba16f = profile}};
    static constexpr std::array filters{gpu::ResolveSampler::nearestClamp, gpu::ResolveSampler::linearRepeat};
    static const gpu::ResolveProgram source{images, filters};
    return source;
}

inline raysynapse::gpu::ResolveFrame frame(unsigned tick, bool enabled) {
    raysynapse::gpu::ResolveFrame request{.enabled = enabled};
    request.parameters[0].x = .125f + .75f * float(tick % 120) / 119.f;
    request.parameters[4].x = .25f;
    request.parameters[8].y = .5f;
    return request;
}
} // namespace prism
