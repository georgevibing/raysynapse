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
    Pass pass, overlay, clear;
    Framebuffer frame, over;
    float white{}, headroom{};
    HdrOutput(Context&, VkExtent2D);
};

// What Vulkan adds to the display and the focus blur that all three graphics APIs share: render passes with their
// framebuffers.
class OutputPass {
  public:
    OutputPass(Context&, EffectContext&, const Quality&);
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
    // What lies over the linear picture, before the meter and the lens read it. The first one is for a pass of the caller,
    // which has to be ready before the frame records.
    [[nodiscard]] VkFramebuffer foreground(unsigned slot, VkRenderPass);
    [[nodiscard]] EffectContext::Target over(unsigned slot) { return {layered, foreground(slot, layered)}; }
    // The linear picture beside the history that this frame writes. `open` comes before the resolve that draws into them.
    void open(VkCommandBuffer, unsigned slot);
    [[nodiscard]] EffectContext::Target both(unsigned slot, unsigned write) const { return {linear, views.at(slot)->histories[write]}; }
    [[nodiscard]] EffectContext::Source state(unsigned slot) const { return display.state(effects, slot); }
    [[nodiscard]] VkRenderPass linearPass() const { return linear; }
    [[nodiscard]] VkDescriptorSet linearState(unsigned slot) const { return exposures[slot]; } // For the finish of an upscaler.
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
    Pass layered;
    SetLayout exposure;
    Pool pool;
    std::array<VkDescriptorSet, passes::output::viewSlots> exposures{}; // Of each view.
    std::array<std::optional<View>, passes::output::viewSlots> views;
};
} // namespace engine::gpu::vk
