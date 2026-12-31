#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

namespace engine::device::particles {

inline constexpr unsigned MAX_COUNT = 65'536;
inline constexpr unsigned BLOCK = 128;
inline constexpr unsigned MAX_TICKS = 1u << 22;
inline constexpr unsigned MAX_STEPS = 8, DIGITS = 8;
inline constexpr unsigned SNAPSHOTS = MAX_STEPS + DIGITS - 1;
enum Flag : unsigned { flow = 1, floorContact = 4, wind = 8 };

using Vec4 = std::array<float, 4>;

struct alignas(16) Particle {
    Vec4 positionAge, velocityLife, priorSize, style;
};

// Defaults describe an idle pool. All positions are in metres, all times in seconds.
// The first 16 vectors are reusable by custom policies. Preserve origin.w and control
// for the simulation clock, emission and seed.
struct alignas(16) Frame {
    Vec4 grid{}, origin{0, 0, 0, 1.f / 60.f}, control{1.f / 60.f, 0, 0, 0};
    std::array<Vec4, 6> source{};
    Vec4 options{}; // X/Z acceleration, Y wind, floor restitution
    std::array<Vec4, 6> reserved{};
    Vec4 view{0, 0, 1, 0}, setup{}, physics{0, 0, 0, 1}, stage{};
};
static_assert(sizeof(Particle) == 64 && sizeof(Frame) == 320 && offsetof(Frame, view) == 256);

struct PointSource {
    Vec4 centreRadius{0, 0, 0, 1};
    Vec4 spreadLifetime{0, 0, 0, 1};
    Vec4 launchDrag{};
    Vec4 velocityVariation{}; // Independent half-width per axis, w reserved.
    Vec4 style{};             // Passed through unchanged for the draw shader.
};

inline void setSource(Frame& frame, PointSource point) {
    for (const Vec4& v : {point.centreRadius, point.spreadLifetime, point.launchDrag,
                          point.velocityVariation, point.style})
        for (float x : v)
            if (!std::isfinite(x))
                throw std::invalid_argument("Particle source must be finite");
    if (point.centreRadius[3] <= 0 || point.spreadLifetime[3] <= 0 || point.launchDrag[3] < 0)
        throw std::invalid_argument("Invalid radius, lifetime or drag");
    for (unsigned i = 0; i < 3; ++i)
        if (point.spreadLifetime[i] < 0 || point.velocityVariation[i] < 0)
            throw std::invalid_argument("Particle spread and velocity variation must be nonnegative");
    frame.source = {point.centreRadius, point.spreadLifetime, point.launchDrag, point.velocityVariation, point.style};
}

struct Motion {
    std::array<float, 3> acceleration{};
    std::array<float, 3> windVelocity{};
    float floorHeight = 0;
    float restitution = 0;
    float flowGain = 1;
};

inline void setMotion(Frame& frame, Motion motion) {
    auto [x, y, z] = motion.acceleration;
    auto [u, v, w] = motion.windVelocity;
    for (float value : {x, y, z, u, v, w, motion.floorHeight, motion.restitution, motion.flowGain})
        if (!std::isfinite(value))
            throw std::invalid_argument("Particle motion must be finite");
    if (motion.restitution < 0 || motion.restitution > 1 || motion.flowGain < 0 || motion.flowGain > 1)
        throw std::invalid_argument("Particle restitution and flow gain must be in [0,1]");
    frame.control[2] = u;
    frame.physics = {y, motion.floorHeight, w, motion.flowGain};
    frame.options = {x, z, v, motion.restitution};
}

struct Layout {
    unsigned groups;
    std::size_t particleBytes, keyBytes, argumentBytes;
};

inline Layout layout(unsigned count, bool sorted) {
    if (count > MAX_COUNT)
        throw std::invalid_argument("Particle capacity exceeds 65536");
    unsigned groups = (count + BLOCK - 1) / BLOCK;
    unsigned pairs = sorted ? 2 * count + 16 * groups : count;
    return {groups, count * sizeof(Particle), pairs * 2 * sizeof(std::uint32_t), sorted ? 16u : 0u};
}

inline void configure(Frame& frame, unsigned count, unsigned active, unsigned flags = 0) {
    if (count > MAX_COUNT || active > count || (flags & ~(flow | floorContact | wind)) != 0)
        throw std::invalid_argument("Check particle capacity, active slots and flags");
    frame.setup = {float(count), float(active), 0, float(flags)};
}

inline void validateRecords(std::span<const Particle> records, unsigned roots) {
    if (records.size() > roots)
        throw std::invalid_argument("Too many particle records");
    for (const auto& p : records) {
        for (const auto& v : {p.positionAge, p.velocityLife, p.priorSize, p.style})
            for (float x : v)
                if (!std::isfinite(x))
                    throw std::invalid_argument("Nonfinite particle record");
        if (p.positionAge[3] >= 0 &&
            (p.positionAge[3] >= p.velocityLife[3] || p.priorSize[3] < (std::numeric_limits<float>::min)()))
            throw std::invalid_argument("Check particle age, lifetime and radius");
    }
}

// Plan only. Until the queue accepts the batch, a retry must still see
// the previous tick, sort state and pending collider motion.
struct BatchUpdate {
    unsigned tick;
    bool consumeMotion;

    void accepted(unsigned& clock, bool& pending, bool& sorted) const noexcept {
        if (!tick)
            return;
        clock = tick;
        if (consumeMotion)
            pending = false;
        sorted = true;
    }
};

inline constexpr BatchUpdate batchUpdate(unsigned count, unsigned tick, unsigned steps) {
    if (steps > MAX_STEPS || tick > MAX_TICKS - steps)
        throw std::invalid_argument("Check particle clock and steps");
    return {count ? tick + steps : 0, count && steps};
}

// Air that moves the particles: a velocity of four floats in the middle of each cell, X varying fastest. The batch
// holds the buffer until its submission is over. Keep its contents unchanged on that queue until then.
template<class Buffer>
struct FlowField {
    Buffer buffer;
    std::array<unsigned, 3> grid{};
    std::array<float, 3> origin{};
    float spacing = 0;
};
// One run of a batch: fixed steps, and the camera that sorts and draws what is there after them.
template<class Buffer>
struct BatchInput {
    unsigned steps = 1;
    std::optional<unsigned> active;
    unsigned seed = 0;
    float rate = 0;
    PointSource source;
    Motion motion;
    bool floorContact = false;
    std::optional<FlowField<Buffer>> flow;
    std::array<float, 3> eye{}, forward{0, 0, 1};
    float nearDepth = 0, farDepth = 0;
    unsigned vertices = 6;
};

// Native batches own different resource types. A caller supplies the number
// of readable float4 cells only after checking ownership, aliasing and limits.
struct BatchState {
    unsigned count, tick;
    float dt;
    bool interacting;
    Vec4 shape;
    float friction;
    unsigned nodes;
};

template<class Input, class ReadableCells>
Frame batchFrame(const Input& input, const BatchState& batch, ReadableCells readableCells) {
    batchUpdate(batch.count, batch.tick, input.steps);
    if (input.seed > 0xffffff ||
        !std::isfinite(input.rate) || input.rate < 0 || !std::isfinite(input.nearDepth) ||
        input.nearDepth < 0 || !std::isfinite(input.farDepth) ||
        (input.farDepth != 0 && input.farDepth <= input.nearDepth) || !input.vertices ||
        input.vertices > 0xffffff)
        throw std::invalid_argument("Check particle clock, seed, rate, depth and vertex count");
    Frame result{};
    setSource(result, input.source);
    if (!std::isnormal(input.source.centreRadius[3]) || !std::isnormal(input.source.spreadLifetime[3]))
        throw std::invalid_argument("Particle radius and lifetime must be normal floats");
    setMotion(result, input.motion);
    unsigned flags = wind;
    if (batch.interacting) {
        result.reserved[0] = batch.shape;
        result.reserved[1] = {batch.friction, float(input.floorContact), float(batch.nodes), 0};
    } else if (input.floorContact)
        flags |= floorContact;
    if (input.flow) {
        const auto& field = *input.flow;
        if (!std::isnormal(field.spacing) || field.spacing <= 0)
            throw std::invalid_argument("Particle flow requires positive spacing");
        auto cells = readableCells(field);
        for (unsigned i = 0; i < 3; ++i) {
            const auto n = field.grid[i];
            if (n < 2 || n > 0xffffff || n > cells || !std::isfinite(field.origin[i]))
                throw std::invalid_argument("Check particle flow dimensions and storage");
            cells /= n;
            result.grid[i] = float(n);
            result.origin[i] = field.origin[i];
        }
        result.grid[3] = field.spacing;
        flags |= flow;
    }
    configure(result, batch.count, input.active.value_or(batch.count), flags);
    result.origin[3] = batch.dt;
    result.control[1] = input.rate;
    result.control[3] = float(input.seed);
    const auto& f = input.forward;
    const auto length = std::hypot(double(f[0]), double(f[1]), double(f[2]));
    if (!std::isfinite(length) || length == 0)
        throw std::invalid_argument("Invalid particle view");
    double offset = 0;
    for (unsigned i = 0; i < 3; ++i) {
        result.view[i] = float(f[i] / length);
        offset += double(result.view[i]) * input.eye[i];
    }
    if (!std::isfinite(offset) || std::abs(offset) > (std::numeric_limits<float>::max)())
        throw std::invalid_argument("Invalid particle eye position");
    result.view[3] = float(offset);
    result.stage = {0, input.nearDepth, input.farDepth, float(input.vertices)};
    return result;
}

enum class Kernel { step, keys, histogram, prefix, scatter, indirect };
inline constexpr std::array<std::string_view, 6> entries{
    "particleStep", "particleKeys", "particleHistogram", "particlePrefix", "particleScatter", "particleIndirect"};
inline constexpr std::string_view interactionEntry = "particleInteract";
static_assert(unsigned(Kernel::indirect) + 1 == entries.size());

struct Dispatch {
    Kernel pass;
    unsigned groups, digit;
};

// Supply a separate constant snapshot per digit. A second camera can
// recompute the keys and sort without advancing any slot.
template<class Submit>
void schedule(unsigned count, bool advance, bool sorted, Submit submit) {
    auto plan = layout(count, sorted);
    if (count && (advance || sorted))
        submit(Dispatch{advance ? Kernel::step : Kernel::keys, plan.groups, 0});
    if (!sorted)
        return;
    if (count) {
        for (unsigned digit = 0; digit < DIGITS; ++digit) {
            submit(Dispatch{Kernel::histogram, plan.groups, digit});
            submit(Dispatch{Kernel::prefix, 1, digit});
            submit(Dispatch{Kernel::scatter, plan.groups, digit});
        }
    }
    submit(Dispatch{Kernel::indirect, 1, 0});
}

struct BatchDispatch {
    Dispatch command;
    unsigned step, snapshot;
    bool upload, interaction;
};

inline void setSnapshot(Frame& frame, BatchDispatch op, unsigned clock, float dt, bool moving, bool pending) {
    frame.control[0] = float(clock + op.step) * dt;
    frame.reserved[1][3] = moving ? (pending && op.step == 1 ? 2.f : 1.f) : 0.f;
    frame.stage[0] = float(op.command.digit);
}

// A batch updates the pool once per simulation tick and sorts once per camera.
// The first radix digit and the indirect draw reuse the last tick's constants.
// Steps == 0 rekeys the existing pool, without moving it or consuming events.
template<class Submit>
void scheduleBatch(unsigned count, unsigned steps, bool interactions, Submit submit) {
    if (steps > MAX_STEPS)
        throw std::invalid_argument("Too many particle steps");
    if (!count)
        return;
    const auto run = [&](unsigned step, bool sorted) {
        schedule(count, step != 0, sorted, [&](Dispatch op) {
            const auto snapshot = (step ? step - 1 : 0) + op.digit;
            const bool update = op.pass == Kernel::step;
            const bool upload = update || op.pass == Kernel::keys || (op.pass == Kernel::histogram && op.digit);
            submit(BatchDispatch{op, step, snapshot, upload, interactions && update});
        });
    };
    for (unsigned step = 1; step < steps; ++step)
        run(step, false);
    run(steps, true);
}

} // namespace engine::device::particles
