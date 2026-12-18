// SPDX-License-Identifier: MIT
#pragma once

#include <chrono>
#include <cstdint>
#include <ostream>
#include <vector>

namespace measure {
// Keep the clock and data layout in sync with game.mjs. No allocation or
// printing during the measured loop. The optional GPU pass serializes dispatch.
class Frames {
    using Clock = std::chrono::steady_clock;
    using Ms = std::chrono::duration<double, std::milli>;
    struct Row {
        double start, cpu;
        unsigned width, height;
        bool won;
        double light = 0, scene = 0, resolve = 0, gpu = 0;
        std::uint64_t videoBytes = 0;
    };
    Clock::time_point origin_ = Clock::now();
    std::vector<Row> rows_;
    bool probe_ = false;

  public:
    explicit Frames(unsigned count) { rows_.reserve(count); }

    void next(Clock::time_point start, Clock::duration cpu, unsigned width, unsigned height, bool won) {
        rows_.push_back({Ms(start - origin_).count(), Ms(cpu).count(), width, height, won});
    }

    template <class Sample> void gpu(const Sample& sample) {
        auto& row = rows_.back();
        row.light = sample.lightMs;
        row.scene = sample.sceneMs;
        row.resolve = sample.resolveMs;
        row.gpu = sample.gpuMs;
        row.videoBytes = sample.videoBytes;
        probe_ = true;
    }

    void write(std::ostream& out) const {
        if (rows_.empty())
            return;
        const auto precision = out.precision(15);
        for (const auto& r : rows_) {
            out << "Sample " << r.start << ' ' << r.cpu << ' ' << r.width << ' ' << r.height << ' '
                << int(r.won);
            if (probe_)
                out << ' ' << r.light << ' ' << r.scene << ' ' << r.resolve << ' ' << r.gpu << ' '
                    << r.videoBytes;
            out << '\n';
        }
        out.precision(precision);
    }
};
} // namespace measure
