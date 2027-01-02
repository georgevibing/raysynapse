// SPDX-License-Identifier: MIT
#pragma once
#include "../../graph/plan.hpp"
#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>

namespace tests {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::graph;
using rhi::Aspect;
using rhi::ByteRange;
using rhi::ImageRange;

constexpr rhi::Domain device{27, 3};
constexpr Bytes ticket = 11;
constexpr State sampled{Stage::compute, Access::sample, Layout::sampled};
constexpr State fragment{Stage::fragment, Access::sample, Layout::sampled};
constexpr State read{Stage::compute, Access::storageRead, Layout::general};
constexpr State write{Stage::compute, Access::storageWrite, Layout::general};
constexpr State atomic{Stage::compute, Access::atomic, Layout::general};
constexpr State color{Stage::attachment, Access::color, Layout::color};
constexpr State depth{Stage::attachment, Access::depthWrite, Layout::depthWrite};
constexpr State depthRead{Stage::attachment, Access::depthRead, Layout::depthRead};
constexpr State resolve{Stage::attachment, Access::resolve, Layout::color};
constexpr State present{Stage::present, Access::present, Layout::present};

inline Resource buffer(Index id, Bytes bytes = 64) {
    return {Kind::buffer,
            {device, id, 3},
            {device, id, 5},
            {0, bytes},
            bytes,
            allow(Access::storageRead) | allow(Access::storageWrite) | allow(Access::atomic) | allow(Access::indirect)};
}
inline Resource image(Index id, Extent extent = {8, 8}, Index samples = 1) {
    auto r = buffer(id, Bytes(extent.width) * extent.height * samples * 8);
    r.kind = Kind::image;
    r.shape = {extent, 1, 1, samples, 2, Aspect::color};
    r.usages = allow(Access::sample) | allow(Access::storageWrite) | allow(Access::color) | allow(Access::resolve) |
               allow(Access::present);
    return r;
}
inline std::vector<Live> snapshot(const Batch& batch) {
    std::vector<Live> now;
    for (const auto& r : batch.resources)
        now.push_back({r, ticket});
    return now;
}
inline Use access(Index resource, Index value, State state, Range range = ByteRange{0, 64}) {
    return {{resource, value}, range, state};
}
inline Use attachment(Index resource, Index value, Store store = Store::store) {
    return {{resource, value}, ImageRange{}, color, none, Load::clear, store};
}
inline Pass pass(Index id, std::vector<Use> uses, std::vector<Index> after = {}) {
    return {{id, 0, 0}, id, id, {8, 8}, std::move(uses), std::move(after)};
}
inline bool edge(const Plan& plan, Hazard hazard, Index before, Index after) {
    return std::ranges::any_of(
        plan.edges, [=](const auto& e) { return e.hazard == hazard && e.before == before && e.after == after; });
}
inline Lifetime life(const Plan& plan, Version v) {
    auto it = std::ranges::find(plan.versions, v, &ValueLife::version);
    if (it == plan.versions.end())
        throw std::runtime_error("Untracked logical version");
    return it->life;
}

struct Spy {
    unsigned queueWrites = 0, callbacks = 0;
    std::vector<PassId> seen;
    void begin(const Batch&, const Plan&) { ++queueWrites; }
    void encode(Index, const Pass& p) {
        ++queueWrites;
        if (p.effect != Effect::none)
            ++callbacks;
        seen.push_back(p.name);
    }
    void end() { ++queueWrites; }
};
struct Suite {
    unsigned checks = 0, refusals = 0;
    void check(bool matches, std::string_view what) {
        if (!matches)
            throw std::runtime_error(std::string(what));
        ++checks;
    }
    Plan run(const Batch& batch) {
        const auto now = snapshot(batch);
        Spy spy;
        auto plan = record(batch, {device, ticket, now}, spy);
        check(spy.queueWrites == batch.passes.size() + 2 && spy.seen.size() == plan.order.size(), "Incomplete record");
        for (std::size_t n = 0; n < plan.order.size(); ++n)
            check(spy.seen[n] == batch.passes[plan.order[n]].name, "Spy pass identity differs");
        return plan;
    }
    void reject(const Batch& batch, std::string_view cause, Current now) {
        Spy spy;
        try {
            (void)record(batch, now, spy);
        } catch (const std::invalid_argument& failure) {
            if (std::string_view(failure.what()).find(cause) == std::string_view::npos)
                throw std::runtime_error("Expected " + std::string(cause) + ", got " + failure.what());
            check(spy.queueWrites == 0 && spy.seen.empty() && spy.callbacks == 0, "Invalid work reached encoder");
            ++refusals;
            return;
        }
        throw std::runtime_error("Accepted invalid case: " + std::string(cause));
    }
    void reject(const Batch& batch, std::string_view cause) {
        const auto now = snapshot(batch);
        reject(batch, cause, {device, ticket, now});
    }
};
} // namespace tests
