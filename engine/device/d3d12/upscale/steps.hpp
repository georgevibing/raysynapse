// SPDX-License-Identifier: MIT
#pragma once

#include "../../passes/upscale-view.hpp"
#include "../view-image.hpp"
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace engine::gpu::d3d12 {

// What Direct3D 12 adds to passes/upscale-view.hpp, for the built-in upscaler and for those of the vendors: the states between
// which a step moves what it uses, the views to draw into, the places on the card and its fence.
struct UpscaleLoans {
    using Commands = List&;
    using Lent = EffectContext::Lent;
    using Picture = passes::upscale::Picture;
    using Pictures = passes::upscale::Pictures<EffectContext>;
    static constexpr auto REST = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE; // As all images of the effects.
    static constexpr bool overlaps = false; // The next size is there at once.

    Context* context;
    EffectContext* effects;
    // Of the colour and the motion of the scene, which draws into both of them until the upscaler reads them.
    D3D12_RESOURCE_STATES scene = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Descriptors targets{}; // Each at the number of its picture.

    // Sets its own heap and root signature. The caller sets those of the scene again afterwards.
    [[nodiscard]] EffectContext::Recorder recorder(List& list) const { return {list, *effects}; }
    [[nodiscard]] Lent lent(passes::upscale::Resource one, const EffectContext::Source& from, graph::State use) const {
        using enum passes::upscale::Resource;
        switch (one) {
        case colour:
        case motion: return lent(from, scene, use);
        case reflected: return lent(from, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, use);
        case depth: return lent(from, D3D12_RESOURCE_STATE_DEPTH_WRITE, use);
        default: return {from, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON}; // Buffers, which their owner orders.
        }
    }
    [[nodiscard]] static Lent lent(const EffectContext::Image& image, graph::State use) { return lent({image.resource}, REST, use); }
    [[nodiscard]] EffectContext::Target target(Picture one) const { return {.view = targets.cpu(UINT(one))}; }
    void made(const Pictures& own) {
        auto& gpu = *context->gpu.Get();
        targets.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, UINT(Picture::count));
        passes::upscale::each(own.compares, [&](Picture one) {
            if (passes::upscale::images[unsigned(one)].drawn)
                gpu.CreateRenderTargetView(own[one].resource.Get(), nullptr, targets.cpu(UINT(one)));
        });
    }
    // As the card places them.
    [[nodiscard]] std::uint64_t cost(UpscaleFormatTier tier, passes::upscale::Extent render, passes::upscale::Extent output, bool compares) const {
        const CardSizes sizes(*context->gpu.Get());
        std::uint64_t all = 0;
        const auto add = [&](const auto& some) {
            for (const auto& one : some) {
                const auto bytes = sizes.of(one);
                if (bytes == std::numeric_limits<std::uint64_t>::max())
                    throw std::length_error("FSR resource exceeds device limits: " + std::string(one.label));
                all += bytes;
            }
        };
        const auto histories = passes::reconstruction::wanted(tier, render, output);
        add(passes::upscale::wanted(render, output, compares)), add(histories.images), add(histories.buffers);
        return all;
    }
    struct Sent {
        const Context* context;
        UINT64 serial;
        explicit operator bool() const { return !context->finished(serial); }
    };
    [[nodiscard]] Sent leaves() const { return {context, context->latest()}; }

  private:
    // One that rests readable for a step stays so.
    [[nodiscard]] static Lent lent(const EffectContext::Source& source, D3D12_RESOURCE_STATES rest, graph::State use) {
        const auto wanted = use.access == graph::Access::storageWrite     ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                            : use.access == graph::Access::color          ? D3D12_RESOURCE_STATE_RENDER_TARGET
                            : use.stage == graph::Stage::fragment         ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
                                                                          : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        return {source, rest, (rest & wanted) == wanted ? rest : wanted};
    }
};
using UpscaleSteps = passes::upscale::Around<EffectContext, UpscaleLoans>;

// Made once for a pipeline.
struct UpscalePrograms : passes::upscale::Shared<EffectContext> {
    passes::upscale::Refusal steps; // One of those that every upscaler needs is missing. FSR may have a refusal of its own.
};

} // namespace engine::gpu::d3d12
