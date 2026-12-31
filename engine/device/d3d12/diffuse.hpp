// SPDX-License-Identifier: MIT
#pragma once

#include "../pipeline.hpp"
#include "pipeline.hpp"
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
    ComPtr<ID3D12RootSignature> root, fieldRoot;
    Pipeline seed, wide, trace, step, back, filter, snapshot, snapshotTrace, field, fieldTrace;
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
        declined = declinedCompact = false;
        resident = DiffuseTechnique::off;
    }

    // Lazy setup before opening the command list. Missing shader files remain
    // actionable packaging errors, distinct from an unsupported device or scene.
    // `air`: the prefix of the programs that know the clouds of an open sky, or empty.
    DiffuseTechnique prepare(Context& context, const std::filesystem::path& dir, const std::string& air, const Geometry& geometry,
                             const render::Scene& scene, unsigned firstDynamic, DiffuseLight request,
                             bool probeQuery = false, std::span<const detail::ProbeRange> ranges = {}) {
        const auto makeRoot = [&](bool direct) {
            const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0),  // TLAS
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1),  // Cloud shadow
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2),  // Vertices
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 3)}; // Indices
            const auto used = direct ? params.size() : (air.empty() ? 3u : 4u);
            return signature(*context.gpu.Get(), std::span(params).first(used), {});
        };
        if (!root)
            root = makeRoot(false);
        const auto load = [&](Pipeline& program, const std::string& file, ID3D12RootSignature* layout = nullptr) {
            if (program)
                return;
            const Shader shader(dir / file);
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = layout ? layout : root.Get();
            desc.CS = shader.code();
            program = build(context, desc, "Create diffuse compute pipeline");
        };
        load(field, air + "diffuse-field.dxil");
        const bool probes = request == DiffuseLight::probes;
        if (probes)
            load(snapshot, "diffuse-snapshot.dxil");
        const auto fallback = probes ? DiffuseTechnique::probes : DiffuseTechnique::surface;
        if (!probes) {
            load(filter, "diffuse-filter.dxil");
            load(step, "diffuse-step.dxil");
            load(back, "diffuse-return.dxil");
            load(seed, air + "diffuse-seed.dxil");
            load(wide, air + "diffuse-wide.dxil");
        }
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
            stale = false;
        }
        if (!hierarchy) {
            hierarchy = createHierarchy(context, geometry, scene, firstDynamic, ranges);
            if (!hierarchy) {
                rejected = true;
                return fallback;
            }
        }
        if (probes) {
            if (!fieldRoot)
                fieldRoot = makeRoot(true);
            // A snapshot uses only the first two slots, but its PSO must
            // match the root signature bound for the following dispatch.
            load(snapshotTrace, "diffuse-snapshot.dxil", fieldRoot.Get());
            load(fieldTrace, air + "diffuse-field-trace.dxil", fieldRoot.Get());
        } else
            load(trace, air + "diffuse-trace.dxil");
        context.wait(hierarchy->serials[hierarchy->cursor]);
        return probes ? DiffuseTechnique::hardwareProbes : DiffuseTechnique::rayTraced;
    }

    // `clouds`: what they leave of the sun, or zeros, for programs with a prefix. Else 0.
    // Return the temporary bytes used by this solve. A reused field needs none.
    template<class Bounce>
    uint64_t encode(List& list, ID3D12Resource& data, GpuAddress frame, GpuAddress clouds, const Bounce& work,
                    DiffuseTechnique technique, bool reuse, std::span<const std::uint8_t> masks,
                    std::span<const render::Instance> instances, bool deformed, const Geometry& geometry) {
        const bool query = usesHierarchy(technique);
        if (query) {
            auto& h = *hierarchy;
            h.rays.setMasks(masks);
            // Even unchanged bounds can contain different triangles or masks.
            if (h.rays.update(list, instances, *h.staging[h.cursor].Get(), deformed || h.refit))
                reuse = false;
        }
        if (reuse && technique == resident)
            return 0;

        constexpr auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        transition(list, data, read, write);
        const bool direct = technique == DiffuseTechnique::hardwareProbes;
        list.SetComputeRootSignature(direct ? fieldRoot.Get() : root.Get());
        list.SetComputeRootConstantBufferView(0, frame);
        list.SetComputeRootUnorderedAccessView(1, data.GetGPUVirtualAddress());
        if (query)
            list.SetComputeRootShaderResourceView(2, hierarchy->rays.address());
        if (clouds)
            list.SetComputeRootShaderResourceView(3, clouds);
        if (direct) {
            static_assert(sizeof(render::Vertex) == 64 && offsetof(render::Vertex, position) == 0);
            list.SetComputeRootShaderResourceView(4, geometry.vbv.BufferLocation);
            list.SetComputeRootShaderResourceView(5, hierarchy->rays.indexAddress(geometry));
        }
        const std::array kernels{query ? trace.Get() : seed.Get(), step.Get(), back.Get(), filter.Get(), wide.Get(),
                                 query ? fieldTrace.Get() : field.Get(), direct ? snapshotTrace.Get() : snapshot.Get()};
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = &data;
        const auto bytes = work.traced(query).record(kernels, false, [&](auto* program, unsigned groups, bool after) {
            if (after)
                list.ResourceBarrier(1, &barrier);
            list.SetPipelineState(program);
            list.Dispatch(groups, 1, 1);
        });
        transition(list, data, write, read);
        return bytes;
    }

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
