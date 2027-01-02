// SPDX-License-Identifier: MIT
#pragma once
#include "../field.hpp"
#include "../graph/plan.hpp"
#include "../rhi/storage.hpp"
#include <memory>
#include <optional>
#include <span>

namespace raysynapse::gpu::passes::field {
struct Step {
    unsigned node, source, target, groups;
    detail::FieldDispatch dispatch;
};
// These values are admitted together for one submission. The graph cache
// deliberately excludes the readback tag and the chosen physical slot.
struct Controls {
    bool upload{}, clearStates{};
    unsigned buffers{}, start{}, result{};
    FieldCopy copy{};
    std::optional<unsigned> copySlot; // Physical binding for this submission only.
    bool operator==(const Controls& b) const {
        return upload == b.upload && clearStates == b.clearStates && buffers == b.buffers && start == b.start &&
               result == b.result && copySlot == b.copySlot && copy.tag == b.copy.tag && copy.first == b.copy.first &&
               copy.count == b.copy.count;
    }
};
struct Compiled;
struct Plan : Controls {
    std::span<const Step> steps; // Owned by this recording even if its cache entry is replaced.
    [[nodiscard]] const graph::Plan& compiled() const;

  private:
    friend class Schedule;
    std::shared_ptr<const Compiled> recording;
    rhi::Domain owner{};
    std::uint64_t serial{};
};

// The order of one field, whose state holds zeros before the first frame. A new recording supersedes any
// unsubmitted plan. Acceptance advances the source, independently of polling.
class Schedule {
  public:
    explicit Schedule(FieldProgram);
    [[nodiscard]] Plan prepare(const FieldFrame&, std::optional<unsigned> copySlot = std::nullopt);
    void check(const Plan&) const;
    // Returns the readback that the queue accepted. A superseded or repeated
    // notification returns none and leaves the simulation where it was.
    FieldCopy submitted(const Plan&) noexcept;
    [[nodiscard]] unsigned read() const noexcept { return source; }
    // Whether the queue took a frame.
    [[nodiscard]] bool started() const noexcept { return initialized; }

    const FieldProgram program;

  private:
    // One immutable recording per ping-pong phase. A graph only uses phase zero.
    std::array<std::shared_ptr<const Compiled>, 2> cache;
    rhi::Session session;
    std::uint64_t serial{};
    std::optional<Controls> pending;
    bool initialized{};
    unsigned source{};
};
} // namespace raysynapse::gpu::passes::field
