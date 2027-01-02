// SPDX-License-Identifier: MIT
#pragma once
#include "../rhi/types.hpp"
#include <limits>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace raysynapse::gpu::graph {
using Index = std::uint32_t;
using Bytes = std::uint64_t;
using Range = std::variant<rhi::ByteRange, rhi::ImageRange>;
constexpr Index none = std::numeric_limits<Index>::max();

enum class Kind { buffer, image };
enum class Access : Index {
    sample,
    storageRead,
    storageWrite,
    atomic,
    color,
    depthRead,
    depthWrite,
    resolve,
    copySource,
    copyTarget,
    indirect,
    present,
    uniformRead,
    count
};
enum class Stage { compute, fragment, attachment, transfer, draw, present };
enum class Layout { general, sampled, color, depthRead, depthWrite, copySource, copyTarget, present };
enum class Load { none, load, clear, discard };
enum class Store { none, store, discard };
enum class Effect { none, history, readback, query, callback, present, publish };

struct State {
    Stage stage;
    Access access;
    Layout layout;
    bool operator==(const State&) const = default;
};
constexpr Index allow(Access a) {
    return a < Access::count ? 1u << Index(a) : 0u;
}

using rhi::Extent;
struct Shape {
    Extent extent;
    Index mips, layers, samples, format;
    rhi::Aspect aspects;
    bool operator==(const Shape&) const = default;
};

// Boundaries describe one imported object, including uninitialized outputs.
// An imported version cannot be reused as a newly produced version.
struct Initial {
    Range range;
    Index version; // none marks an explicitly discarded interval.
    bool operator==(const Initial&) const = default;
};
struct Boundary {
    Index version;
    bool initialized;
    State entry, exit;
    std::vector<Initial> parts; // Optional complete partition instead of one initial value.
    bool operator==(const Boundary&) const = default;
};
struct Resource {
    Kind kind;
    rhi::Identity object, allocation;
    rhi::ByteRange placement;
    Bytes capacity;
    Index usages;
    Shape shape{}; // Images only. Format is the portable format identifier.
    std::optional<Boundary> external;
    bool operator==(const Resource&) const = default;
};
// The owner pins this snapshot for the batch. The graph never retires storage.
struct Live {
    Resource bound;
    Bytes validThrough;
};
struct Current {
    rhi::Domain domain;
    Bytes serial;
    std::span<const Live> bindings;
};

struct Version {
    Index resource, number;
    bool operator==(const Version&) const = default;
};
struct Use {
    Version version; // Produced on write, consumed on read.
    Range range;     // Absolute in the parent object, independent of placement.
    State state;
    Index previous = none; // Required for load / read-modify-write.
    Load load = Load::none;
    Store store = Store::none;
    Index resolveInto = none; // Binding index of the single-sample output.
};
struct PassId {
    Index id, view, occurrence;
    bool operator==(const PassId&) const = default;
};
struct Pass {
    PassId name;
    Index program, bindingLayout;
    Extent extent;
    std::vector<Use> uses;
    std::vector<Index> after; // Indices in Batch::passes.
    Effect effect = Effect::none;
};
struct Batch {
    std::vector<Resource> resources;
    std::vector<Pass> passes;
    bool explicitOrder = false; // Host-authored dependencies must be sufficient on their own.
};

struct Lifetime {
    Index first = none, last = 0; // 0 is import, [1,N] are execution positions, N+1 is return.
    bool operator==(const Lifetime&) const = default;
};
struct ValueLife {
    Version version;
    Lifetime life;
};
// A handoff carries ordering and visibility between different reader scopes at
// a batch boundary. It neither writes data nor changes the resource layout.
enum class Hazard { readAfterWrite, writeAfterRead, writeAfterWrite, layout, alias, handoff };
struct Edge {
    Hazard hazard;
    Index before, after; // Pass indices. none denotes an external boundary.
    Index resource;
    Range range;
    State source, destination;
    Index priorResource = none; // Previous occupant for an alias edge.
    std::optional<Range> priorRange; // Alias source in its own object. range is the destination.
};
struct Returned {
    Version version;
    Range range;
    State state;
    bool initialized;
};
struct Plan {
    std::vector<Index> order;
    std::vector<Edge> edges;
    std::vector<Lifetime> objects;
    std::vector<ValueLife> versions;
    std::vector<Returned> returned;
    Bytes peakBytes = 0; // Whole physical allocations, counted once across their lifetime.

    // A caller can require a particular published value even if intermediate
    // passes split its range. Call when compiling, before native recording.
    void requireReturn(Version, const Range&, State) const;
};

Range slice(const Range& parent, const Range& relative);
Plan compile(const Batch&, Current);

// No callbacks, allocations by the encoder or upload writes before complete validation.
// submit and retirement remain the caller's responsibility.
template <class Encoder> Plan record(const Batch& batch, Current current, Encoder& encoder) {
    auto plan = compile(batch, current);
    if (plan.order.empty() && plan.edges.empty())
        return plan;
    encoder.begin(batch, plan);
    for (auto i : plan.order)
        encoder.encode(i, batch.passes[i]);
    encoder.end();
    return plan;
}
} // namespace raysynapse::gpu::graph
