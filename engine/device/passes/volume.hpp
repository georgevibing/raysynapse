// SPDX-License-Identifier: MIT
#pragma once
#include "../volume.hpp"
#include <bit>
#include <limits>

namespace engine::gpu::passes::volume {

inline constexpr unsigned turns = 4;
inline constexpr unsigned sweeps = 9; // Pressure starts at one and must finish at zero.
static_assert(sweeps % 2 == 1 && maxVolumes <= 32);

enum class Pass { voxels, advect, diverge, pressure, project, fly, measure, settle, follow };

// The mask addresses distance-sorted jobs in this view. The slot on the job
// addresses persistent gas and its two images, independently of sort order.
struct Selection {
    std::uint32_t jobs = 0;

    template <class Record>
    void indices(Record record) const {
        for (auto mask = jobs; mask; mask &= mask - 1)
            record(unsigned(std::countr_zero(mask)));
    }

    template <class Record>
    void each(const detail::VolumeFrame& frame, Record record) const {
        indices([&](unsigned j) { record(j, frame.jobs[j]); });
    }

    // Flame reduction and half-resolution illumination share this footprint.
    static glm::uvec3 groups(const detail::VolumeJob& job) { return (job.cells + 7u) / 8u; }
};

// The gas moves on in every view. It draws unless the view shows something else than light.
template <class Effects>
[[nodiscard]] bool shown(const Effects& effects) {
    return effects.measurement != decltype(effects.measurement)::illuminance && !effects.finish.inspectsSurface();
}

struct Batch : Selection {
    Pass pass;
    unsigned turn, target;

    constexpr Batch(Pass kernel = Pass::voxels, std::uint32_t mask = 0, unsigned step = 0, unsigned output = 0)
        : Selection{mask}, pass(kernel), turn(step), target(output) {}

    [[nodiscard]] glm::uvec3 groups(const detail::VolumeJob& job) const {
        switch (pass) {
        case Pass::fly:
            return {(unsigned(job.view.sparks.x) + 63) / 64, 1, 1};
        case Pass::measure:
            return Selection::groups(job);
        case Pass::settle:
        case Pass::follow:
            return {1, 1, 1};
        default:
            return job.cells / 4u;
        }
    }
    [[nodiscard]] unsigned constants(const detail::VolumeJob& job) const {
        return pass == Pass::fly ? unsigned(job.steps.size()) - 1 : turn;
    }
    [[nodiscard]] unsigned gas(unsigned initial) const { return initial ^ (turn & 1u); }
};

inline unsigned latest(const detail::VolumeJob& job, unsigned initial) {
    return initial ^ (unsigned(job.steps.size()) & 1u);
}

// What a slot has on the graphics card. Only a list that was submitted changes it.
struct Gas {
    static constexpr std::uint64_t never = ~std::uint64_t(0);
    unsigned now = 0;  // Which of the two images is the latest.
    bool fresh = true; // Nothing has cleared the cells yet.
    // Versions of the picture of its solids: the one that is there, and the one that this list may bring.
    std::uint64_t painted = never, painting = never;
};

// One command list. The persistent slots and the plan outlive recording.
// Abandoning a list drops these references without consuming any steps.
class Pending {
  public:
    Pending() = default;
    Pending(const Pending&) = delete;
    Pending& operator=(const Pending&) = delete;

    // `index` returns the Gas of a slot.
    template <class Index>
    void encoded(detail::VolumePlan& input, const detail::VolumeFrame& frame, Index index) {
        plan = &input;
        count = flips = done = earlier = 0;
        for (const auto& job : frame.jobs) {
            auto& gas = index(job.slot);
            done |= 1u << job.slot;
            if (job.voxels && gas.painting != input.patternVersion(job.slot))
                earlier |= 1u << job.slot;
            flips |= std::uint32_t(job.steps.size() % 2) << count;
            slots.at(count++) = &gas;
        }
    }

    void submitted() noexcept {
        if (!plan)
            return;
        for (unsigned i = 0; i < count; ++i) {
            auto& gas = *slots[i];
            gas.now ^= flips >> i & 1u;
            gas.fresh = false;
            gas.painted = gas.painting;
        }
        plan->recorded(done, earlier);
        plan = nullptr;
    }

  private:
    detail::VolumePlan* plan = nullptr;
    std::array<Gas*, maxVolumes> slots;
    std::uint32_t flips = 0, done = 0, earlier = 0;
    unsigned count = 0;
};

inline unsigned checkedCount(float value, unsigned limit) {
    if (!(value >= 0 && value <= float(limit) && float(unsigned(value)) == value))
        throw std::invalid_argument("Invalid spark or lamp count");
    return unsigned(value);
}

// A batch writes disjoint regions. Finish all its regions before the next
// batch, except for lamp updates which may share a destination. The backend
// owns synchronization and publishes the new gas index on its own timeline.
class Schedule {
  public:
    void prepare(const detail::VolumeFrame& frame, std::size_t capacity, std::size_t lamps) {
        count = 0;
        light = {};
        if (frame.jobs.size() > maxVolumes || !frame.layerScale)
            throw std::invalid_argument("Invalid smoke layer or job count");
        std::uint32_t slots = 0, solids = 0, sparks = 0, follow = 0, visible = 0;
        std::array<std::uint32_t, turns> active{};
        for (unsigned j = 0; j < frame.jobs.size(); ++j) {
            const auto& job = frame.jobs[j];
            if (job.slot >= capacity || job.slot >= maxVolumes || (slots & (1u << job.slot)) || job.steps.size() > turns)
                throw std::invalid_argument("Invalid volume slot or step count");
            slots |= 1u << job.slot;
            for (int axis = 0; axis < 3; ++axis)
                if (job.cells[axis] < 8 || job.cells[axis] > detail::volumeAxis || job.cells[axis] % 4)
                    throw std::invalid_argument("Invalid volume grid");
            const auto particles = checkedCount(job.view.sparks.x, maxVolumeSparks);
            const auto lights = checkedCount(job.view.follow.x, maxVolumeLamps);
            const auto bit = 1u << j;
            for (unsigned i = 0; i < job.steps.size(); ++i)
                active[i] |= bit;
            if (job.voxels)
                solids |= bit;
            if (particles)
                sparks |= bit;
            if (job.visible)
                visible |= bit;
            if (lights) {
                // Vulkan may be given fewer lamps than the original plan.
                bool bound = true;
                for (unsigned i = 0; i < lights; ++i)
                    bound &= job.view.own[int(i)] < lamps;
                if (bound)
                    follow |= bit;
            }
        }
        const auto add = [&](Batch batch) {
            if (batch.jobs)
                batches[count++] = batch;
        };
        add({Pass::voxels, active[0] & solids});
        for (unsigned i = 0; i < turns && active[i]; ++i) {
            add({Pass::advect, active[i], i});
            add({Pass::diverge, active[i], i, 1});
            for (unsigned sweep = 0; sweep < sweeps; ++sweep)
                add({Pass::pressure, active[i], i, sweep % 2});
            add({Pass::project, active[i], i});
        }
        add({Pass::fly, active[0] & sparks});
        add({Pass::measure, active[0]});
        add({Pass::settle, active[0]});
        add({Pass::follow, follow});
        light.jobs = visible;
    }

    [[nodiscard]] std::span<const Batch> simulation() const { return std::span(batches).first(count); }
    [[nodiscard]] const Selection& lighting() const { return light; }
    [[nodiscard]] bool follows() const { return count && batches[count - 1].pass == Pass::follow; }

  private:
    std::array<Batch, 1 + turns * (sweeps + 3) + 4> batches{};
    unsigned count = 0;
    Selection light;
};

// The view and scratch use distinct, dedicated images (level 0, layer 0).
// Identify backing textures, never descriptors or alternate views of them.
// A D3D12 view without heat can omit the full-resolution copy entirely.
struct Targets {
    std::uint64_t colour, depth, checker, light, bend, snapshot;
    glm::uvec2 size, layerCapacity, copyCapacity;

    bool operator==(const Targets&) const = default;
};

inline constexpr int heatMargin = 26;
inline glm::uvec2 layerSize(glm::uvec2 size, unsigned scale) {
    constexpr auto limit = unsigned((std::numeric_limits<int>::max)() - heatMargin);
    if (!size.x || !size.y || size.x > limit || size.y > limit || (scale != 1 && scale != 2))
        throw std::invalid_argument("Invalid smoke view or scale");
    return (size + scale - 1u) / scale;
}

// Freeze the slot and gas version used by lighting. No simulation steps or
// references to mutable jobs survive preparation of this view.
struct Plume {
    unsigned slot, gas, sparks;
    detail::VolumeRect rect;
};

// One distance-sorted run, borrowed by the native render passes below.
// Smoke is clipped to its projected box. Sparks can leave it.
struct Group {
    std::span<const Plume> plumes;
    int scale;
    std::span<const detail::VolumeRect> here;
    Selection smoke, streaks;
    unsigned first, speaker;
    bool haze;

    template <class Draw>
    void march(Draw draw) const {
        smoke.indices([&](unsigned i) { draw(i, plumes[i], plumes[i].rect.over(scale)); });
    }

    template <class Draw>
    void sparks(Draw draw) const {
        streaks.indices([&](unsigned i) { draw(i, plumes[i].slot, plumes[i].sparks); });
    }
};

// Blends can reuse checkerboard depth. A glass or opaque depth write ends
// that version, even if the next group covers a disjoint region.
class Composition {
  public:
    template <class Index>
    void open(const detail::VolumeFrame& frame, Targets images, Index initial) {
        bound = {};
        cached = false;
        layer = layerSize(images.size, frame.layerScale);
        scale = int(frame.layerScale);
        count = frame.jobs.size();
        if (frame.jobs.size() > maxVolumes || glm::any(glm::greaterThan(layer, images.layerCapacity)))
            throw std::invalid_argument("Invalid smoke layer capacity");
        const std::array ids{images.colour, images.depth, images.checker, images.light, images.bend, images.snapshot};
        for (std::size_t i = 0; i < ids.size(); ++i) {
            if (!ids[i] && i + 1 < ids.size())
                throw std::invalid_argument("Missing smoke attachment");
            for (std::size_t j = 0; j < i; ++j)
                if (ids[i] == ids[j])
                    throw std::invalid_argument("Aliased smoke attachments");
        }
        all.clear();
        all.reserve(frame.jobs.size());
        here.reserve(frame.jobs.size());
        visible = heat = sparks = 0;
        for (unsigned j = 0; j < frame.jobs.size(); ++j) {
            const auto& job = frame.jobs[j];
            if (!job.visible)
                continue;
            if (job.rect.empty() || glm::any(glm::lessThan(job.rect.low, glm::ivec2(0))) ||
                glm::any(glm::greaterThan(job.rect.high, glm::ivec2(images.size))))
                throw std::invalid_argument("Invalid smoke bounds");
            const auto gas = latest(job, initial(job.slot));
            if (gas > 1)
                throw std::invalid_argument("Invalid smoke gas index");
            plumes[j] = {job.slot, gas, checkedCount(job.view.sparks.x, maxVolumeSparks), job.rect};
            all.push_back(job.rect);
            visible |= 1u << j;
            if (job.bends())
                heat |= 1u << j;
            if (plumes[j].sparks)
                sparks |= 1u << j;
        }
        if (heat && (!images.snapshot || glm::any(glm::greaterThan(images.size, images.copyCapacity))))
            throw std::invalid_argument("Missing or short heat snapshot");
        // Even a plume skipped by the first group needs initialized depth.
        detail::joinRects(all);
        for (auto& rect : all)
            rect = rect.over(scale);
        bound = images;
    }

    [[nodiscard]] glm::uvec2 extent() const noexcept { return layer; }
    void depthChanged() noexcept { cached = false; }

    template <class Depth, class March, class Copy, class Join, class Start = decltype([](bool) {})>
    void record(std::size_t begin, std::size_t end, Targets current,
                Depth depth, March march, Copy copy, Join join, Start start = {}) {
        if (!bound.depth || current != bound) {
            cached = false;
            throw std::invalid_argument("Stale smoke attachments");
        }
        if (begin > end || end > count) {
            cached = false;
            throw std::invalid_argument("Invalid smoke layer interval");
        }
        const auto selected = visible & std::uint32_t((1ull << end) - (1ull << begin));
        if (!selected)
            return;
        here.clear();
        const Selection smoke{selected};
        smoke.indices([&](unsigned i) { here.push_back(plumes[i].rect); });
        detail::joinRects(here);
        const auto hot = heat & selected;
        // The join shader needs constants that enable distortion if any
        // plume in this group contributes heat. Preserve the last such job.
        const auto speaker = unsigned(std::bit_width(hot ? hot : selected) - 1);
        const Group group{std::span(plumes).first(count), scale, here, smoke, {selected & sparks},
                          unsigned(std::countr_zero(selected)), speaker, hot != 0};

        // An exception abandons the command list. Only a complete group
        // can lend its depth to the next group on that list.
        const bool refresh = !cached;
        cached = false;
        start(refresh);
        if (refresh)
            depth(group, std::span<const detail::VolumeRect>(all));
        march(group);
        if (hot) {
            std::array<detail::VolumeRect, maxVolumes> behind;
            std::size_t n = 0;
            for (const auto& r : here)
                behind[n++] = {glm::max(r.low - heatMargin, glm::ivec2(0)),
                               glm::min(r.high + heatMargin, glm::ivec2(bound.size))};
            copy(std::span<const detail::VolumeRect>(behind).first(n));
        }
        join(group); // Load the scene, composite this run and draw its sparks.
        cached = true;
    }

  private:
    Targets bound{};
    glm::uvec2 layer{};
    int scale = 0;
    std::size_t count = 0;
    std::array<Plume, maxVolumes> plumes{};
    std::vector<detail::VolumeRect> all, here;
    std::uint32_t visible = 0, heat = 0, sparks = 0;
    bool cached = false;
};

} // namespace engine::gpu::passes::volume
