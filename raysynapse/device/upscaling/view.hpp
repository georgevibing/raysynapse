#pragma once
#include "plan.hpp"

namespace raysynapse::gpu::upscaling {
// CPU state for one prepared view. Owned only when Quality::upscale is present;
// backend resources stay with that view's device/target generation.
struct View {
    Upscale requested{};
    unsigned edits = 0; // Changes of the request. Off and on again counts, even if no image was drawn in between.
    UpscaleState state{};
    HistoryStamp previous{};
    unsigned phaseCount = 0;
    std::uint64_t submitted = 0;
    bool reset = true, skipped = false;
};
inline HistoryStamp stamp(const View& view, const Choice& choice, double seconds, bool cut,
                          std::uint64_t generation) {
    return {.active = choice.active, .mode = view.requested.mode, .render = choice.render,
            .output = choice.output, .device = 1, .view = generation, .provider = 1,
            .frame = view.submitted + 1, .seconds = seconds, .valid = true,
            .cut = cut || view.reset, .skipped = view.skipped};
}
inline void completed(View& view, const Choice& choice, HistoryStamp next, bool reset, unsigned phaseCount) {
    auto& state = view.state;
    state.requested = view.requested;
    state.active = choice.active; state.reason = choice.reason;
    state.width = choice.render.width; state.height = choice.render.height;
    state.outputWidth = choice.output.width; state.outputHeight = choice.output.height;
    state.sceneSamples = choice.sceneSamples; state.requestedSamples = choice.requestedSamples;
    state.formatTier = choice.formatTier; state.reset = reset;
    state.historyFrames = choice.history ? (reset ? 1 : state.historyFrames + 1) : 0;
    state.heldLastPicture = false;
    view.previous = next; view.phaseCount = phaseCount; ++view.submitted;
    view.reset = view.skipped = false;
}
// A frame that was not started. The displayed image and its history stay.
inline void held(View& view) noexcept { view.state.heldLastPicture = view.submitted != 0; }
// A frame that was lost to a replacement or a failure. The next one starts without a history.
inline void abandoned(View& view) noexcept {
    view.reset = true;
    held(view);
}
} // namespace raysynapse::gpu::upscaling
