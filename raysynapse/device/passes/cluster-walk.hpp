// SPDX-License-Identifier: MIT
#pragma once

#include "../clusters.hpp"
#include "../visibility.hpp"
#include "../rhi/types.hpp"

namespace raysynapse::gpu::passes::selection {

using Round = clusters::Current::Rounds;

struct Dispatch {
    rhi::ByteRange arguments;
    bool indices;
};

// The argument buffer holds four compute prefixes and two sets of draws.
// Every control kernel writes data consumed by the following indirect step.
// Callbacks provide native binding, encoder scopes and publication barriers.
template<class Program>
struct Walk {
    // A retry can need the second round even if nothing was hidden. Looking
    // advances the cadence history, so consult it only if it affects the choice.
    template<class Pace>
    [[nodiscard]] static bool again(unsigned turn, unsigned tries, bool depth, bool hides, Pace pace) {
        return turn == clusters::PICTURE && depth && (tries || (hides && pace()));
    }
    struct Kernels {
        const Program &next, &retry, &later, &step, &records, &plan, &groups, &bins, &indices, &draws;
    };

    template<class Control, class Indirect>
    static void record(unsigned turn, unsigned steps, unsigned tries, bool second, std::uint64_t capacity,
                       const Kernels& programs, Control control, Indirect indirect) {
        using namespace clusters;
        if (turn >= TURNS || (second && turn != PICTURE) || tries > RETRIES + 1 ||
            steps > render::clusters::MOST_STEPS)
            throw std::invalid_argument("Invalid cluster walk");
        if (!rhi::ByteRange{0, 4ull * Room::arguments()}.fits(capacity))
            throw std::invalid_argument("Cluster arguments exceed their buffer");

        const auto run = [&](const Program& program, Argument at) {
            static_assert(INDEX_ARGS + 3 <= DRAW_ARGS);
            indirect(program, Dispatch{{4ull * at, 12}, at == INDEX_ARGS});
        };
        for (unsigned attempt = 0; attempt <= tries; ++attempt) {
            if (attempt || second)
                control(attempt ? programs.retry : programs.next);
            if (second) {
                run(programs.later, LATER_ARGS);
                run(programs.records, RECORD_ARGS);
            }
            for (unsigned level = second ? 1u : 0u; level < steps; ++level) {
                control(programs.step);
                run(programs.records, RECORD_ARGS);
            }
            control(programs.plan);
            run(programs.groups, GROUP_ARGS);
        }
        control(programs.bins);
        run(programs.indices, INDEX_ARGS);
        control(programs.draws);
    }
};

// A single-round shadow turn can have more bins than the camera. The
// recovery prefix belongs to the camera alone.
template<class Draw>
void draw(unsigned bin, unsigned cameraBins, Round rounds, std::uint64_t capacity, Draw emit) {
    if (rounds == Round::none)
        return;
    if ((rounds != Round::first && rounds != Round::second && rounds != Round::both) ||
        bin >= clusters::MOST_BINS || cameraBins > clusters::MOST_BINS ||
        (rounds != Round::first && bin >= cameraBins))
        throw std::invalid_argument("Invalid cluster draw bin");
    constexpr auto stride = sizeof(gpu::visibility::Indexed);
    static_assert(stride == 20);
    const rhi::ByteRange first{4ull * clusters::DRAW_ARGS + stride * bin, stride};
    const rhi::ByteRange second{first.offset + stride * cameraBins, stride};
    if (!(rounds == Round::first ? first : second).fits(capacity))
        throw std::invalid_argument("Cluster draw exceeds its buffer");
    if (rounds != Round::second)
        emit(first.offset);
    if (rounds != Round::first)
        emit(second.offset);
}

// Ordinary runs use the hidden-object test's own second round when active.
// Cluster coverage never suppresses a draw with no replacement in this view.
[[nodiscard]] inline bool split(const clusters::Current& current, std::span<const unsigned> ids, bool testing,
                  std::vector<unsigned>& ordinary, std::vector<unsigned>& selected) {
    ordinary.clear();
    selected.clear();
    const bool include = testing || (current.rounds != Round::second && current.rounds != Round::none);
    for (const auto id : ids) {
        if (current.bin(id) != clusters::NONE) {
            if (current.rounds != Round::none)
                selected.push_back(id);
        } else if (include)
            ordinary.push_back(id);
    }
    return include;
}

} // namespace raysynapse::gpu::passes::selection
