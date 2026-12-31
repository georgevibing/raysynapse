// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/imports.hpp"
#include <stdexcept>

namespace engine::gpu::passes {

// Only the final list can contain these operations. Earlier scene, upload
// and provider submissions have their own owners and completion signals.
// A lease is a checked identity table. Native ownership stays with the
// view slot or, for WebGPU, the submitted command buffer.
struct FrameImports {
    rhi::Lease<16> field;

    template<class Completed>
    void retire(Completed completed) {
        if (field.state() == rhi::QueueState::idle) return;
        const auto ticket = field.ticket();
        if (field.state() != rhi::QueueState::submitted || !completed(ticket.serial) || !field.complete(ticket))
            throw std::logic_error("The GPU has not released this recording");
    }

    void eachLease(auto visit) {
        if (field.state() != rhi::QueueState::idle)
            visit(field);
    }

    void submitting() { rhi::pinImports(*this); }

    void rejected() noexcept { field.rejected(); }

    void submitted(std::uint64_t serial) noexcept {
        rhi::signalImports(*this, serial);
    }

    void finished(std::uint64_t serial, bool success) noexcept {
        if (field.state() == rhi::QueueState::idle) return;
        if (!success || !field.complete({field.ticket().domain, serial}))
            field.quarantine();
    }

    // Leaving the recorder cannot release an accepted or uncertain list.
    struct Recording {
        FrameImports& imports;
        ~Recording() { (void)imports.field.abandon(); }
    };
};

} // namespace engine::gpu::passes
