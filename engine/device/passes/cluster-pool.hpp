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

namespace engine::gpu::passes::selection {

inline constexpr const char* CLUSTERS = "Virtual geometry"; // The label of all buffers and programs.

// The clusters of a scene on the graphics card: a tree, which starts with the objects of the frame, and the pool of their pages.
// What goes where: clusters::Store. Both grow in play. The store then sends all of a longer tree again. A longer pool takes over
// what the shorter one held, in the first frame that is sent.
template<rhi::EffectDevice Gpu>
class ClusterPool {
  public:
    rhi::Asked<Gpu> tree{rhi::BufferDesc{.zeroed = true, .corners = true}};
    rhi::Asked<Gpu> pages{rhi::BufferDesc{.zeroed = true, .corners = true}, true};

    // Before a frame records: whether there is memory for a tree and a pool of these sizes.
    [[nodiscard]] rhi::Fit reserve(Gpu& gpu, std::uint64_t treeBytes, std::uint64_t poolBytes) {
        const auto fit = rhi::fits(gpu, CLUSTERS, {{tree, treeBytes}, {pages, poolBytes}});
        refused |= fit == rhi::Fit::no;
        return fit;
    }
    // Whether one of them could be longer if there were more memory, and what to call when there may be.
    [[nodiscard]] bool isShort() const { return refused; }
    void retry() {
        tree.retry(), pages.retry();
        refused = false;
    }

    // Once a frame, before it records: chooses the pages that come with it. Where they need a longer pool and there is no memory
    // for one, or this frame may not ask, they stay away. A store with Store::fits asks by itself.
    void turn(Gpu& gpu, clusters::Store& store, bool asks = true) {
        if (store.fits)
            store.turn(clusters::PACE);
        else
            store.turn(clusters::PACE, [&](std::uint64_t bytes) { return asks && reserve(gpu, 0, bytes) == rhi::Fit::yes; });
        // One outside its buffer would cost the device.
        for (const auto& c : store.copies)
            if (c.to + c.bytes.size() > (c.pool ? pages : tree).bytes())
                throw std::logic_error("The clusters of mesh " + std::to_string(c.mesh) + " lie outside their buffer");
    }
    // Then, before any step uses them: brings the pages and what the store changed in the tree, with the objects of this frame at its
    // start. A frame that draws nothing from clusters brings pages in all the same.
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
    // The graphics card got what record() brought. Until then it waits for a frame that gets there.
    void submitted(Gpu& gpu, clusters::Store& store) {
        store.copies.clear();
        clearedTree = tree.bytes(), clearedPages = pages.bytes();
        pages.settled(gpu);
    }
    // Whether a frame was sent that brought pages. The store does not bring those again.
    [[nodiscard]] bool used() const { return clearedTree; }
    // Gives all of it back.
    void release(Gpu& gpu) {
        tree.release(gpu), pages.release(gpu);
        clearedTree = clearedPages = 0;
    }

  private:
    static void clear(typename Gpu::Recorder& recorder, const rhi::Asked<Gpu>& at, std::uint64_t cleared) {
        if (at.bytes() != cleared) // Another one than in the last frame that was sent.
            recorder.zero(at.buffer());
    }
    void bring(Gpu& gpu, typename Gpu::Recorder& recorder, const clusters::Store& store, const rhi::Asked<Gpu>& to, bool pool, bool read) {
        if (!to) // No mesh has found room.
            return;
        const auto first = std::ptrdiff_t(pieces.size());
        for (const auto& c : store.copies)
            if (c.pool == pool)
                pieces.push_back({.at = c.to, .bytes = c.bytes});
        // Many pieces cost least in ascending order. Where two of them meet the later one counts, so then they stay in theirs.
        ascending = pieces;
        std::ranges::sort(ascending.begin() + first, ascending.end(), {}, [](const auto& piece) { return piece.at; });
        const auto meet = [](const auto& a, const auto& b) { return a.at + a.length() > b.at; };
        const bool apart = std::adjacent_find(ascending.begin() + first, ascending.end(), meet) == ascending.end();
        if (std::ranges::any_of(pieces, [](const auto& piece) { return piece.length() != 0; }))
            recorder.load(gpu, to.buffer(), apart ? ascending : pieces);
        else if (read) // The steps read what an earlier frame left there.
            recorder.order(std::array{rhi::Change<Gpu>{.buffer = &to.buffer(), .from = rhi::State::read, .to = rhi::State::read}});
    }
    std::vector<rhi::Piece<Gpu>> pieces, ascending; // Kept for their memory.
    std::uint64_t clearedTree = 0, clearedPages = 0;  // The lengths of those that a frame has cleared and used since.
    bool refused = false;
};

} // namespace engine::gpu::passes::selection
