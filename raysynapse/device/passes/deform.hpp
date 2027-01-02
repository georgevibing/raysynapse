// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>

namespace raysynapse::gpu::passes::deform {

// Targets in a window frame share the first pose. A window cut poses again,
// but a cut on an adjacent target must keep the window's motion.
struct View {
    bool share, reset;
    View(bool recorded, bool target, bool cut, bool beside)
        : share(recorded && (target || !cut)), reset(cut && !(target && beside)) {}
    // A view which borrows the result must not commit an older, abandoned
    // plan. A newly planned but invisible cast still advances its history.
    [[nodiscard]] bool owns(std::size_t count) const { return count && !share; }
};

// The pose that the views of one window frame share. It is available once the
// queue has accepted it. A window attempt that reaches the adapter ends the
// sharing, whatever its result. A held or refused window starts another frame.
class Frame {
    std::uint64_t current = 0, tail = 0;
    bool posed = false, beside = false;

  public:
    // Call before anything reads the scene. A pass of the host may publish more
    // vertices while the view records. Those stay queued for the next view.
    template<class Tail>
    [[nodiscard]] View begin(std::uint64_t frame, bool target, bool cut, const Tail& source) noexcept {
        tail = source.recorded().value;
        posed = posed && current == frame;
        current = frame;
        const View view(posed, target, cut, beside);
        posed = posed && target;
        return view;
    }
    void accepted(bool target) noexcept {
        posed = target;
        beside = beside || !target;
    }
    // The window presented its targets without drawing a view of its own.
    void presented() noexcept { posed = beside = false; }
    [[nodiscard]] std::uint64_t staged() const noexcept { return tail; }
};

// Only a submitted picture consumes staged tail rows. The pose owner
// additionally publishes palette history, even if it had no visible runs.
template<class Tail, class PoseOwner>
void submitted(Frame& frame, bool target, Tail& tail, PoseOwner* owner) {
    tail.committed({frame.staged()});
    if (owner)
        owner->committed();
    frame.accepted(target);
}

} // namespace raysynapse::gpu::passes::deform
