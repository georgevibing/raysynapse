#pragma once
// Per-view resources of Quality::screenReflections in the WebGPU Pipeline.
// ../passes/reflection-trace.hpp traces them. Only the result is visible to the scene pass.

#include "../passes/reflection-trace.hpp"
#include "effects.hpp"
#include "scene-pass.hpp"
#include <array>

namespace raysynapse::webgpu {

using ReflectionPass = raysynapse::gpu::passes::reflection::TracePass<EffectContext>;

// New views, including replacements at the same size, start without a source.
struct ReflectionImages {
    ReflectionPass::View trace;
    Image radiance, motion, depth; // Of the mirrored camera, when there is one.
    unsigned frontRow = 0;         // First row of the front surfaces below it, or zero when they have separate images.
    std::uint64_t extraBytes = 0;
    wgpu::TextureView upscaleHistory;
    // Opaque and glass groups for each AO field (or the empty binding).
    struct Binding {
        unsigned generation{};
        wgpu::Buffer field;
        wgpu::TextureView reflected; // Null while the view draws no reflections.
        wgpu::BindGroup group;
    };
    std::array<std::array<Binding, 3>, 2> samples;

    // Called only when the provider or the size changes. The sharp result is read before this frame overwrites
    // it. Without a result the default pair is restored.
    void history(const wgpu::TextureView& upscaled) {
        trace.release();
        upscaleHistory = upscaled;
    }
    void retire(const Device& gpu) {
        for (const auto* image : {&radiance, &motion, &depth})
            gpu.retire(image->texture);
        trace = {};
    }
    void destroy() {
        for (const auto* image : {&radiance, &motion, &depth})
            if (image->texture)
                image->texture.Destroy();
        trace = {};
    }
};

} // namespace raysynapse::webgpu
