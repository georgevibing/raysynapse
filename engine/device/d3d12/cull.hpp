#pragma once

#include "../cull.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include <cstdio>
#include <cstring>

namespace engine::gpu::d3d12 {
// Opt-in view culling for the stock forward pass on the direct queue. Each frame
// slot owns an upload buffer with parameters, bounds and commands that lives until
// that slot's fence. The argument buffer starts and ends every command list in
// COMMON. The command signature writes the draw ID root constant, then the draw.
class CullPass {
  public:
    void create(Context& context, const std::filesystem::path& directory, ID3D12RootSignature& graphics,
                UINT drawRoot, const render::Scene& scene) {
        const auto draws = scene.draws.size();
        if (pipeline || !draws || draws > cull::MAX_COMMANDS)
            throw std::invalid_argument("Invalid culling allocation");
        const auto srv = D3D12_ROOT_PARAMETER_TYPE_SRV;
        const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), descriptor(srv, 0),
                                descriptor(srv, 1), descriptor(srv, 2),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0)};
        root = signature(*context.gpu.Get(), params, {});
        const Shader shader(directory / "cull.dxil");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.CS = shader.code();
        check(context.gpu->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline)), "Create culling pass");
        std::array<D3D12_INDIRECT_ARGUMENT_DESC, 2> arguments{};
        arguments[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
        arguments[0].Constant.RootParameterIndex = drawRoot;
        arguments[0].Constant.DestOffsetIn32BitValues = 0;
        arguments[0].Constant.Num32BitValuesToSet = 1;
        arguments[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        const D3D12_COMMAND_SIGNATURE_DESC command{sizeof(cull::RootIndexed), UINT(arguments.size()),
                                                   arguments.data(), 0};
        check(context.gpu->CreateCommandSignature(&command, &graphics, IID_PPV_ARGS(&commands)),
              "Create culled draw signature");
        args = context.buffer(UINT64(draws) * sizeof(cull::RootIndexed), D3D12_RESOURCE_STATE_COMMON,
                              D3D12_HEAP_TYPE_DEFAULT, L"Culled draw arguments",
                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        listOffset = sizeof(cull::Params) + UINT64(draws) * sizeof(cull::Bounds);
        const auto bytes = listOffset + UINT64(draws) * sizeof(cull::Command);
        for (auto& stage : stages)
            stage.upload = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                          L"Culling inputs");
        source = &scene;
        capacity = draws;
    }

    [[nodiscard]] bool enabled() const { return pipeline != nullptr; }

    // Host only. Call before recording so a rejected packet leaves the list untouched.
    // Returns false when this frame must use survivors() and direct draws instead.
    bool prepare(const Geometry& geometry, std::span<const unsigned> ids, uint32_t firstSkinned) {
        if (!enabled())
            throw std::logic_error("Enable Config::gpuCulling for gpuDriven frames");
        if (source->draws.size() != geometry.draws.size() || source->draws.size() != capacity)
            throw std::invalid_argument("Rebuild the device after scene topology changes");
        if (cull::refresh(source->draws, firstSkinned, table))
            ++revision;
        if (plan.build(geometry.draws, ids, geometry.instanceRuns, capacity))
            return true;
        if (!warned) {
            std::fprintf(stderr, "GPU culling capacity exceeded. Culling this frame on the host.\n");
            warned = true;
        }
        return false;
    }

    std::span<const unsigned> survivors(const glm::mat4& viewProjection,
                                        std::span<const render::Instance> instances,
                                        std::span<const unsigned> ids) {
        cull::filter(viewProjection, instances, table, ids, kept);
        return kept;
    }

    // After Slot::begin has waited on this slot. Instances stay in the slot upload.
    void record(List& list, UINT slot, const glm::mat4& viewProjection, GpuAddress instances,
                size_t instanceCount) {
        recorded = false;
        if (slot >= stages.size() || !instances || !instanceCount)
            throw std::invalid_argument("Invalid culling frame");
        auto& stage = stages[slot];
        const auto count = plan.commands.size();
        const auto p = cull::params(viewProjection, count, cull::ROOT_ID, instanceCount);
        {
            const Mapping mapped(*stage.upload.Get());
            std::memcpy(mapped.data(), &p, sizeof(p));
            if (stage.revision != revision) {
                std::memcpy(mapped.data() + sizeof(p), table.data(), table.size() * sizeof(cull::Bounds));
                stage.revision = revision;
            }
            if (count)
                std::memcpy(mapped.data() + listOffset, plan.commands.data(), count * sizeof(cull::Command));
        }
        if (!count)
            return;
        const auto base = stage.upload->GetGPUVirtualAddress();
        transition(list, *args.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list.SetComputeRootSignature(root.Get());
        list.SetPipelineState(pipeline.Get());
        list.SetComputeRootConstantBufferView(0, base);
        list.SetComputeRootShaderResourceView(1, instances);
        list.SetComputeRootShaderResourceView(2, base + sizeof(cull::Params));
        list.SetComputeRootShaderResourceView(3, base + listOffset);
        list.SetComputeRootUnorderedAccessView(4, args->GetGPUVirtualAddress());
        list.Dispatch(cull::groups(count), 1, 1);
        transition(list, *args.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        recorded = true;
    }

    // Same pipeline and material policy as Geometry::draw. One ExecuteIndirect per
    // material run. The caller's later draws set their own state and root constant.
    void draw(List& list, const Geometry& geometry, const Descriptors& heap, UINT materialRoot,
              const std::array<Pipeline, 2>& states) {
        if (!recorded)
            return;
        ID3D12PipelineState* previous = nullptr;
        for (const auto& run : plan.runs) {
            auto* state = states[geometry.twoSided.at(run.material) ? 1 : 0].Get();
            if (state != previous) {
                list.SetPipelineState(state);
                previous = state;
            }
            list.SetGraphicsRootDescriptorTable(materialRoot,
                                                heap.gpu(geometry.materialOffset.at(run.material)));
            list.ExecuteIndirect(commands.Get(), run.count, args.Get(),
                                 UINT64(run.first) * sizeof(cull::RootIndexed), nullptr, 0);
        }
        transition(list, *args.Get(), D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, D3D12_RESOURCE_STATE_COMMON);
        recorded = false;
    }

  private:
    struct Stage {
        Resource upload;
        uint64_t revision = 0;
    };
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12CommandSignature> commands;
    Pipeline pipeline;
    Resource args;
    std::array<Stage, FRAME_COUNT> stages;
    const render::Scene* source = nullptr;
    std::vector<cull::Bounds> table;
    std::vector<unsigned> kept;
    cull::Plan plan;
    UINT64 listOffset = 0;
    uint64_t revision = 0;
    size_t capacity = 0;
    bool recorded = false, warned = false;
};
} // namespace engine::gpu::d3d12
