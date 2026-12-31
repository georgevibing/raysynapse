// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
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

// The passes of blended surfaces that also mark what they cover, in a third image. `keep` goes on with the marks.
struct MaskPasses {
    Pass clear, keep;
    explicit MaskPasses(Context&);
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
    UpscalePart(Context&, EffectContext&, const Programs&, const Scene&, const MaskPasses*, Extent render, Extent displaySize,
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
    // The pass that draws into the camera and the masks. Without `resume` it can begin with empty masks.
    [[nodiscard]] std::pair<VkRenderPass, VkFramebuffer> masks(bool resume) const;
    void composite(VkCommandBuffer);
    void remember(VkCommandBuffer);
    [[nodiscard]] bool hasHistory() const noexcept;
    // The FSR result carries physical axial depth in alpha at display size.
    [[nodiscard]] const Image& feedback() const noexcept;
    // One of submitted() and discarded() follows for each ticket, before the next frame. A stale one throws.
    [[nodiscard]] std::uint64_t encode(VkCommandBuffer, const UpscaleFrame&, const detail::Constants&, const render::Perspective&, bool reversed, bool reset);
    void finish(VkCommandBuffer);
    // Into the picture of an output pass, which exposes it like the last frame.
    void finish(VkCommandBuffer, const Target& linear, const Source& exposure);
    void submitted(std::uint64_t ticket);
    void discarded(std::uint64_t ticket);
    void reset();

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::gpu::vk
