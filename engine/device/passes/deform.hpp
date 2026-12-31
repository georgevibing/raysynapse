// SPDX-License-Identifier: MIT
#pragma once

#include "../../render/bend.hpp"
#include "../../render/skinning.hpp"
#include "../rhi/types.hpp"

namespace engine::gpu::passes::deform {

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

// The pose which the views of one window frame share. Queue acceptance makes
// it available. A window attempt that reaches the adapter ends the sharing
// whatever becomes of it. A held or refused window starts another frame.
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
    // The window showed its targets without a view of its own.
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

inline constexpr std::uint64_t vertex = sizeof(render::Vertex);

struct Bend {
    unsigned groups;
    rhi::CopyRegion copy;
    Bend(const render::BendProfile& job, std::size_t source, std::size_t scratch,
         std::uint64_t offset, std::uint64_t destination)
        : groups(job.groups(source, scratch)), copy{job.outputBase * vertex, offset, job.count * vertex} {
        if (offset % vertex || !copy.fits(scratch * vertex, destination))
            throw std::invalid_argument("Invalid bend target");
    }
};

} // namespace engine::gpu::passes::deform
