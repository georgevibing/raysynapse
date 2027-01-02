// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <vector>

namespace raysynapse::gpu::detail {

// A marker belongs to one submission of a profiler frame. The ordinal is
// independent of the native query pool, flight slot and graph pass count.
// Labels keep the profiler's existing lifetime contract (normally literals).
struct MarkerId {
    static constexpr unsigned limit = 256;
    std::uint64_t ticket = 0;
    unsigned ordinal = 0;
    const char* label = nullptr;

    [[nodiscard]] explicit operator bool() const noexcept { return ticket != 0; }
};

// Each start has its own end. The first 256 measurements remain useful even
// when more work follows. Device-loss labels use the same bound without
// requiring an active profiler, a timestamp feature or a free query slot.
class PairedMarkers {
  public:
    static constexpr unsigned capacity = 2 * MarkerId::limit;

    void reset(std::uint64_t ticket) {
        frame = ticket;
        labels.clear();
    }
    static void remember(std::vector<const char*>& names, const char* label) {
        if (names.size() < MarkerId::limit)
            names.push_back(label);
    }
    [[nodiscard]] MarkerId append(const char* label) {
        if (!frame || labels.size() >= MarkerId::limit)
            return {};
        const MarkerId id{frame, unsigned(labels.size()), label};
        labels.push_back(label);
        return id;
    }
    [[nodiscard]] std::uint64_t ticket() const noexcept { return frame; }
    [[nodiscard]] unsigned queries() const noexcept { return 2 * unsigned(labels.size()); }
    [[nodiscard]] static unsigned first(MarkerId id) noexcept { return 2 * id.ordinal; }

    template<class Read>
    void each(Read read) const {
        for (unsigned i = 0; i < labels.size(); ++i)
            read(MarkerId{frame, i, labels[i]});
    }

  private:
    std::uint64_t frame = 0;
    std::vector<const char*> labels;
};

// Adjacent markers share one timestamp. Truncation would charge the tail to
// the last label, so an overflow invalidates the entire measurement.
class BoundaryMarkers {
  public:
    static constexpr unsigned capacity = MarkerId::limit + 1;

    void reset(std::uint64_t ticket) noexcept {
        frame = ticket;
        size = 0;
    }
    [[nodiscard]] MarkerId append(const char* label) noexcept {
        if (!frame || size >= MarkerId::limit) {
            reset(0);
            return {};
        }
        return {frame, size++, label};
    }
    [[nodiscard]] std::uint64_t ticket() const noexcept { return frame; }
    [[nodiscard]] unsigned count() const noexcept { return size; }
    [[nodiscard]] unsigned queries() const noexcept { return size ? size + 1 : 0; }

  private:
    std::uint64_t frame = 0;
    unsigned size = 0;
};

} // namespace raysynapse::gpu::detail
