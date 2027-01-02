// SPDX-License-Identifier: MIT
#pragma once

#include "../clusters.hpp"
#include <bitset>

namespace raysynapse::gpu::passes::pages {

// The CPU cache has already selected point faces, spot maps, sun cascades and
// tiles. A batch borrows those decisions for one recording. The layer index
// persists across frames. The change index addresses this view's constants
// and its pair of static and moving cluster views.
class Batch {
    using Update = render::shadows::Update;
    using Still = render::shadows::Still;
    std::span<const Update> changes;
    std::size_t first = 0;

    Batch(std::span<const Update> part, std::size_t offset) : changes(part), first(offset) {}

  public:
    Batch() = default;
    Batch(std::span<const std::uint32_t> words, std::span<const Update> updates,
          unsigned side, std::size_t layers, bool cached) : changes(updates) {
        std::bitset<render::shadows::capacity(128)> seen;
        if (words.empty() || !side || words.front() != side || words.size_bytes() > render::shadows::MAX_BYTES ||
            !layers || layers > seen.size() || changes.size() > layers)
            throw std::invalid_argument("Shadow page schedule does not fit the pool");
        for (const auto& page : changes) {
            if (page.slot >= layers || seen.test(page.slot))
                throw std::invalid_argument("Invalid or repeated shadow layer");
            seen.set(page.slot);
            if (page.still < Still::none || page.still > Still::load ||
                (page.still != Still::none && !cached) || (page.still == Still::none && !page.movers.empty()) ||
                (!page.clears() && !page.draws.empty()))
                throw std::invalid_argument("Invalid shadow page copy");
        }
    }

    [[nodiscard]] bool empty() const { return changes.empty(); }
    [[nodiscard]] std::size_t draws() const {
        std::size_t count = 0;
        for (const auto& page : changes)
            count += page.draws.size() + page.movers.size();
        return count;
    }

    // Writes the constants of each change, by its index.
    template<class Frame, class Write>
    void constants(float packed, float time, Write write) const {
        for (std::size_t i = 0; i < changes.size(); ++i) {
            write(first + i, Frame{changes[i].matrix, {packed, time, 0, 0}});
        }
    }

    // One cluster result can be consumed by several pages. Finish those pages
    // before another turn overwrites the indirect arguments.
    template<class Select, class Record>
    void turns(const clusters::Lists* lists, Select select, Record record) const {
        if (!lists)
            return record(*this);
        if (lists->changes.data() != changes.data() || lists->changes.size() != changes.size() ||
            (!changes.empty() && lists->turns() <= clusters::SHADOWS))
            throw std::invalid_argument("Stale shadow cluster schedule");
        std::size_t at = 0;
        for (unsigned turn = clusters::SHADOWS; turn < lists->turns(); ++turn) {
            const auto part = lists->changed(turn);
            if (part.empty() || part.size() > changes.size() - at || part.data() != &changes[at])
                throw std::invalid_argument("Incomplete shadow cluster schedule");
            at += part.size();
        }
        if (at != changes.size())
            throw std::invalid_argument("Incomplete shadow cluster schedule");
        at = 0;
        for (unsigned turn = clusters::SHADOWS; turn < lists->turns(); ++turn) {
            const auto part = lists->changed(turn);
            if (lists->parts[turn].active())
                select(turn);
            record(Batch(part, at));
            at += part.size();
        }
    }

    // With independent layout tracking, a backend can finish a layer before
    // starting the next one. Its clear, copy and loaded draws are unchanged.
    template<class Record>
    void layers(Record record) const {
        for (std::size_t i = 0; i < changes.size(); ++i)
            record(first + i, changes[i], Batch(changes.subspan(i, 1), first + i));
    }

    // Backends can enumerate the same transfers to batch barriers around them.
    template<class Copy>
    void copies(Copy copy) const {
        for (const auto& page : changes)
            if (page.still != Still::none)
                copy(page.slot, page.saves());
    }

    template<class Draw, class Transfer>
    void record(Draw draw, Transfer transfer) const {
        for (std::size_t i = 0; i < changes.size(); ++i)
            if (changes[i].clears())
                draw(first + i, changes[i], changes[i].draws, true);
        // Save clean depth before adding any movers. A load is required even
        // on the update where the last moving caster leaves a page.
        transfer(*this);
        for (std::size_t i = 0; i < changes.size(); ++i)
            if (!changes[i].movers.empty())
                draw(first + i, changes[i], changes[i].movers, false);
    }
};
} // namespace raysynapse::gpu::passes::pages
