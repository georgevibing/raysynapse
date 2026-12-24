#pragma once
// Ambient occlusion of the D3D12 Pipeline, with Quality::ambientOcclusion only. After
// the camera pass, two compute passes read its depth and motion and write the view's
// occlusion field. The next frame's camera pass reads that field. Root signature,
// descriptors and buffers are this pass's own. See docs/ambient-occlusion.md.

#include "../ambient-occlusion.hpp"
#include "../output.hpp"
#include "pipeline.hpp"
#include <vector>

namespace engine::gpu::d3d12 {

class OcclusionPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.

    void create(Context& context, const std::filesystem::path& directory, UINT sceneSamples, bool probes) {
        const D3D12_DESCRIPTOR_RANGE images{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, UINT(sizeof(detail::OcclusionFrame) / 4)};
        const std::array params{constants, table(images), descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 1),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 3)};
        const std::array nearest{sampler(0, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
        root = signature(*context.gpu.Get(), params, nearest);
        const std::string four = sceneSamples == 4 ? "4" : "";
        const Shader horizonCs(directory / ("ambient-occlusion-horizon" + four + ".dxil"));
        const Shader filterCs(directory / ("ambient-occlusion-filter" + four + ".dxil"));
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = root.Get();
        compute.CS = horizonCs.code();
        horizon = build(context, compute, "Create ambient occlusion horizons");
        if (probes) {
            const Shader tracedCs(directory / ("ambient-occlusion-traced" + four + ".dxil"));
            compute.CS = tracedCs.code();
            traced = build(context, compute, "Create traced occlusion");
            const std::array names{"ambient-occlusion-point-rays" + four, std::string("ambient-occlusion-point-smooth"),
                                   "ambient-occlusion-point-filter" + four};
            for (std::size_t i = 0; i < names.size(); ++i) {
                const Shader pointCs(directory / (names[i] + ".dxil"));
                compute.CS = pointCs.code();
                atPoints[i] = build(context, compute, "Create traced occlusion at light points");
            }
        }
        compute.CS = filterCs.code();
        filter = build(context, compute, "Create ambient occlusion filter");
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS * FRAME_COUNT * 2);
        views.resize(SLOTS);
        samples = sceneSamples;
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }

    // Before the camera pass of a view. Allocates the view's buffers on first use or a new
    // size; replacing buffers drains the GPU. Returns the camera pass constant.
    glm::vec4 prepare(Context& context, UINT slot, UINT width, UINT height, const AmbientOcclusion& settings,
                      bool cut, bool reset, const detail::OcclusionCamera& camera, bool accumulate) {
        auto& view = views.at(slot);
        step = detail::occlusionStep(view.track, settings, width, height, cut, reset, camera, accumulate);
        if (!step.run) {
            view.track.valid = false; // The motion of a later frame does not lead back to this field.
            return glm::vec4(0);
        }
        if (view.width != width || view.height != height) {
            if (view.raw)
                context.drain();
            const UINT64 bytes = (UINT64(width) * height + detail::occlusionHeader) * 4;
            const auto uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            view.raw = context.buffer(detail::occlusionRaw(width, height) * 4, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                      L"Ambient occlusion horizons", uav);
            for (auto& field : view.fields)
                field = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                       L"Ambient occlusion field", uav);
            view.width = width;
            view.height = height;
            view.track = {};
            step = detail::occlusionStep(view.track, settings, width, height, cut, reset, camera, accumulate);
        }
        return detail::occlusionConstant(step, settings, width, height);
    }
    // The field the camera pass reads, valid after prepare returned a nonzero strength.
    [[nodiscard]] D3D12_GPU_VIRTUAL_ADDRESS field(UINT slot) const {
        const auto& view = views.at(slot);
        return view.fields[step.read]->GetGPUVirtualAddress();
    }
    [[nodiscard]] bool running() const { return step.run; }
    [[nodiscard]] bool history() const { return step.history; }
    [[nodiscard]] unsigned frame() const { return step.frame; }
    [[nodiscard]] bool reprojecting() const { return step.reproject; }

    // After the camera pass, with its depth in DEPTH_WRITE and motion readable by pixel
    // shaders. Leaves both as it found them. Rebinds nothing of the caller's. A frame that names light
    // points traces from them.
    void record(Context& context, List& list, UINT slot, UINT flight, ID3D12Resource& depth, ID3D12Resource& motion,
                const detail::OcclusionFrame& frame, const AmbientOcclusion& settings, ID3D12Resource* trees) {
        auto& view = views.at(slot);
        const UINT first = (slot * FRAME_COUNT + flight) * 2;
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Format = DXGI_FORMAT_R32_FLOAT;
        z.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (samples == 4) {
            z.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
        } else {
            z.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            z.Texture2D.MipLevels = 1;
        }
        context.gpu->CreateShaderResourceView(&depth, &z, heap.cpu(first));
        context.gpu->CreateShaderResourceView(&motion, nullptr, heap.cpu(first + 1));
        constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto both = pixel | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        transition(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(list, motion, pixel, both);
        const bool rays = settings.quality == OcclusionQuality::traced;
        if (rays)
            transition(list, *trees, pixel, both);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRoot32BitConstants(0, sizeof(frame) / 4, &frame, 0);
        list.SetComputeRootDescriptorTable(1, heap.gpu(first));
        list.SetComputeRootUnorderedAccessView(2, view.raw->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(3, view.fields[step.read]->GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(4, view.fields[step.write]->GetGPUVirtualAddress());
        if (rays)
            list.SetComputeRootShaderResourceView(5, trees->GetGPUVirtualAddress());
        const UINT groupsX = (view.width + 7) / 8, groupsY = (view.height + 7) / 8;
        const bool points = frame.eye.w > 0;
        if (points) {
            for (std::size_t i = 0; i < 2; ++i) {
                list.SetPipelineState(atPoints[i].Get());
                list.Dispatch((view.width + 31) / 32, (view.height + 31) / 32, 2);
                uavBarrier(list, *view.raw.Get());
            }
        } else {
            list.SetPipelineState(rays ? traced.Get() : horizon.Get());
            list.Dispatch(groupsX, groupsY, 1);
            uavBarrier(list, *view.raw.Get());
        }
        list.SetPipelineState(points ? atPoints[2].Get() : filter.Get());
        list.Dispatch(groupsX, groupsY, 1);
        uavBarrier(list, *view.fields[step.write].Get());
        transition(list, motion, both, pixel);
        if (rays)
            transition(list, *trees, both, pixel);
        transition(list, depth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        // Buffers decay to COMMON when the list finishes, so every list starts there.
        detail::occlusionRecorded(view.track, settings, view.width, view.height, step);
    }
    // The view's buffers and history. Only while no submitted list can use them.
    void release(UINT slot) { views.at(slot) = {}; }
    // Forget the history only: the next frame of the view starts again.
    void forget(UINT slot) { views.at(slot).track = {}; }
    // Bytes held for a view.
    [[nodiscard]] UINT64 bytes(UINT slot) const {
        const auto& view = views.at(slot);
        return view.raw ? (detail::occlusionRaw(view.width, view.height) +
                           2 * (UINT64(view.width) * view.height + detail::occlusionHeader)) * 4 : 0;
    }

  private:
    struct View {
        Resource raw;
        std::array<Resource, 2> fields;
        UINT width = 0, height = 0;
        detail::OcclusionTrack track;
    };
    static void uavBarrier(List& list, ID3D12Resource& resource) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = &resource;
        list.ResourceBarrier(1, &barrier);
    }
    ComPtr<ID3D12RootSignature> root;
    Pipeline horizon, traced, filter;
    std::array<Pipeline, 3> atPoints; // Rays, smoothing and the filter from light points.
    Descriptors heap;
    std::vector<View> views;
    detail::OcclusionStep step; // Of the view being recorded.
    UINT samples = 1;
};

} // namespace engine::gpu::d3d12
