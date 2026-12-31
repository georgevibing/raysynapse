#pragma once
// What the reflections of the WebGPU Pipeline keep for one view (Quality::screenReflections).
// ../passes/reflection-trace.hpp traces them. Only the result is visible to the scene pass.

#include "../passes/reflection-trace.hpp"
#include "effects.hpp"
#include "scene-pass.hpp"
#include <array>

namespace engine::webgpu {

using ReflectionPass = engine::gpu::passes::reflection::TracePass<EffectContext>;

// New views, including replacements at the same size, start without a source.
struct ReflectionImages {
    ReflectionPass::View trace;
    Image radiance, motion, depth; // Of a mirrored camera, if there is one.
    unsigned frontRow = 0;         // Where the front surfaces start below it, or zero when they have images of their own.
    std::uint64_t extraBytes = 0;
    wgpu::TextureView upscaleHistory;
    // Opaque and glass groups for each AO field (or the empty binding).
    struct Binding {
        unsigned generation{};
        wgpu::Buffer field;
        wgpu::TextureView reflected; // None while the view draws no reflections.
        wgpu::BindGroup group;
    };
    std::array<std::array<Binding, 3>, 2> samples;

    // Only at provider and size edits. The sharp result is read before this frame overwrites it. Without one the
    // ordinary pair is back.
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

} // namespace engine::webgpu
