// SPDX-License-Identifier: MIT
#pragma once

#include "../pipeline.hpp"
#include "pipeline.hpp"
#include "rays.hpp"
#include <algorithm>

namespace engine::gpu::d3d12 {

// Shared by all views, like the local light buffer. The queue orders each solve
// before its camera pass, including successive views in one presentation.
class DiffusePass {
    struct Hierarchy {
        Rays rays;
        std::array<Resource, FRAME_COUNT> staging;
        std::array<UINT64, FRAME_COUNT> serials{};
        size_t cursor = 0;
        UINT64 peak = 0;
        bool refit = false;
    };
    std::unique_ptr<Hierarchy> hierarchy;
    ComPtr<ID3D12RootSignature> root;
    Pipeline seed, wide, trace, step, back, filter, field;
    bool stale = false, declined = false, gap = false;
    DiffuseTechnique resident = DiffuseTechnique::off;

    static std::unique_ptr<Hierarchy> createHierarchy(Context& context, const Geometry& geometry,
                                                       const render::Scene& scene, unsigned firstDynamic) {
        // Count every draw, including hidden instances that may become visible.
        // Never omit a blocker to make a scene fit.
        if (geometry.draws.empty())
            return {};
        UINT64 triangles = 0;
        std::vector<RayPolicy> rules;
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
        UINT64 limit = UINT64(64) << 20;
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (SUCCEEDED(context.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
            limit = std::min(limit, info.Budget - std::min(info.Budget, info.CurrentUsage));
        auto next = std::make_unique<Hierarchy>();
        if (!next->rays.tryCreate(context, geometry, rules, limit, next->peak))
            return {};
        for (auto& upload : next->staging)
            upload = context.buffer(next->rays.stagingBytes(), D3D12_RESOURCE_STATE_GENERIC_READ,
                                    D3D12_HEAP_TYPE_UPLOAD, L"Diffuse TLAS updates");
        return next;
    }

  public:
    [[nodiscard]] DiffuseTechnique active() const noexcept { return resident; }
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
        declined = false;
        resident = DiffuseTechnique::off;
    }

    // Lazy setup before opening the command list. Missing shader files remain
    // actionable packaging errors, distinct from an unsupported device or scene.
    DiffuseTechnique prepare(Context& context, const std::filesystem::path& dir, const Geometry& geometry,
                             const render::Scene& scene, unsigned firstDynamic, DiffuseLight request) {
        if (!root) {
            const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0)};
            root = signature(*context.gpu.Get(), params, {});
        }
        const auto load = [&](Pipeline& program, const char* file) {
            if (program)
                return;
            const Shader shader(dir / file);
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root.Get();
            desc.CS = shader.code();
            program = build(context, desc, "Create diffuse compute pipeline");
        };
        load(field, "diffuse-field.dxil");
        if (request == DiffuseLight::probes)
            return DiffuseTechnique::probes;
        load(filter, "diffuse-filter.dxil");
        load(step, "diffuse-step.dxil");
        load(back, "diffuse-return.dxil");
        load(seed, "diffuse-seed.dxil");
        load(wide, "diffuse-wide.dxil");
        if (request != DiffuseLight::enhanced || !context.raytracing || declined || gap)
            return DiffuseTechnique::surface;

        if (stale) {
            context.wait(std::ranges::max(hierarchy->serials));
            hierarchy.reset();
            stale = false;
        }
        if (!hierarchy) {
            hierarchy = createHierarchy(context, geometry, scene, firstDynamic);
            if (!hierarchy) {
                declined = true;
                return DiffuseTechnique::surface;
            }
        }
        load(trace, "diffuse-trace.dxil");
        context.wait(hierarchy->serials[hierarchy->cursor]);
        return DiffuseTechnique::rayTraced;
    }

    void encode(List& list, ID3D12Resource& data, GpuAddress frame, unsigned cells, bool coarse,
                DiffuseTechnique technique, bool reuse, std::span<const std::uint8_t> masks,
                std::span<const render::Instance> instances, bool deformed, unsigned probes) {
        // Probes trace the compute tree. The hierarchy may miss their edits meanwhile.
        const bool query = technique == DiffuseTechnique::rayTraced;
        if (query) {
            auto& h = *hierarchy;
            h.rays.setMasks(masks);
            // Even unchanged bounds can contain different triangles or masks.
            if (h.rays.update(list, instances, *h.staging[h.cursor].Get(), deformed || h.refit))
                reuse = false;
        }
        if (reuse && technique == resident)
            return;

        constexpr auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        transition(list, data, read, write);
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRootConstantBufferView(0, frame);
        list.SetComputeRootUnorderedAccessView(1, data.GetGPUVirtualAddress());
        if (query)
            list.SetComputeRootShaderResourceView(2, hierarchy->rays.address());
        if (probes) {
            list.SetPipelineState(field.Get());
            D3D12_RESOURCE_BARRIER settled{};
            settled.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            settled.UAV.pResource = &data;
            for (unsigned pass = 0; pass < probes; ++pass) {
                if (pass)
                    list.ResourceBarrier(1, &settled);
                list.Dispatch(cells, 1, 1);
            }
            transition(list, data, write, read);
            return;
        }
        const auto dispatch = [&](const Pipeline& program) {
            list.SetPipelineState(program.Get());
            list.Dispatch((cells + 63) / 64, 1, 1);
        };
        if (coarse && !query) {
            list.SetPipelineState(wide.Get());
            list.Dispatch(cells, 1, 1);
        } else {
            dispatch(query ? trace : seed);
        }
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = &data;
        for (unsigned pair = 0; pair < 2; ++pair) {
            list.ResourceBarrier(1, &barrier);
            dispatch(step);
            list.ResourceBarrier(1, &barrier);
            dispatch(back);
        }
        list.ResourceBarrier(1, &barrier);
        dispatch(filter);
        transition(list, data, write, read);
    }

    void submitted(DiffuseTechnique technique, UINT64 serial, bool deformed) noexcept {
        // A view without bounce light leaves what another view stored.
        if (technique != DiffuseTechnique::off)
            resident = technique;
        if (!hierarchy)
            return;
        auto& h = *hierarchy;
        if (technique == DiffuseTechnique::rayTraced) {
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
