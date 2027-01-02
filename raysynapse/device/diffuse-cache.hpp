// SPDX-License-Identifier: MIT
#pragma once
#include "diffuse-mesh.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace raysynapse::gpu::detail {
// Device layout after the fixed light list, shadow pages and probe field.
// Only the trees survive a move of the grid. Their base never changes.
// Try a larger reservation on a packet and keep it once the draw submits.
struct DiffuseReservation {
    static constexpr unsigned gridLimit = 4u << 20;
    static constexpr unsigned treeLimit(unsigned draws) { return (12u << 20) * ((std::max(draws, 1u) + 511) / 512); }
    unsigned trees = 256u << 10, grid = 64u << 10;

    static unsigned grow(unsigned kept, std::size_t words, unsigned limit, const char* what) {
        if (words > limit / 4)
            throw std::length_error("Effects::diffuseLight needs " + std::to_string(words * 4) + " bytes for its " + what + ", at most " +
                                    std::to_string(limit) + ". Simplify the meshes that reflect light, or turn diffuseLight off");
        return std::max(kept, std::min(limit, std::bit_ceil(unsigned(words) * 4)));
    }
    void fitTrees(std::size_t words, unsigned draws) { trees = grow(trees, words, treeLimit(draws), "mesh trees"); }
    void fitGrid(std::size_t words) { grid = grow(grid, words, gridLimit, "grid"); }
    [[nodiscard]] unsigned bytes() const { return trees + grid; }
};

// An object leaving or entering the probe set can invalidate a stored hit
// without moving. Compare complete, draw-ordered sets only. A capped set
// can change merely because the camera scrolled past a selection boundary.
struct ProbeChanges {
    static constexpr unsigned limit = 4;
    struct Box {
        unsigned draw = UINT32_MAX;
        bool blocks = false;
        glm::vec3 lo{}, hi{};
    };
    std::array<Box, limit> boxes;
    unsigned count = 0;

    static bool local(glm::vec3 lo, glm::vec3 hi) {
        const auto size = hi - lo;
        const auto span = std::max({size.x, size.y, size.z});
        return glm::all(glm::greaterThanEqual(size, glm::vec3(0))) && span >= .2f && span <= 4 * DIFFUSE_SPACING;
    }

    template<class Previous, class Current>
    void select(glm::vec3 eye, unsigned capacity, unsigned before, Previous previous, unsigned now, Current current) {
        count = 0;
        if (!before || !now || before >= capacity || now >= capacity)
            return;
        std::array<float, limit> distances;
        distances.fill(std::numeric_limits<float>::max());
        unsigned i = 0, j = 0;
        while (i < before || j < now) {
            const auto a = i < before ? previous(i) : Box{};
            const auto b = j < now ? current(j) : Box{};
            i += a.draw <= b.draw;
            j += b.draw <= a.draw;
            if (a.draw == b.draw)
                continue;
            auto box = a.draw < b.draw ? a : b;
            if (!box.blocks || !local(box.lo, box.hi))
                continue;
            auto distance = glm::distance(eye, glm::clamp(eye, box.lo, box.hi));
            if (!(distance < distances.back()))
                continue;
            for (unsigned k = 0; k < limit; ++k)
                if (distance < distances[k]) {
                    std::swap(distances[k], distance);
                    std::swap(boxes[k], box);
                }
            count = std::min(count + 1, limit);
        }
    }
};

// Every updated probe reads the same previous field. The copy holds its key,
// state, illumination, visibility planes, offset and shape (snapshotField).
// Light points and contact overwrite this space later in the same view.
constexpr std::uint64_t probeSnapshotBytes(unsigned cells) {
    return std::uint64_t(cells) * 268 * sizeof(std::uint32_t);
}

// A slot and its ten-bit coordinates can repeat after a large camera cut.
// Once even the coarsest grid has no overlap, nothing in the old field can
// contribute. Match fieldSize and fieldSpacing in shaders/diffuse-grid.slang.
inline bool disjointProbeFields(glm::vec3 previous, glm::vec3 current, unsigned levels) {
    const auto spacing = DIFFUSE_SPACING * float(1u << (levels - 1));
    return glm::any(glm::greaterThanEqual(glm::abs(current - previous), glm::vec3(16, 8, 16) * spacing));
}

inline bool nearTurnPair(unsigned remaining) {
    return (remaining > 8) != (remaining % 4 == 2);
}

// A turn normally renews two levels at a time. In a static perspective
// view, spend the same 4096 groups on the forward half of all four.
// Freeze the wrapped columns for this turn, even if the eye moves.
struct ProbeColumns {
    unsigned packed = 0;
    unsigned rearAt = 8;
    glm::vec3 direction{0};

    static ProbeColumns begin(glm::vec3 eye, glm::vec3 forward) {
        const auto magnitude = glm::abs(forward);
        const bool z = magnitude.z > magnitude.x;
        const int axis = z ? 2 : 0;
        if (magnitude[axis] <= magnitude.y)
            return {};
        const bool negative = forward[axis] < 0.f;
        unsigned columns = z ? 8192u : 4096u;
        // Match fieldOrigin and fieldShift. Include the column nearest
        // the eye and the next seven along the dominant horizontal axis.
        for (unsigned level = 0; level < 4; ++level) {
            const float q = eye[axis] / (DIFFUSE_SPACING * float(1u << level)) - (z ? .43f : .37f);
            if (!std::isfinite(q))
                return {};
            const int centre = int(std::fmod(std::floor(q + .5f), 16.f));
            columns |= (unsigned(centre - (negative ? 7 : 0)) & 15u) << (16 + 4 * level);
        }
        return {.packed = columns, .direction = forward};
    }

    unsigned select(unsigned remaining, glm::vec3 forward, bool moved, unsigned& firstLevel) {
        if (!packed)
            return 0;
        // If the camera moves after k draws, give the rear the same k
        // draws. Both halves now have k phases at every level.
        const unsigned draw = 16 - remaining;
        if (draw && draw < rearAt && (moved || forward != direction))
            rearAt = draw;
        if (draw < rearAt)
            return packed;
        if (draw < 2 * rearAt)
            return packed ^ 0x88880000u;

        // Finish in the normal whole-level order, skipping the first k
        // visits to each pair. A second reversal cannot restart the sweep.
        unsigned skip[]{rearAt, rearAt};
        unsigned index = draw - 2 * rearAt;
        for (unsigned left = 16; left; --left) {
            const bool nearPair = nearTurnPair(left);
            if (skip[nearPair])
                --skip[nearPair];
            else if (!index) {
                firstLevel = nearPair ? 0u : 2u;
                break;
            } else
                --index;
        }
        return 0;
    }
};

struct ProbeLight {
    glm::vec3 direction{0};
    float total = 0, sun = 0;
    unsigned haste = 0;
    std::uint16_t turn = 0, pendingSun = 0;
    ProbeColumns columns;

    // A new blocker can miss the whole rear sweep and then wait for the
    // ordinary stagger or another turn. Retain its bounds across a bucket
    // boundary in the last eight draws and the first draw after the sweep.
    bool retainMovers(unsigned update) const {
        return columns.packed && turn <= 8 && update % 8 == 0;
    }

    // Compare an upper bound on the change of the cosine term at fixed power
    // with the same quarter-of-scene threshold used for a brightness jump.
    void observe(glm::vec3 towards, float energy, float power, bool first, bool clouds) {
        const float length = glm::length(towards);
        const auto unit = length > 0 ? towards / length : glm::vec3(0);
        const float threshold = .25f * std::max(total, power);
        // Until all eight angular phases have seen a brighter sun, a few
        // new hits can point the mean reflection at an unrelated blocker.
        if (first)
            haste = turn = pendingSun = 0;
        else if (power - total > threshold && energy - sun > threshold)
            pendingSun = 8;
        else if (sun - energy > threshold)
            pendingSun = 0;
        if (clouds || (!first && std::abs(total - power) > threshold))
            haste = 24;
        if (haste)
            turn = 0;
        else if (!first && !turn && std::min(sun, energy) * glm::distance(direction, unit) > threshold)
            turn = 16;
        direction = unit;
        sun = energy;
        total = power;
    }
};

// Prepare on a copy. Until submission the origin, light and counters must
// still describe the probes that the next view will actually read.
struct ProbeView {
    ProbeLight light;
    glm::vec3 eye{0};
    std::uint64_t pixels = 0;
    unsigned target = UINT32_MAX, idle = 0, rest = 0, refill = 0;

    bool select(unsigned candidate, std::uint64_t area, glm::vec3 camera, bool windowActive, bool cold) {
        if (candidate != UINT32_MAX) {
            if (windowActive)
                return false;
            if (!cold && candidate != target && area <= pixels && ++idle <= 8)
                return false;
        }
        target = candidate;
        pixels = area;
        eye = camera;
        idle = 0;
        return true;
    }
};

struct ProbeSchedule {
    unsigned level = 0, passes = 1;
    unsigned refill = 0; // Leading draws left after this one submits.
    unsigned levels = 1;

    // Hit records occupy all four snapshot levels during a fresh software solve.
    // Even one mover can replace a plane that another workgroup is reading.
    bool reuseHits(bool first, bool software, unsigned movers) const {
        return first && software && !movers && level == 0 && levels == 4 && passes == 32;
    }
};

inline ProbeSchedule probeSchedule(unsigned update, unsigned settle, bool replace, bool haste, unsigned refill,
                                   unsigned turn = 0) {
    if (settle)
        return {.passes = settle, .levels = 4};
    // During cooldown a cut still overwrites every slot once. For two draws
    // spend the same four levels of work on the nearest probes alone. After
    // seven more full updates every level has its eight turns of captureField.
    if (replace)
        return {.refill = 9, .levels = 4};
    if (refill > 7)
        return {.passes = 4, .refill = refill - 1};
    if (refill)
        return {.refill = refill - 1, .levels = 4};
    if (haste)
        return {.levels = 4};
    // A turn renews eight phases per level. Start near the camera, but
    // visit the other pair every fourth draw so distant walls respond too.
    if (turn) {
        const bool nearPair = nearTurnPair(turn);
        return {.level = nearPair ? 0u : 2u, .levels = 2};
    }
    constexpr unsigned levels[]{0, 1, 0, 2, 0, 1, 0, 3};
    return {.level = levels[update % 8]};
}

inline void advanceProbeLight(ProbeLight& light, const ProbeSchedule& schedule, bool restarted) {
    light.haste -= light.haste > 0;
    // A restart replaces the old rays. A partial update may leave an
    // entire coarse level untouched, even if it takes several passes.
    if (restarted)
        light.pendingSun = 0;
    else if (schedule.levels == 4)
        light.pendingSun = std::uint16_t(light.pendingSun - std::min<unsigned>(light.pendingSun, schedule.passes));
    if (schedule.levels == 2)
        --light.turn;
    else {
        light.columns = {};
        if (restarted)
            light.turn = 0;
    }
}

// Relocate one complete, internally built mesh from the previous packing.
// The nine words before the root hold eight absolute sample addresses
// (zero means absent) and a float area. Every node has an absolute end
// address and a leaf count. Triangles themselves contain only floats.
inline unsigned copyDiffuseTree(std::span<const std::uint32_t> old, unsigned root, unsigned base,
                                std::vector<std::uint32_t>& next) {
    const unsigned start = root - base - 9;
    const unsigned end = old[root - base + 3] - base;
    const auto at = unsigned(next.size());
    next.insert(next.end(), old.begin() + start, old.begin() + end);
    if (at == start)
        return root;
    const auto move = [start, at](unsigned address) { return address - start + at; };
    for (unsigned i = at; i < at + 8; ++i)
        if (next[i])
            next[i] = move(next[i]);
    for (auto node = at + 9; node < next.size(); node += 8 + next[node + 7] * 9)
        next[node + 3] = move(next[node + 3]);
    return move(root);
}
} // namespace raysynapse::gpu::detail
