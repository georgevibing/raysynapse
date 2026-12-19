#pragma once
// Output pass of the D3D12 Pipeline: automatic exposure and HDR encoding. The
// resolve writes exposed linear colour and its luminance into a view-sized
// RGBA16F image. This pass meters it, adapts the view's exposure on the GPU and
// maps it to the window or target. Everything here exists only with
// Quality::outputPass. Root signature, heaps and images are its own.

#include "../hud.hpp"
#include "../output.hpp"
#include "pipeline.hpp"
#include <cstring>
#include <optional>
#include <vector>

namespace engine::gpu::d3d12 {

class OutputPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets);
    static constexpr UINT RING = 64; // Readback entries of 32 bytes.

    void create(Context& context, const std::filesystem::path& directory) {
        const D3D12_DESCRIPTOR_RANGE image{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, UINT(sizeof(detail::OutputFrame) / 4)};
        const std::array params{constants, table(image), descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 1),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1)};
        root = signature(*context.gpu.Get(), params, {});
        const Shader meterCs(directory / "output-meter.dxil"), adaptCs(directory / "output-adapt.dxil");
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = root.Get();
        compute.CS = meterCs.code();
        meter = build(context, compute, "Create exposure meter");
        compute.CS = adaptCs.code();
        adapt = build(context, compute, "Create exposure adaptation");
        const Shader vs(directory / "output-vs.dxil"), ps(directory / "output-ps.dxil");
        auto desc = graphics(root.Get(), vs, ps.code(), true, true);
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = OUTPUT_FORMAT;
        sdr = build(context, desc);
        desc.RTVFormats[0] = HDR_FORMAT;
        hdr = build(context, desc);
        const auto uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        bins = context.buffer(detail::outputBins * 2 * 4, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                              L"Exposure histogram", uav);
        states = context.buffer(SLOTS * 32, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                L"Exposure states", uav);
        readback = context.buffer(RING * 32, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                                  L"Exposure readback");
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS);
        rtvs.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, SLOTS);
        images.resize(SLOTS);
        ring.resize(RING);
        // Zero the histogram and every state, so the first frame of each view is invalid.
        const auto allocator = context.allocator();
        const auto list = context.commandList(*allocator.Get());
        zero(*list.Get(), context);
        context.wait(context.submit(*list.Get()));
        context.diagnostics();
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }

    // The resolve target for a view. Replacing an image of another size drains the GPU.
    D3D12_CPU_DESCRIPTOR_HANDLE prepare(Context& context, UINT slot, UINT width, UINT height) {
        auto& image = images.at(slot);
        if (image) {
            const auto desc = image->GetDesc();
            if (desc.Width == width && desc.Height == height)
                return rtvs.cpu(slot);
            context.drain();
        }
        D3D12_CLEAR_VALUE clear{};
        clear.Format = HDR_FORMAT;
        image = context.create(imageDesc(width, height, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_HEAP_TYPE_DEFAULT,
                               L"Linear display", &clear);
        context.gpu->CreateRenderTargetView(image.Get(), nullptr, rtvs.cpu(slot));
        context.gpu->CreateShaderResourceView(image.Get(), nullptr, heap.cpu(slot));
        return rtvs.cpu(slot);
    }
    // Only while no submitted list can read the image.
    void release(UINT slot) { images.at(slot).Reset(); }
    [[nodiscard]] ID3D12Resource& image(UINT slot) const { return *images.at(slot).Get(); }
    // Bytes of the view's linear image, zero without one.
    [[nodiscard]] UINT64 imageBytes(Context& context, UINT slot) const {
        if (!images.at(slot))
            return 0;
        const auto desc = images[slot]->GetDesc();
        return context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
    }

    // After the resolve: the linear image is in the render target state and the
    // output target is bound for drawing. Leaves the linear image readable.
    void record(List& list, const detail::OutputFrame& frame, D3D12_CPU_DESCRIPTOR_HANDLE output, bool hdrOutput) {
        const UINT slot = frame.view.x;
        auto& linear = *images.at(slot).Get();
        constexpr auto shaderRead =
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        transition(list, linear, D3D12_RESOURCE_STATE_RENDER_TARGET, shaderRead);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        constexpr UINT words = sizeof(detail::OutputFrame) / 4;
        const bool automatic = frame.exposure.y > 0;
        auto& state = *states.Get();
        if (automatic) {
            list.SetComputeRootSignature(root.Get());
            list.SetComputeRoot32BitConstants(0, words, &frame, 0);
            list.SetComputeRootDescriptorTable(1, heap.gpu(slot));
            list.SetComputeRootUnorderedAccessView(2, bins->GetGPUVirtualAddress());
            list.SetComputeRootUnorderedAccessView(3, state.GetGPUVirtualAddress());
            transition(list, *bins.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            transition(list, state, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            list.SetPipelineState(meter.Get());
            list.Dispatch((frame.view.y / 2 + 16) / 16, (frame.view.z / 2 + 16) / 16, 1);
            uavBarrier(list, *bins.Get());
            list.SetPipelineState(adapt.Get());
            list.Dispatch(1, 1, 1);
            uavBarrier(list, state);
            transition(list, state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_COPY_SOURCE);
            // Keep the reading without waiting. Skip it if the ring entry is still on its way.
            auto& entry = ring[next];
            if (!entry.pending) {
                list.CopyBufferRegion(readback.Get(), next * 32, &state, slot * 32, 32);
                entry = {0, slot, true, true};
                next = (next + 1) % RING;
            }
        }
        list.SetGraphicsRootSignature(root.Get());
        list.SetGraphicsRoot32BitConstants(0, words, &frame, 0);
        list.SetGraphicsRootDescriptorTable(1, heap.gpu(slot));
        list.SetGraphicsRootShaderResourceView(4, state.GetGPUVirtualAddress());
        list.SetPipelineState(hdrOutput ? hdr.Get() : sdr.Get());
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list.OMSetRenderTargets(1, &output, FALSE, nullptr);
        list.DrawInstanced(3, 1, 0, 0);
        transition(list, linear, shaderRead, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    // The list holding the entries recorded since the last call was submitted.
    void submitted(UINT64 serial) {
        for (auto& entry : ring)
            if (entry.pending && entry.unsubmitted) {
                entry.serial = serial;
                entry.unsubmitted = false;
            }
    }
    // A failed submission records nothing that will ever finish.
    void abandon() {
        for (auto& entry : ring)
            if (entry.unsubmitted)
                entry = {};
    }

    // Collect finished readings. Never waits.
    template <class Read> void poll(Context& context, Read&& read) {
        bool any = false;
        for (const auto& entry : ring)
            any = any || (entry.pending && !entry.unsubmitted && context.finished(entry.serial));
        if (!any)
            return;
        const Mapping mapped(*readback.Get(), {0, RING * 32});
        for (UINT i = 0; i < RING; ++i) {
            auto& entry = ring[i];
            if (!entry.pending || entry.unsubmitted || !context.finished(entry.serial))
                continue;
            float values[8];
            std::memcpy(values, mapped.data() + i * 32, sizeof(values));
            read(entry.slot, detail::parseReading(values));
            entry = {};
        }
    }

  private:
    struct Entry {
        UINT64 serial = 0;
        UINT slot = 0;
        bool pending = false, unsubmitted = false;
    };
    ComPtr<ID3D12RootSignature> root;
    Pipeline meter, adapt, sdr, hdr;
    Resource bins, states, readback;
    Descriptors heap, rtvs;
    std::vector<Resource> images;
    std::vector<Entry> ring;
    UINT next = 0;

    static void uavBarrier(List& list, ID3D12Resource& resource) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = &resource;
        list.ResourceBarrier(1, &barrier);
    }
    void zero(List& list, Context& context) {
        const UINT64 bytes = SLOTS * 32 + detail::outputBins * 8;
        auto upload = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                     L"Exposure reset");
        {
            const Mapping mapped(*upload.Get());
            std::memset(mapped.data(), 0, size_t(bytes));
        }
        list.CopyBufferRegion(states.Get(), 0, upload.Get(), 0, SLOTS * 32);
        list.CopyBufferRegion(bins.Get(), 0, upload.Get(), SLOTS * 32, detail::outputBins * 8);
        staging = std::move(upload);
    }
    Resource staging;
};

} // namespace engine::gpu::d3d12
