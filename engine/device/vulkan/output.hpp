// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "graphics.hpp"
#include "../passes/display.hpp"
#include "../passes/focus.hpp"
#include "../transport.hpp"

namespace engine::gpu::vk {
// Window-only display resources. Render targets keep their SDR format
// and histories while the output encoding changes.
struct HdrOutput {
    Image color;
    Pass pass, overlay;
    Framebuffer frame, over;
    float white{}, headroom{};
    HdrOutput(Context&, VkExtent2D);
};

// What Vulkan adds to the display and the focus blur that all three graphics APIs share: render passes with their
// framebuffers, and the resolve into a linear picture beside the history.
class OutputPass {
  public:
    OutputPass(Context&, EffectContext&, const Config&, const Quality&, VkDescriptorSetLayout resolveBindings, bool temporal);
    float begin(unsigned slot, float hostGain, bool cut, const Effects&);
    [[nodiscard]] std::optional<ExposureReading> reading(unsigned slot) { return display.latest(effects, slot); }
    void forget(unsigned slot);
    void retainWindow(OutputPass& previous) { display.follow(effects, previous.display); }
    void enableHdr() { display.enableHdr(effects); }
    bool prepare(unsigned slot, const Effects&, detail::Constants&, const Image& color,
                 const std::array<Image, 2>& history, bool drops, const HdrOutput*);
    // After `prepare`.
    [[nodiscard]] const Image& picture(unsigned slot) const { return display.picture(slot); }
    [[nodiscard]] bool defocused() const { return blurred; }
    // Prepare the optional linear foreground target before recording. It
    // is composited after resolve and before the meter and lens effects.
    [[nodiscard]] VkFramebuffer foreground(unsigned slot, VkRenderPass);
    [[nodiscard]] VkRenderPass linearPass() const { return linear; }
    [[nodiscard]] VkDescriptorSet beginLinear(VkCommandBuffer, unsigned slot, unsigned write);
    void resolve(VkCommandBuffer, unsigned slot, unsigned write, VkDescriptorSet source);
    void defocus(VkCommandBuffer, unsigned slot, unsigned write, const Finish&, const Image& feedback);
    void map(VkCommandBuffer, unsigned slot, const HdrOutput*);
    void submitted() { display.submitted(); }

  private:
    struct View {
        std::array<Framebuffer, 2> histories;
        Framebuffer shown, foreground;
    };
    Context& context;
    EffectContext& effects;
    passes::output::DisplayPass<EffectContext> display;
    passes::focus::FocusPass<EffectContext> focus;
    bool blurred = false; // The view that is recorded now.
    Pass window, target, linear;
    Pass layered; // Lays the blur over the picture.
    SetLayout exposure;
    Layout layout;
    Program program; // The resolve.
    Pool pool;
    std::array<VkDescriptorSet, passes::output::viewSlots> exposures{}; // Of each view, for the resolve.
    std::array<std::optional<View>, passes::output::viewSlots> views;
};
} // namespace engine::gpu::vk
