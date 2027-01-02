// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "graphics.hpp"
#include "../passes/display.hpp"
#include "../passes/focus.hpp"
#include "../transport.hpp"

namespace raysynapse::gpu::vk {
// Window-only display resources. Render targets keep their SDR format
// and histories while the output encoding changes.
struct HdrOutput {
    Image color;
    Pass pass, overlay, clear;
    Framebuffer frame, over;
    float white{}, headroom{};
    HdrOutput(Context&, VkExtent2D);
};

// Vulkan parts of the shared display pass and focus blur: render passes and framebuffers.
class OutputPass {
  public:
    OutputPass(Context&, EffectContext&, passes::output::DisplayPass<EffectContext>&, passes::focus::FocusPass<EffectContext>&, const Quality&);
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
    // For draws over the linear picture, before metering and lens effects read it. Call before recording the frame.
    [[nodiscard]] EffectContext::Target over(unsigned slot);
    // The linear picture and the history that this frame writes.
    [[nodiscard]] EffectContext::Target both(unsigned slot, unsigned write) const { return {linear, views.at(slot)->histories[write]}; }
    [[nodiscard]] EffectContext::Target alone(unsigned slot) const { return effects.target(display.picture(slot)); } // Without a history.
    // For display effects, which cover the whole output image.
    [[nodiscard]] EffectContext::Target all(unsigned slot, const HdrOutput* high) const {
        return high ? EffectContext::Target{high->pass, high->frame} : EffectContext::Target{slot ? target : window, views.at(slot)->shown};
    }
    void submitted() { display.submitted(); }

  private:
    struct View {
        std::array<Framebuffer, 2> histories;
        Framebuffer shown, foreground;
    };
    Context& context;
    EffectContext& effects;
    passes::output::DisplayPass<EffectContext>& display;
    passes::focus::FocusPass<EffectContext>& focus;
    bool blurred = false; // For the view being recorded.
    Pass window, target, linear;
    Pass layered;
    std::array<std::optional<View>, passes::output::viewSlots> views;
};
} // namespace raysynapse::gpu::vk
