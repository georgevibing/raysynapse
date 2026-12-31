#pragma once

#include "../render/encode.hpp"
#include "../render/frame.hpp"
#include "visibility.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

// Portable host layout and CPU reference for shaders/cull.slang. The stock
// forward Device uses it when Config::gpuCulling is set and a packet is gpuDriven.
// Each emitted opaque run becomes one indexed indirect command. A culled run keeps
// its command with zero instances, so material order and bindings never change.
namespace engine::gpu::cull {
constexpr uint32_t GROUP = 64;
constexpr uint32_t MAX_GROUPS = 65535;
constexpr uint32_t MAX_COMMANDS = GROUP * MAX_GROUPS;
// Relative clip-space guard against rounding between host, compute and vertex math.
constexpr float TOLERANCE = 1.f / 4096;

// What a graphics card can take, as its adapter reports it.
struct Limits {
    std::uint64_t bytes = UINT64_MAX;  // Of a buffer that a program reads.
    std::uint32_t groups = MAX_GROUPS; // Of one dispatch.
    const char* missing = nullptr;     // What is in the way whatever the scene has.
};

// Layout flags in Params::info.z.
constexpr uint32_t ROOT_ID = 1;                     // D3D12 writes the draw ID root constant first.
constexpr uint32_t FIRST_INSTANCE_ID = 2;           // WebGPU passes the draw ID as firstInstance.
constexpr uint32_t ROOT_STRIDE = 6, WEB_STRIDE = 5; // 32-bit words per command

using Indexed = visibility::Indexed;
struct RootIndexed {
    uint32_t id;
    Indexed draw;
};
static_assert(sizeof(RootIndexed) == ROOT_STRIDE * 4 && sizeof(Indexed) == WEB_STRIDE * 4);

// Local bounds per scene draw. minimum.w > 0.5 keeps the draw unconditionally.
struct alignas(16) Bounds {
    glm::vec4 minimum, maximum;
    bool operator==(const Bounds&) const = default;
};
// First draw ID, instance count, first index and index count.
struct Command {
    uint32_t id, count, firstIndex, indexCount;
};
struct alignas(16) Params {
    glm::mat4 viewProjection;
    glm::uvec4 info; // command count, words per command, layout flags, instance count
    glm::vec4 tune;  // x relative tolerance
    std::byte padding[160]{};
};
static_assert(sizeof(Bounds) == 32 && sizeof(Command) == 16);
static_assert(sizeof(Params) == 256 && offsetof(Params, info) == 64 && offsetof(Params, tune) == 80);

inline bool finite(glm::vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
// The vertex shader drops world w. Only affine worlds have a conservative box.
inline bool affine(const glm::mat4& m) {
    return m[0][3] == 0 && m[1][3] == 0 && m[2][3] == 0 && m[3][3] == 1;
}

// Keep unless all eight corners lie outside one homogeneous clip plane. The plane
// tests are linear, so this holds for shears, mirrors, perspective and parallel
// lenses and for corners behind the eye. D3D12 and WebGPU clip depth to 0 <= z <= w.
// The margin m keeps boxes that touch a plane. A non-finite corner keeps the draw.
inline bool visible(const glm::mat4& viewProjection, const glm::mat4& world, const Bounds& box,
                    float tolerance = TOLERANCE) {
    if (box.minimum.w > .5f || !affine(world))
        return true;
    unsigned outside = 63;
    for (unsigned i = 0; i < 8; ++i) {
        const glm::vec3 p{(i & 1) ? box.maximum.x : box.minimum.x, (i & 2) ? box.maximum.y : box.minimum.y,
                          (i & 4) ? box.maximum.z : box.minimum.z};
        const glm::vec3 w = glm::vec3(world * glm::vec4(p, 1));
        const glm::vec4 c = viewProjection * glm::vec4(w, 1);
        if (!finite(glm::vec3(c)) || !std::isfinite(c.w))
            return true;
        const float m = tolerance * (std::abs(c.x) + std::abs(c.y) + std::abs(c.z) + std::abs(c.w));
        unsigned bits = 0;
        bits |= c.x < -c.w - m ? 1u : 0u;
        bits |= c.x > c.w + m ? 2u : 0u;
        bits |= c.y < -c.w - m ? 4u : 0u;
        bits |= c.y > c.w + m ? 8u : 0u;
        bits |= c.z < -m ? 16u : 0u;
        bits |= c.z > c.w + m ? 32u : 0u;
        outside &= bits;
        if (!outside)
            return true;
    }
    return false;
}

// Rebuild the table in place from caller bounds. CPU-deformed draws from firstSkinned
// onward, inverted and non-finite boxes are always kept. Returns true on change.
inline bool refresh(std::span<const render::Draw> draws, uint32_t firstSkinned, std::vector<Bounds>& table) {
    bool changed = table.size() != draws.size();
    if (changed)
        table.resize(draws.size());
    for (size_t id = 0; id < draws.size(); ++id) {
        const auto& d = draws[id];
        const bool valid =
            finite(d.minimum) && finite(d.maximum) && glm::all(glm::lessThanEqual(d.minimum, d.maximum));
        const bool keep = !valid || id >= firstSkinned;
        const Bounds entry{glm::vec4(valid ? d.minimum : glm::vec3(0), keep ? 1.f : 0.f),
                           glm::vec4(valid ? d.maximum : glm::vec3(0), 0.f)};
        if (changed)
            table[id] = entry;
        else if (!(table[id] == entry)) {
            table[id] = entry;
            changed = true;
        }
    }
    return changed;
}

// Mirror the direct encoder exactly. Each emitted range becomes one command and
// consecutive commands under one material binding form one run.
struct Plan {
    struct Run {
        uint32_t material, first, count;
    };
    std::vector<Command> commands;
    std::vector<Run> runs;

    // Returns false when ids exceed the fixed command capacity. Invalid IDs throw.
    bool build(std::span<const render::Draw> draws, std::span<const unsigned> ids, bool instanceRuns,
               size_t capacity) {
        commands.clear();
        runs.clear();
        if (ids.size() > capacity || ids.size() > MAX_COMMANDS)
            return false;
        render::encodeInstances(
            draws, ids, instanceRuns,
            [&](unsigned, unsigned material) {
                runs.push_back({material, static_cast<uint32_t>(commands.size()), 0});
            },
            [&](unsigned id, unsigned first, unsigned count, unsigned copies) {
                commands.push_back({id, copies, first, count});
                ++runs.back().count;
            });
        return true;
    }
};

inline Params params(const glm::mat4& viewProjection, size_t commands, uint32_t layout, size_t instances) {
    if (commands > MAX_COMMANDS || instances > UINT32_MAX ||
        (layout != ROOT_ID && layout != FIRST_INSTANCE_ID))
        throw std::invalid_argument("Invalid culling dispatch");
    Params p{};
    p.viewProjection = viewProjection;
    p.info = {static_cast<uint32_t>(commands), layout == ROOT_ID ? ROOT_STRIDE : WEB_STRIDE, layout,
              static_cast<uint32_t>(instances)};
    p.tune = {TOLERANCE, 0, 0, 0};
    return p;
}

inline uint32_t groups(size_t commands) {
    if (commands > MAX_COMMANDS)
        throw std::invalid_argument("Too many culled commands");
    return static_cast<uint32_t>((commands + GROUP - 1) / GROUP);
}
// Why the processor leaves out what the view does not show, or null where the graphics card does that for so many draws.
[[nodiscard]] inline const char* obstacle(std::size_t draws, const Limits& limits) {
    if (limits.missing)
        return limits.missing;
    if (!draws)
        return "The scene has no draws";
    if (draws > MAX_COMMANDS || groups(draws) > limits.groups || draws * std::max(sizeof(Bounds), sizeof(render::Instance)) > limits.bytes)
        return "The scene has more draws than the graphics card tests";
    return nullptr;
}

// CPU reference of cullMain. The output holds info.x * info.y words.
inline void execute(const Params& p, std::span<const render::Instance> instances,
                    std::span<const Bounds> table, std::span<const Command> commands,
                    std::span<uint32_t> args) {
    const auto count = p.info.x, stride = p.info.y;
    if (count > commands.size() || size_t(count) * stride > args.size() || p.info.w > instances.size())
        throw std::invalid_argument("Culling buffers too small");
    for (uint32_t index = 0; index < count; ++index) {
        const auto& c = commands[index];
        const uint32_t total = p.info.w;
        bool keep =
            c.id >= total || c.count > total - c.id || c.id >= table.size() || c.count > table.size() - c.id;
        for (uint32_t j = 0; j < c.count && !keep; ++j)
            keep = visible(p.viewProjection, instances[c.id + j].world, table[c.id + j], p.tune.x);
        uint32_t at = index * stride;
        if (p.info.z & ROOT_ID)
            args[at++] = c.id;
        args[at] = c.indexCount;
        args[at + 1] = keep ? c.count : 0;
        args[at + 2] = c.firstIndex;
        args[at + 3] = 0;
        args[at + 4] = (p.info.z & FIRST_INSTANCE_ID) ? c.id : 0;
    }
}

// Host fallback with the same predicate. Survivors keep their order.
inline void filter(const glm::mat4& viewProjection, std::span<const render::Instance> instances,
                   std::span<const Bounds> table, std::span<const unsigned> ids, std::vector<unsigned>& out) {
    out.clear();
    for (const auto id : ids) {
        if (id >= instances.size() || id >= table.size())
            throw std::out_of_range("Invalid draw ID");
        if (visible(viewProjection, instances[id].world, table[id]))
            out.push_back(id);
    }
}
} // namespace engine::gpu::cull
