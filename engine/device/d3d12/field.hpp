#pragma once

#include "pipeline.hpp"
#include "../transport.hpp"
#include <algorithm>
#include <cstring>
#include <optional>

namespace engine::gpu::d3d12 {
// A field lives in its own coordinate system. Neither a view cut nor a
// replacement of the render targets changes the last submitted state.
class FieldPass {
    // A snapshot survives frame-slot reuse, reset and resize until it is consumed.
    struct Snapshot {
        Resource buffer;
        uint64_t tag = 0;
        UINT64 serial = 0;
        unsigned count = 0;
    };
    static constexpr size_t graphStride = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
    static_assert(sizeof(detail::FieldDispatch) <= graphStride &&
                  offsetof(detail::FieldDispatch, bindings) == 16);

  public:
    struct Plan {
        std::vector<detail::FieldDispatch> dispatches;
        FieldCopy copy;
        Snapshot* destination = nullptr;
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
        std::memset(mapped.data(), 0, bytes);
    }

    // Validate before Slot::begin, even if the command list is still in flight.
    // A reservation does not become visible to poll() until the queue signals.
    [[nodiscard]] Plan prepare(Context& context, const FieldFrame& frame) {
        Plan plan;
        if (program.graph)
            plan.dispatches = detail::fieldSchedule(program, frame);
        const auto copy = frame.copy;
        if (!copy.tag)
            return plan;
        if (!copy.count || copy.count > FieldCopy::maxRecords || copy.first >= program.states ||
            copy.count > program.states - copy.first)
            throw std::invalid_argument("Field copy outside state");
        for (auto& slot : snapshots) {
            if (slot.tag == copy.tag)
                throw std::invalid_argument("Consume the previous field copy before reusing its tag");
            if (!slot.tag && !plan.destination)
                plan.destination = &slot;
        }
        if (!plan.destination)
            throw std::invalid_argument("Consume a field copy before requesting another");
        auto& buffer = plan.destination->buffer;
        const auto bytes = copy.count * sizeof(glm::vec4);
        if (!buffer || buffer->GetDesc().Width < bytes)
            buffer = context.buffer(bytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                                    L"Field snapshot");
        plan.copy = copy;
        return plan;
    }

    // Slot::begin has waited on this slot's fence. The default-heap buffers
    // are serialized by the graphics queue and decay to COMMON between lists.
    // Advance a local cursor only. Publish the result after queue submission.
    [[nodiscard]] unsigned encode(List& list, size_t slot, const FieldFrame& frame, const Plan& plan) const {
        constexpr auto read = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
        constexpr auto copied = D3D12_RESOURCE_STATE_COPY_DEST;
        constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        const bool active = !frame.inputs.empty();
        if (active) {
            const auto& transfer = staging[slot];
            const auto bytes = frame.inputs.size_bytes();
            std::memcpy(transfer.mapped->data(), frame.inputs.data(), bytes);
            list.CopyBufferRegion(inputs.Get(), 0, transfer.upload.Get(), 0, bytes);
        } else if (!initialized) {
            clear(list, *inputs.Get());
        }
        if (active || !initialized)
            transition(list, *inputs.Get(), copied, read);

        const bool reset = !initialized || (active && frame.reset);
        if (reset)
            for (const auto& buffer : std::span(state).first(program.graph ? 1 : 2))
                clear(list, *buffer.Get());
        unsigned source = current;
        auto before = reset ? copied : D3D12_RESOURCE_STATE_COMMON;
        if (program.graph && !plan.dispatches.empty()) {
            auto& arena = *state[0].Get();
            transition(list, arena, before, write);
            list.SetComputeRootSignature(root.Get());
            list.SetPipelineState(kernel.Get());
            list.SetComputeRootShaderResourceView(1, inputs->GetGPUVirtualAddress());
            list.SetComputeRootUnorderedAccessView(2, arena.GetGPUVirtualAddress());
            D3D12_RESOURCE_BARRIER order{};
            order.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            order.UAV.pResource = &arena;
            const auto& transfer = staging[slot];
            size_t offset = graphOffset;
            for (const auto& pass : plan.dispatches) {
                std::memcpy(transfer.mapped->data() + offset, &pass, sizeof(pass));
                list.SetComputeRootConstantBufferView(0, transfer.upload->GetGPUVirtualAddress() + offset);
                list.Dispatch((pass.words[3] + 63) / 64, 1, 1);
                list.ResourceBarrier(1, &order);
                offset += graphStride;
            }
            transition(list, arena, write, read);
            return 0;
        }
        transition(list, *state[source].Get(), before, read);
        if (program.graph || !active || !frame.steps)
            return source;

        list.SetComputeRootSignature(root.Get());
        list.SetPipelineState(kernel.Get());
        list.SetComputeRootShaderResourceView(1, inputs->GetGPUVirtualAddress());
        for (unsigned step = 0; step < frame.steps; ++step) {
            const unsigned target = 1 - source;
            transition(list, *state[target].Get(), before, write);
            const UINT info[]{program.inputs, program.states, step, frame.steps};
            list.SetComputeRoot32BitConstants(0, 4, info, 0);
            list.SetComputeRootShaderResourceView(2, state[source]->GetGPUVirtualAddress());
            list.SetComputeRootUnorderedAccessView(3, state[target]->GetGPUVirtualAddress());
            list.Dispatch((program.states + 63) / 64, 1, 1);
            // The same transition orders the next step and the final pixel reads.
            transition(list, *state[target].Get(), write, read);
            source = target;
            before = read;
        }
        return source;
    }

    void bind(List& list, unsigned result) const {
        list.SetGraphicsRootShaderResourceView(2, inputs->GetGPUVirtualAddress());
        list.SetGraphicsRootShaderResourceView(3, state[result]->GetGPUVirtualAddress());
    }
    // The pixel shader has finished reading this result. The subsequent
    // direct-queue submission sees the state buffer decay back to COMMON.
    void snapshot(List& list, unsigned result, const Plan& plan) const {
        if (!plan.destination)
            return;
        auto& source = *state[result].Get();
        transition(list, source, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyBufferRegion(plan.destination->buffer.Get(), 0, &source, plan.copy.first * sizeof(glm::vec4),
                              plan.copy.count * sizeof(glm::vec4));
    }
    void submitted(unsigned result, const Plan& plan, UINT64 serial) noexcept {
        if (auto* slot = plan.destination) {
            slot->tag = plan.copy.tag;
            slot->count = plan.copy.count;
            slot->serial = serial;
        }
        current = result;
        initialized = true;
    }
    bool poll(Context& context, uint64_t tag, std::span<glm::vec4> destination) {
        for (auto& slot : snapshots) {
            if (!slot.tag || slot.tag != tag)
                continue;
            if (destination.size() != slot.count)
                throw std::invalid_argument("Destination size must match the field copy count");
            if (!context.finished(slot.serial))
                return false;
            // A removed device can report UINT64_MAX as the completed fence.
            check(context.gpu->GetDeviceRemovedReason(), "Graphics device lost during field readback");
            const Mapping mapped(*slot.buffer.Get(), {0, destination.size_bytes()});
            std::memcpy(destination.data(), mapped.data(), destination.size_bytes());
            slot.tag = 0;
            return true;
        }
        throw std::invalid_argument("Unknown or consumed field copy tag");
    }

    const FieldProgram program;

  private:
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
    unsigned current = 0;
    bool initialized = false;
};
} // namespace engine::gpu::d3d12
