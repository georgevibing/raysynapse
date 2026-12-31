// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/diffuse-light.hpp"
#include "../pipeline.hpp"
#include "effects.hpp"
#include "rays.hpp"
#include <algorithm>
#include <cstddef>

namespace engine::gpu::d3d12 {

// Shared by all views, like the local light buffer. The queue orders each solve
// before its camera pass, including successive views in one presentation.
class DiffusePass {
    struct Hierarchy {
        Rays rays;
        std::vector<detail::ProbeRange> ranges;
        std::array<Resource, FRAME_COUNT> staging;
        std::array<UINT64, FRAME_COUNT> serials{};
        size_t cursor = 0;
        UINT64 peak = 0;
        bool refit = false;
    };
    std::unique_ptr<Hierarchy> hierarchy;
    passes::lighting::BouncePass<EffectContext>& bounce;
    bool stale = false, declined = false, declinedCompact = false, gap = false;
    DiffuseTechnique resident = DiffuseTechnique::off;

    static std::unique_ptr<Hierarchy> createHierarchy(Context& context, const Geometry& geometry,
                                                       const render::Scene& scene, unsigned firstDynamic,
                                                       std::span<const detail::ProbeRange> ranges) {
        if (geometry.draws.empty() || geometry.draws.size() != scene.draws.size())
            return {};
        UINT64 triangles = 0;
        std::vector<RayPolicy> rules;
        std::vector<render::Draw> draws;
        std::vector<std::uint32_t> indices;
        if (!ranges.empty()) {
            // Every selected blocker keeps its original instance ID, even across gaps.
            if (!detail::packProbeIndices(scene, ranges, indices))
                return {};
            draws.resize(geometry.draws.size());
            rules.resize(draws.size());
            unsigned first = 0;
            for (const auto& range : ranges) {
                auto& draw = draws[range.draw];
                draw.firstIndex = first;
                draw.indexCount = range.count;
                first += range.count;
                rules[range.draw].mask = 1;
            }
        } else {
            // Ordinary hierarchies cover all draws, including hidden instances.
            for (const auto& draw : geometry.draws) {
                if (!draw.indexCount || draw.indexCount % 3)
                    return {};
                triangles += draw.indexCount / 3;
                if (triangles > 262144 || draw.firstIndex > scene.indices.size() ||
                    draw.indexCount > scene.indices.size() - draw.firstIndex)
                    return {};
                for (unsigned i = 0; i < draw.indexCount; ++i)
                    if (scene.indices[draw.firstIndex + i] >= scene.vertices.size())
                        return {};
                rules.push_back({.mask = 3, .opaque = true, .refittable = rules.size() >= firstDynamic, .hitGroup = 0});
            }
        }
        UINT64 limit = UINT64(64) << 20;
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (SUCCEEDED(context.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
            limit = std::min(limit, info.Budget - std::min(info.Budget, info.CurrentUsage));
        auto next = std::make_unique<Hierarchy>();
        if (!next->rays.tryCreate(context, geometry, rules, limit, next->peak, draws, indices))
            return {};
        next->ranges.assign(ranges.begin(), ranges.end());
        for (auto& upload : next->staging)
            upload = context.buffer(next->rays.stagingBytes(), D3D12_RESOURCE_STATE_GENERIC_READ,
                                    D3D12_HEAP_TYPE_UPLOAD, L"Diffuse TLAS updates");
        return next;
    }

  public:
    explicit DiffusePass(passes::lighting::BouncePass<EffectContext>& shared) : bounce(shared) {}
    [[nodiscard]] DiffuseTechnique active() const noexcept { return resident; }
    [[nodiscard]] bool hasField() const noexcept {
        return resident == DiffuseTechnique::probes || resident == DiffuseTechnique::hardwareProbes;
    }
    static bool usesHierarchy(DiffuseTechnique technique) noexcept {
        return technique == DiffuseTechnique::rayTraced || technique == DiffuseTechnique::hardwareProbes;
    }
    // Borrow only for the current hardware-probe dispatch on this list. The
    // indices must be the same selection as those of the current hierarchy.
    [[nodiscard]] std::array<Resource, 3> contactScene(const Geometry& geometry) const {
        return {hierarchy->rays.tree(), geometry.vertices, hierarchy->rays.indexBuffer(geometry)};
    }
    [[nodiscard]] UINT64 bytes() const noexcept { return hierarchy ? hierarchy->peak : 0; }

    // An edit can replace the geometry buffers. Leave submitted frames alone.
    // Wait for their hierarchy only when the next enhanced solve needs a new one.
    void edited(const render::SceneEdit& change, size_t vertices, size_t indices,
                const render::Scene& scene) noexcept {
        // Edits can intentionally leave holes in the uploaded buffers. Even
        // hidden draws go into the BLAS. Stay on shared visibility until reload
        // if the upload does not prove complete coverage of the appended tail.
        const auto covered = [](auto ranges, size_t from, size_t to) {
            for (const auto& range : ranges)
                if (range.first <= from)
                    from = std::max(from, size_t(range.first) + range.count);
            return from >= to;
        };
        gap |= !covered(change.vertices, vertices, scene.vertices.size()) ||
               !covered(change.indices, indices, scene.indices.size());
        stale = bool(hierarchy);
        bounce.releaseScene(); // The geometry keeps what submitted frames read.
        declined = declinedCompact = false;
        resident = DiffuseTechnique::off;
    }

    // Lazy setup before opening the command list. Missing shader files remain
    // actionable packaging errors, distinct from an unsupported device or scene.
    // `air`: the prefix of the programs that know the clouds of an open sky, or empty.
    DiffuseTechnique prepare(Context& context, EffectContext& effects, const std::string& air, const Geometry& geometry,
                             const render::Scene& scene, unsigned firstDynamic, DiffuseLight request,
                             bool probeQuery = false, std::span<const detail::ProbeRange> ranges = {}) {
        if (!bounce.ready())
            bounce.create(effects, air, !air.empty());
        const bool probes = request == DiffuseLight::probes;
        bounce.add(effects, probes);
        const auto fallback = probes ? DiffuseTechnique::probes : DiffuseTechnique::surface;
        auto& rejected = ranges.empty() ? declined : declinedCompact;
        if (!(probes ? probeQuery : request == DiffuseLight::enhanced) || !context.raytracing || rejected || gap)
            return fallback;

        // A camera move or a scale change may select different triangles. Fall back
        // until the original selection returns, avoiding synchronous rebuilds each frame.
        if (hierarchy && !stale && probes && !detail::sameProbeSelection(hierarchy->ranges, ranges))
            return fallback;
        if (stale || (hierarchy && !probes && !hierarchy->ranges.empty())) {
            context.wait(std::ranges::max(hierarchy->serials));
            hierarchy.reset();
            bounce.releaseScene();
            stale = false;
        }
        if (!hierarchy) {
            hierarchy = createHierarchy(context, geometry, scene, firstDynamic, ranges);
            if (!hierarchy) {
                rejected = true;
                return fallback;
            }
        }
        bounce.addTraced(effects, probes);
        context.wait(hierarchy->serials[hierarchy->cursor]);
        return probes ? DiffuseTechnique::hardwareProbes : DiffuseTechnique::rayTraced;
    }

    // `clouds`: what they leave of the sun, or zeros, for programs with a prefix. Return the temporary bytes used by this
    // solve. A reused field needs none.
    template<class Bounce>
    uint64_t encode(List& list, EffectContext& effects, const Resource& data, const Resource& frame, ID3D12Resource* clouds,
                    const Bounce& work, DiffuseTechnique technique, bool reuse, std::span<const std::uint8_t> masks,
                    std::span<const render::Instance> instances, bool deformed, const Geometry& geometry) {
        std::array<EffectContext::Source, 3> scene;
        const bool query = usesHierarchy(technique);
        if (query) {
            const TimedPass pass(list, "Bounce light");
            auto& h = *hierarchy;
            h.rays.setMasks(masks);
            // Even unchanged bounds can contain different triangles or masks.
            if (h.rays.update(list, instances, *h.staging[h.cursor].Get(), deformed || h.refit))
                reuse = false;
            static_assert(sizeof(render::Vertex) == 64 && offsetof(render::Vertex, position) == 0);
            std::ranges::transform(contactScene(geometry), scene.begin(), [](const Resource& one) { return EffectContext::Source{one}; });
        }
        if (reuse && technique == resident)
            return 0;
        EffectContext::Recorder recorder(list, effects);
        return bounce.record(effects, recorder,
                             {.frame = {frame}, .light = {{data}, EffectContext::RESTS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
                              .clouds = {clouds ? clouds : geometry.vertices.Get()}, .scene = std::span(scene).first(query ? 3 : 0)}, work);
    }

    // Before the light buffer goes away, with no work on the graphics card.
    void unbind() { bounce.unbind(); } // The light buffer is another one now.
    // A list with encode() never ran.
    void lost() noexcept {
        if (hierarchy)
            hierarchy->rays.lost(), hierarchy->refit = true;
    }
    void submitted(DiffuseTechnique technique, UINT64 serial, bool deformed) noexcept {
        // A view without bounce light leaves what another view stored.
        if (technique != DiffuseTechnique::off)
            resident = technique;
        if (!hierarchy)
            return;
        auto& h = *hierarchy;
        if (usesHierarchy(technique)) {
            h.serials[h.cursor] = serial;
            h.cursor = (h.cursor + 1) % FRAME_COUNT;
            h.refit = false;
        } else {
            // A disabled or forced-shared view can still update the vertex tail.
            h.refit |= deformed;
        }
    }
};

} // namespace engine::gpu::d3d12
