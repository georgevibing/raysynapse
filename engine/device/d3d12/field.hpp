// SPDX-License-Identifier: MIT
#pragma once

#include "pipeline.hpp"
#include "../passes/field.hpp"
#include <algorithm>
#include <cstring>
#include <optional>

namespace engine::gpu::d3d12 {
namespace fp = passes::field;
// A field lives in its own coordinate system. Neither a view cut nor a
// replacement of the render targets changes the last submitted state.
class FieldPass {
    // A snapshot survives frame-slot reuse, reset and resize until it is consumed.
    struct Snapshot : fp::Snapshot {
        Resource buffer;
    };
    static constexpr size_t graphStride = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
    static_assert(sizeof(detail::FieldDispatch) <= graphStride &&
                  offsetof(detail::FieldDispatch, bindings) == 16);

  public:
    struct Plan {
        fp::Plan work;
        std::span<const glm::vec4> values;
        Snapshot* destination = nullptr;
        // The field owns these committed buffers through queue completion.
        // Validate the same pair that supplies the root SRVs and copy.
        ID3D12Resource* input = nullptr;
        ID3D12Resource* result = nullptr;
    };

    FieldPass(Context& context, const std::filesystem::path& directory, FieldProgram config)
        : program(config) {
        static_assert(sizeof(glm::vec4) == 16);
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, 4};
        const auto output = descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0);
        // Graph kernels dynamically index an array of ranges. Bind that array
        // through a CBV, since arrays cannot be mapped onto root constants.
        const std::array parameters{program.graph ? descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0) : constants,
                                    descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0),
                                    program.graph ? output : descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1),
                                    output};
        root = signature(*context.gpu.Get(), std::span(parameters).first(program.graph ? 3 : 4), {});
        const Shader shader(directory / (program.graph ? "field-graph.dxil" : "field-step.dxil"));
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.CS = shader.code();
        kernel = build(context, desc, "Create field compute pipeline");

        const auto inputBytes = program.inputs * sizeof(glm::vec4);
        const auto stateBytes = program.states * sizeof(glm::vec4);
        inputs =
            context.buffer(inputBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Field inputs");
        // Graph programs own one arena and declare ordering through their pass list.
        // The ordinary stencil program reads from a distinct previous-state buffer.
        for (auto& buffer : std::span(state).first(program.graph ? 1 : 2))
            buffer = context.buffer(stateBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                    L"Field state", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        // Each in-flight slot gets a distinct aligned tail. Only the input
        // prefix is copied into the default heap, as on ordinary fields.
        graphOffset = (inputBytes + graphStride - 1) / graphStride * graphStride;
        const auto uploadBytes =
            program.graph ? graphOffset + FieldFrame::maxSteps * graphStride : inputBytes;
        for (auto& slot : staging) {
            slot.upload = context.buffer(uploadBytes, D3D12_RESOURCE_STATE_GENERIC_READ,
                                         D3D12_HEAP_TYPE_UPLOAD, L"Field input upload");
            slot.mapped.emplace(*slot.upload.Get());
        }
        // Reuse a bounded immutable page across all clears, including reset
        // without dispatch. This avoids rewriting a shader-visible heap.
        const auto bytes = std::min<size_t>(1u << 20, std::max(inputBytes, stateBytes));
        zeros = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                               L"Field zero page");
        const Mapping mapped(*zeros.Get());
        std::memset(mapped.data(), 0, size_t(zeros->GetDesc().Width)); // clear() copies all of it.
    }

    // Validate before Slot::begin, even if the command list is still in flight.
    // A reservation does not become visible to poll() until the queue signals.
    [[nodiscard]] Plan prepare(Context& context, const FieldFrame& frame) {
        auto* slot = detail::fieldCopySlot(snapshots, frame.copy.tag);
        const auto index = slot ? std::optional<unsigned>(unsigned(slot - snapshots.data())) : std::nullopt;
        Plan plan{schedule.prepare(program, frame, fp::Policy::retain, bindings(), index), frame.inputs, slot};
        plan.input = inputs.Get();
        plan.result = state.at(plan.work.result).Get();
        const auto copy = plan.work.copy;
        if (!plan.destination)
            return plan;
        auto& buffer = plan.destination->buffer;
        const auto bytes = copy.count * sizeof(glm::vec4);
        if (!buffer || buffer->GetDesc().Width < bytes)
            buffer = context.buffer(bytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                                    L"Field snapshot");
        return plan;
    }

    // Slot::begin has waited on this slot's fence. Default-heap buffers decay
    // to COMMON between lists. The source advances only after submission.
    void encode(List& list, size_t slot, const Plan& plan, fp::Lease& lease) {
        const auto& work = plan.work;
        constexpr auto read = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
        constexpr auto copied = D3D12_RESOURCE_STATE_COPY_DEST;
        constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        const auto& transfer = staging.at(slot);
        const auto id = [](const auto& native) { return reinterpret_cast<std::uintptr_t>(native.Get()); };
        const auto memory = [&](const Resource& buffer) { return fp::Memory{id(buffer), buffer->GetDesc().Width}; };
        // Root descriptors have no separate set. The source GPU address
        // selects the immutable state pair used to populate the root.
        const fp::Kernel shader{id(kernel), id(root),
                                {state[0]->GetGPUVirtualAddress(), program.graph ? 0 : state[1]->GetGPUVirtualAddress()},
                                bindings(), 0, D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION,
                                inputs->GetDesc().Width,
                                {state[0]->GetDesc().Width, program.graph ? 0 : state[1]->GetDesc().Width}};
        const fp::Transfer pages{memory(transfer.upload),
                                 plan.destination ? memory(plan.destination->buffer) : fp::Memory{},
                                 program.graph ? graphOffset : 0, id(zeros),
                                 {reinterpret_cast<std::uintptr_t>(plan.input),
                                  reinterpret_cast<std::uintptr_t>(plan.result)},
                                 plan.destination ? std::optional{unsigned(plan.destination - snapshots.data())} : std::nullopt};
        commands.prepare(schedule, work, bindings(), shader, pages, lease);
        if (work.upload) {
            const auto bytes = plan.values.size_bytes();
            std::memcpy(transfer.mapped->data(), plan.values.data(), bytes);
            list.CopyBufferRegion(inputs.Get(), 0, transfer.upload.Get(), 0, bytes);
        } else if (work.clearInputs) {
            clear(list, *inputs.Get());
        }
        if (work.upload || work.clearInputs)
            transition(list, *inputs.Get(), copied, read);

        if (work.clearStates)
            for (const auto& buffer : std::span(state).first(work.buffers))
                clear(list, *buffer.Get());
        auto before = work.clearStates ? copied : D3D12_RESOURCE_STATE_COMMON;
        const bool arena = program.graph && !work.steps.empty();
        auto& start = *state[work.start].Get();
        transition(list, start, before, arena ? write : read);
        if (work.steps.empty())
            return;

        list.SetComputeRootSignature(root.Get());
        list.SetPipelineState(kernel.Get());
        list.SetComputeRootShaderResourceView(1, inputs->GetGPUVirtualAddress());
        if (arena) {
            list.SetComputeRootUnorderedAccessView(2, start.GetGPUVirtualAddress());
            D3D12_RESOURCE_BARRIER order{};
            order.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            order.UAV.pResource = &start;
            commands.record(schedule, work, bindings(), [&](const fp::Step& step, const rhi::Dispatch& command) {
                const auto offset = fp::Compute::dynamicOffset(command);
                std::memcpy(transfer.mapped->data() + offset, &step.dispatch, sizeof(step.dispatch));
                list.SetComputeRootConstantBufferView(0, transfer.upload->GetGPUVirtualAddress() + offset);
                list.Dispatch(command.groups.x, command.groups.y, command.groups.z);
                // The same arena stays bound across dependent dispatches.
                list.ResourceBarrier(1, &order);
            });
            transition(list, start, write, read);
            return;
        }
        commands.record(schedule, work, bindings(), [&](const fp::Step& step, const rhi::Dispatch& command) {
            auto& target = *state[step.target].Get();
            transition(list, target, before, write);
            list.SetComputeRoot32BitConstants(0, 4, step.dispatch.words.data(), 0);
            list.SetComputeRootShaderResourceView(2, command.table.object);
            list.SetComputeRootUnorderedAccessView(3, target.GetGPUVirtualAddress());
            list.Dispatch(command.groups.x, command.groups.y, command.groups.z);
            // The same transition orders the next step and the final pixel reads.
            transition(list, target, write, read);
            before = read;
        });
    }

    void bind(List& list, const Plan& plan) const {
        list.SetGraphicsRootShaderResourceView(2, plan.input->GetGPUVirtualAddress());
        list.SetGraphicsRootShaderResourceView(3, plan.result->GetGPUVirtualAddress());
    }
    // After the last step and before the pixel shader, which only reads this result as well.
    void snapshot(List& list, const Plan& plan) const {
        if (!plan.destination)
            return;
        const auto copy = plan.work.copy;
        auto& source = *plan.result;
        transition(list, source, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyBufferRegion(plan.destination->buffer.Get(), 0, &source, copy.first * sizeof(glm::vec4),
                              copy.count * sizeof(glm::vec4));
        transition(list, source, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
    }
    void submitted(const Plan& plan, UINT64 serial) noexcept {
        const auto copy = schedule.submitted(plan.work);
        if (plan.destination)
            plan.destination->accepted(copy, serial);
    }
    bool poll(Context& context, uint64_t tag, std::span<glm::vec4> destination) {
        auto& slot = detail::fieldCopyForPoll(snapshots, tag, destination.size());
        if (!context.finished(slot.serial))
            return false;
        // A removed device can report UINT64_MAX as the completed fence.
        check(context.gpu->GetDeviceRemovedReason(), "Graphics device lost during field readback");
        const Mapping mapped(*slot.buffer.Get(), {0, destination.size_bytes()});
        std::memcpy(destination.data(), mapped.data(), destination.size_bytes());
        slot.consume();
        return true;
    }

    const FieldProgram program;

  private:
    // These committed buffers are retained for the lifetime of the field.
    [[nodiscard]] fp::Bindings bindings() const {
        const auto id = [](const Resource& buffer) { return reinterpret_cast<std::uintptr_t>(buffer.Get()); };
        return {id(inputs), {id(state[0]), id(state[1])}};
    }

    void clear(List& list, ID3D12Resource& buffer) const {
        const auto size = buffer.GetDesc().Width;
        const auto page = zeros->GetDesc().Width;
        for (UINT64 offset = 0; offset < size; offset += page)
            list.CopyBufferRegion(&buffer, offset, zeros.Get(), 0, std::min(page, size - offset));
    }
    struct Stage {
        Resource upload;
        std::optional<Mapping> mapped;
    };
    ComPtr<ID3D12RootSignature> root;
    Pipeline kernel;
    Resource inputs, zeros;
    std::array<Stage, FRAME_COUNT> staging;
    size_t graphOffset{};
    std::array<Resource, 2> state;
    std::array<Snapshot, FieldCopy::slots> snapshots;
    fp::Schedule schedule;
    fp::Compute commands;
};
} // namespace engine::gpu::d3d12
