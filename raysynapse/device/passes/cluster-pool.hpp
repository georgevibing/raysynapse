// SPDX-License-Identifier: MIT
#pragma once

#include "../clusters.hpp"
#include "../rhi/effects.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace raysynapse::gpu::passes::selection {

inline constexpr const char* CLUSTERS = "Virtual geometry"; // Label of all buffers and programs.

// GPU storage for the clusters of a scene: a tree buffer, which starts with the objects of the frame, and a pool of cluster
// pages. Layout: clusters::Store. Both can grow. A longer tree is uploaded again completely. A longer pool gets a copy of
// the previous content in the first submitted frame.
template<rhi::EffectDevice Gpu>
class ClusterPool {
  public:
    rhi::Asked<Gpu> tree{rhi::BufferDesc{.zeroed = true, .corners = true}};
    rhi::Asked<Gpu> pages{rhi::BufferDesc{.zeroed = true, .corners = true}, true};

    // Call before a frame records. Returns whether there is memory for a tree and a pool of these sizes.
    [[nodiscard]] rhi::Fit reserve(Gpu& gpu, std::uint64_t treeBytes, std::uint64_t poolBytes) {
        const auto fit = rhi::fits(gpu, CLUSTERS, {{tree, treeBytes}, {pages, poolBytes}});
        refused |= fit == rhi::Fit::no;
        return fit;
    }
    // Whether an allocation was refused. retry() clears this when more memory may be available.
    [[nodiscard]] bool isShort() const { return refused; }
    void retry(rhi::Retry why = rhi::Retry::change) {
        tree.retry(why), pages.retry(why);
        refused = false;
    }

    // Call once per frame, before it records: selects the pages to upload. Pages that need a longer pool are skipped if
    // there is no memory for it, or if `asks` is false. A store with Store::fits requests memory itself.
    void turn(Gpu& gpu, clusters::Store& store, bool asks = true) {
        if (store.fits)
            store.turn(clusters::PACE);
        else
            store.turn(clusters::PACE, [&](std::uint64_t bytes) { return asks && reserve(gpu, 0, bytes) == rhi::Fit::yes; });
        // A copy outside of its buffer would cause a lost device.
        for (const auto& c : store.copies)
            if (c.to + c.bytes.size() > (c.pool ? pages : tree).bytes())
                throw std::logic_error("The clusters of mesh " + std::to_string(c.mesh) + " lie outside their buffer");
    }
    // Uploads the pages and the changes of the tree, with the objects of this frame at its start. Call before any cluster
    // pass. Also uploads pages in a frame that draws no clusters.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const clusters::Store& store, const clusters::Lists* lists) {
        clear(recorder, tree, clearedTree);
        clear(recorder, pages, clearedPages);
        const auto objects = lists ? std::as_bytes(std::span(lists->entries)) : std::span<const std::byte>();
        const auto bodies = lists ? std::as_bytes(std::span(lists->bodies.rows)) : std::span<const std::byte>();
        pieces.assign({{.at = 0, .bytes = objects}, {.at = objects.size(), .bytes = bodies}});
        bring(gpu, recorder, store, tree, false, lists);
        pieces.clear();
        typename Gpu::Source old;
        if (const auto& before = pages.before()) {
            old = gpu.source(before->buffer);
            pieces.push_back({.at = 0, .from = &old, .size = before->bytes});
        }
        bring(gpu, recorder, store, pages, true, lists);
    }
    // Call after submission. Until then the uploads of record() stay pending.
    void submitted(Gpu& gpu, clusters::Store& store) {
        store.copies.clear();
        clearedTree = tree.bytes(), clearedPages = pages.bytes();
        pages.settled(gpu);
    }
    // Whether a submitted frame has uploaded pages. The store does not upload those again.
    [[nodiscard]] bool used() const { return clearedTree; }
    // Releases both buffers.
    void release(Gpu& gpu) {
        tree.release(gpu), pages.release(gpu);
        clearedTree = clearedPages = 0;
    }

  private:
    static void clear(typename Gpu::Recorder& recorder, const rhi::Asked<Gpu>& at, std::uint64_t cleared) {
        if (at.bytes() != cleared) // Not the buffer of the last submitted frame.
            recorder.zero(at.buffer());
    }
    void bring(Gpu& gpu, typename Gpu::Recorder& recorder, const clusters::Store& store, const rhi::Asked<Gpu>& to, bool pool, bool read) {
        if (!to) // No mesh is in the pool.
            return;
        const auto first = std::ptrdiff_t(pieces.size());
        for (const auto& c : store.copies)
            if (c.pool == pool)
                pieces.push_back({.at = c.to, .bytes = c.bytes});
        // Pieces in ascending order cost least. If two overlap the later one applies, so the original order is kept.
        ascending = pieces;
        std::ranges::sort(ascending.begin() + first, ascending.end(), {}, [](const auto& piece) { return piece.at; });
        const auto meet = [](const auto& a, const auto& b) { return a.at + a.length() > b.at; };
        const bool apart = std::adjacent_find(ascending.begin() + first, ascending.end(), meet) == ascending.end();
        if (std::ranges::any_of(pieces, [](const auto& piece) { return piece.length() != 0; }))
            recorder.load(gpu, to.buffer(), apart ? ascending : pieces);
        else if (read) // The passes read what an earlier frame wrote.
            recorder.order(std::array{rhi::Change<Gpu>{.buffer = &to.buffer(), .from = rhi::State::read, .to = rhi::State::read}});
    }
    std::vector<rhi::Piece<Gpu>> pieces, ascending; // Reused to avoid allocations.
    std::uint64_t clearedTree = 0, clearedPages = 0;  // Sizes of the buffers that a submitted frame has cleared.
    bool refused = false;
};

} // namespace raysynapse::gpu::passes::selection
