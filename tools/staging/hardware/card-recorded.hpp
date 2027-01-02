// SPDX-License-Identifier: MIT
#pragma once
#include "../../../raysynapse/device/tests/passes/recorded.hpp"
#include <optional>

namespace hardware {
// A stand-in for offscreen.cpp that keeps what a frame records and is over when a test says so.
struct Card {
    using Gpu = raysynapse::gpu::test::Recorded;
    Card() { last = this; }
    ~Card() { last = nullptr; }
    [[nodiscard]] static std::string_view name() { return "Stand-in"; }
    [[nodiscard]] static raysynapse::gpu::rhi::Limits limits() { return {1u << 20, 4096, 1, true}; }
    void begin() {
        if (std::exchange(open, true))
            gpu.abandon();
        recording.emplace(gpu);
    }
    [[nodiscard]] Gpu::Recorder& recorder() { return *recording; }
    void submit() {
        recording->done();
        ++submissions, open = false, done = false;
        gpu.next();
    }
    [[nodiscard]] bool over() {
        if (lost)
            throw std::runtime_error("The stand-in was lost");
        if (done)
            finish();
        return done;
    }
    void drain() {
        finish();
        if (std::exchange(open, false)) // It never went out.
            gpu.abandon();
    }
    void finish() { gpu.world->idle = gpu.world->frame - 1; }

    Gpu gpu;
    std::optional<Gpu::Recorder> recording;
    bool open = false, done = true, lost = false;
    int submissions = 0;
    inline static Card* last = nullptr; // Of the only one that a test has open.
};
} // namespace hardware
