#pragma once
// Opaque scene colour for transmissive materials (Quality::lobes), one per view at the view's
// size, with a box-filtered mip chain for rough transmission. See lobes-mip.slang.
#include "scene-pass.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <vector>

namespace engine::webgpu {
struct SceneColour {
    Image image;
    std::vector<wgpu::TextureView> levels; // One single-level view each.
    std::vector<wgpu::BindGroup> steps;    // Step i writes level i. Step 0 copies the view.
    std::vector<wgpu::Buffer> limits;
    // The transmissive pass's group 0, cached separately for each occlusion read buffer.
    struct Binding {
        unsigned generation{};
        wgpu::Buffer field;
        wgpu::BindGroup group;
    };
    std::array<Binding, 3> samples;
    std::array<std::array<Binding, 3>, 2> travel; // One group per feedback write and AO read pair.
    unsigned width = 0, height = 0;

    [[nodiscard]] std::uint64_t bytes() const {
        std::uint64_t total = 0;
        for (unsigned i = 0; i < levels.size(); ++i)
            total += std::uint64_t(std::max(1u, width >> i)) * std::max(1u, height >> i) * 8;
        return total;
    }
    // Copy the view over the clear colour and downsample after the opaque pass.
    void encode(const wgpu::CommandEncoder& encoder, const wgpu::RenderPipeline& copy,
                const wgpu::RenderPipeline& mip, const wgpu::TextureView& destination) const {
        for (unsigned i = 0; i < levels.size(); ++i) {
            std::array targets{attachment(levels[i]), wgpu::RenderPassColorAttachment{}};
            if (!i && destination)
                targets[1] = attachment(destination);
            const wgpu::RenderPassDescriptor desc{.label = "Transmission scene colour",
                                                  .colorAttachmentCount = !i && destination ? 2u : 1u,
                                                  .colorAttachments = targets.data()};
            auto pass = beginPass(encoder, desc);
            pass.SetPipeline(i ? mip : copy);
            pass.SetBindGroup(0, steps[i]);
            pass.Draw(3);
            pass.End();
        }
    }
};
} // namespace engine::webgpu
