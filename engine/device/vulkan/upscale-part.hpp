// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "material.hpp"
#include "../passes/fsr31.hpp"
#include "../passes/upscale.hpp"
#include "../transport.hpp"

namespace engine::gpu::vk {
// Into which formats FSR 3.1 can store on this device, or none, and what a device allows one of its programs.
[[nodiscard]] UpscaleFormatTier upscaleTier(const Context&) noexcept;
[[nodiscard]] upscaling::Limits upscaleLimits(const Context&) noexcept;

struct UpscaleFrame {
    bool fsr{}; // Otherwise the spatial filter.
    unsigned phase{};
    glm::vec2 clipPlanes{};
};

// The optional cameras keep the ordinary vertex program and descriptor layout.
// Only blended draws write reactive/coverage values to the third attachment.
struct UpscaleCamera {
    Pass pass, keep;
    MaterialPass solids, blends, emitters, holes, scatter;
    bool openSky{};
    std::optional<MaterialPass> pointSolids;
    UpscaleCamera(Context&, const std::filesystem::path&, const Quality&, Graphics base,
                  const std::string& vertex, const std::string& pixel, const std::string& host,
                  VkRenderPass depth, VkPipelineLayout lobeLayout, VkRenderPass scatterPass);
};

// The steps of passes/upscale.hpp around FSR 3.1, or the spatial filter alone. The queue is idle whenever a camera gets one
// or loses it.
class UpscalePart {
  public:
    using Extent = upscaling::Extent;
    using Source = EffectContext::Source;
    using Target = EffectContext::Target;
    // Made once for a pipeline, each group for the first view that needs it.
    struct Programs {
        passes::upscale::Programs<EffectContext> around;
        passes::reconstruction::Programs<EffectContext> fsr;
    };
    using CloudInputs = passes::upscale::View<EffectContext>::CloudInputs;
    struct Scene {
        const Image &color, &motion, &depth;
        const Image& shown; // Without an output pass the finish draws into this one.
        VkImageLayout rest; // Of that image.
    };
    UpscalePart(Context&, EffectContext&, const Programs&, const Scene&, const UpscaleCamera*, Extent render, Extent displaySize,
                UpscaleFormatTier, bool snapshot);
    ~UpscalePart();
    [[nodiscard]] bool matches(Extent render, Extent displaySize, UpscaleFormatTier, bool snapshot) const noexcept;
    [[nodiscard]] VkExtent2D viewport() const noexcept;
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] uint64_t bytes() const noexcept;
    // Of the frame that is recorded now, until the next one.
    void begin(const Source& numbers, const Source& reflected);
    // Clears the masks and, with something to compare, marks where the reflected light has changed. They persist across the
    // translucent passes. A view without a snapshot clears them there.
    void reflections(VkCommandBuffer, bool compare);
    void clouds(VkCommandBuffer, const CloudInputs&, bool cut);
    void snapshot(VkCommandBuffer);
    void beginMasks(VkCommandBuffer, bool resume = false) const;
    void composite(VkCommandBuffer);
    void remember(VkCommandBuffer);
    [[nodiscard]] bool hasHistory() const noexcept;
    // The FSR result carries physical axial depth in alpha at display size.
    [[nodiscard]] const Image& feedback() const noexcept;
    void encode(VkCommandBuffer, const UpscaleFrame&, const detail::Constants&, const render::Perspective&, bool reversed, bool reset);
    void finish(VkCommandBuffer);
    // Into the picture of an output pass, which exposes it like the last frame.
    void finish(VkCommandBuffer, const Target& linear, const Source& exposure);
    void submitted() noexcept;
    void reset() noexcept;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::gpu::vk
