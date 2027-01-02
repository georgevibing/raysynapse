// SPDX-License-Identifier: MIT
// Included only in the comparison executable's private D3D12 translation unit.
// The ordinary Pipeline owns submission, fencing and presentation.
#pragma once
#include "prepare.h"
#include <ffx_fsr2.h>
#include <dx12/ffx_fsr2_dx12.h>

namespace kit_fsr {
namespace d3d = raysynapse::gpu::d3d12;
using Frame = raysynapse::gpu::detail::Constants;
using Camera = raysynapse::render::Perspective;
constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto depthWrite = D3D12_RESOURCE_STATE_DEPTH_WRITE;

inline void require(FfxErrorCode status, const char* operation) {
    if (status != FFX_OK)
        throw std::runtime_error(std::string("FSR 2.2.1 ") + operation + " failed, code " + std::to_string(status));
}

class View {
    std::vector<std::byte> scratch;
    FfxFsr2Context fsr{};
    FfxDimensions2D input{}, output{};
    std::array<d3d::Resource, 3> original, converted;
    d3d::Resource result;
    d3d::Descriptors heap;
    d3d::ComPtr<ID3D12RootSignature> root;
    d3d::Pipeline prepare;
    std::array<d3d::Resource, d3d::FRAME_COUNT> display;
    bool first = true;

  public:
    View(d3d::Context& context, const std::array<d3d::Resource, 3>& source, FfxDimensions2D size,
         FfxDimensions2D target, bool reverse)
        : scratch(ffxFsr2GetScratchMemorySizeDX12()), input(size), output(target), original(source) {
        auto& device = *context.gpu.Get();
        const auto texture = [&](FfxDimensions2D shape, DXGI_FORMAT format) {
            const auto desc = d3d::imageDesc(shape.width, shape.height, format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            return context.create(desc, write, D3D12_HEAP_TYPE_DEFAULT, L"FSR reference");
        };
        result = texture(output, d3d::HDR_FORMAT);
        converted = {texture(input, d3d::HDR_FORMAT), texture(input, d3d::VELOCITY_FORMAT),
                     texture(input, DXGI_FORMAT_R32_FLOAT)};
        heap.create(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 6);
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Format = DXGI_FORMAT_R32_FLOAT;
        z.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        z.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        z.Texture2D.MipLevels = 1;
        for (UINT i = 0; i < 3; ++i) {
            device.CreateShaderResourceView(original[i].Get(), i == 2 ? &z : nullptr, heap.cpu(i));
            device.CreateUnorderedAccessView(converted[i].Get(), nullptr, nullptr, heap.cpu(3 + i));
        }
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants = {0, 0, 8};
        const D3D12_DESCRIPTOR_RANGE inputs{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3};
        const D3D12_DESCRIPTOR_RANGE outputs{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 3};
        const std::array params{constants, d3d::table(inputs), d3d::table(outputs)};
        root = d3d::signature(device, params, {});
        D3D12_COMPUTE_PIPELINE_STATE_DESC pass{};
        pass.pRootSignature = root.Get();
        pass.CS = {kitFsrPrepare, sizeof(kitFsrPrepare)};
        prepare = d3d::build(context, pass);
        for (auto& buffer : display)
            buffer = context.buffer(sizeof(Frame), D3D12_RESOURCE_STATE_GENERIC_READ,
                                    D3D12_HEAP_TYPE_UPLOAD, L"FSR display constants");
        FfxFsr2ContextDescription desc{};
        desc.flags = FFX_FSR2_ENABLE_HIGH_DYNAMIC_RANGE;
        if (reverse)
            desc.flags |= FFX_FSR2_ENABLE_DEPTH_INVERTED;
        desc.maxRenderSize = input;
        desc.displaySize = output;
        desc.device = ffxGetDeviceDX12(&device);
        require(ffxFsr2GetInterfaceDX12(&desc.callbacks, &device, scratch.data(), scratch.size()), "DX12 setup");
        require(ffxFsr2ContextCreate(&fsr, &desc), "context creation");
    }
    View(const View&) = delete;
    View& operator=(const View&) = delete;
    ~View() { ffxFsr2ContextDestroy(&fsr); }

    bool matches(const std::array<d3d::Resource, 3>& source, FfxDimensions2D size) const {
        return input.width == size.width && input.height == size.height && source == original;
    }
    // The constants that the display transform reads in place of those of the frame.
    const d3d::Resource& record(d3d::List& list, unsigned view, size_t flight, Frame frame, const Camera& camera,
                                bool reverse, bool reset) {
        const auto& [scene, velocity, depth] = original;
        d3d::transition(list, *scene.Get(), pixel, read);
        d3d::transition(list, *velocity.Get(), pixel, read);
        d3d::transition(list, *depth.Get(), depthWrite, read);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(root.Get());
        list.SetPipelineState(prepare.Get());
        const struct {
            UINT width, height;
            float nearZ, farZ;
            float red, green, blue, storageScale;
        } params{input.width, input.height, camera.orthographic() ? camera.nearClip : 0.f, camera.farClip,
                 frame.clear.x, frame.clear.y, frame.clear.z, frame.reserved[1].w};
        list.SetComputeRoot32BitConstants(0, 8, &params, 0);
        list.SetComputeRootDescriptorTable(1, heap.gpu(0));
        list.SetComputeRootDescriptorTable(2, heap.gpu(3));
        list.Dispatch((input.width + 7) / 8, (input.height + 7) / 8, 1);
        for (auto& item : converted)
            d3d::transition(list, *item.Get(), write, read);
        d3d::transition(list, *velocity.Get(), read, pixel);
        d3d::transition(list, *depth.Get(), read, depthWrite);
        FfxFsr2DispatchDescription job{};
        job.commandList = ffxGetCommandListDX12(&list);
        job.color = ffxGetResourceDX12(&fsr, converted[0].Get(), L"Color");
        job.motionVectors = ffxGetResourceDX12(&fsr, converted[1].Get(), L"Motion");
        job.depth = ffxGetResourceDX12(&fsr, converted[2].Get(), L"Depth");
        job.output = ffxGetResourceDX12(&fsr, result.Get(), L"Output", FFX_RESOURCE_STATE_UNORDERED_ACCESS);
        job.renderSize = input;
        job.jitterOffset = {frame.jitter.x * input.width, frame.jitter.y * input.height};
        job.motionVectorScale = {float(input.width), float(input.height)};
        job.frameTimeDelta = 1000.f / 60.f;
        job.preExposure = frame.reserved[1].x;
        job.reset = first || reset;
        job.cameraNear = reverse ? camera.farClip : camera.nearClip;
        job.cameraFar = reverse ? camera.nearClip : camera.farClip;
        job.cameraFovAngleVertical = camera.fovY;
        job.viewSpaceToMetersFactor = 1;
        require(ffxFsr2ContextDispatch(&fsr, &job), "dispatch");
        if (first) {
            std::printf("FSR 2.2.1 DX12 dispatched view=%u %ux%u -> %ux%u jitter=%.6f,%.6f ortho=%u\n", view,
                        input.width, input.height, output.width, output.height, job.jitterOffset.x, job.jitterOffset.y,
                        unsigned(camera.orthographic()));
            first = false;
        }
        for (auto& item : converted)
            d3d::transition(list, *item.Get(), read, write);
        d3d::transition(list, *scene.Get(), read, D3D12_RESOURCE_STATE_COPY_DEST);
        d3d::transition(list, *result.Get(), write, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyResource(scene.Get(), result.Get());
        d3d::transition(list, *result.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, write);
        d3d::transition(list, *scene.Get(), D3D12_RESOURCE_STATE_COPY_DEST, pixel);

        // Keep the normal display transform and HUD. The previous resolve
        // must not sample a second history or apply the camera jitter twice.
        frame.screen = {float(output.width), float(output.height), 1.f / output.width, 1.f / output.height};
        frame.finishBloom.w = frame.temporal.x = 0;
        frame.reserved[1].w = 1;
        frame.jitter = {};
        const auto& constants = display.at(flight);
        std::memcpy(d3d::Mapping(*constants.Get()).data(), &frame, sizeof(frame));
        return constants;
    }
};

struct Views {
    std::array<std::unique_ptr<View>, 1 + raysynapse::gpu::maxTargets> views;
    const d3d::Resource& resolve(d3d::Context& context, d3d::List& list, unsigned index, size_t flight,
                                 const d3d::Resource& color, const d3d::Resource& velocity, const d3d::Resource& depth,
                                 const Frame& frame, const Camera& camera, bool reverse, bool reset, UINT width, UINT height) {
        auto& view = views.at(index);
        const std::array source{color, velocity, depth};
        const FfxDimensions2D input{UINT(frame.screen.x), UINT(frame.screen.y)};
        if (!view || !view->matches(source, input)) {
            if (view)
                context.drain();
            view = std::make_unique<View>(context, source, input, FfxDimensions2D{width, height}, reverse);
        }
        return view->record(list, index, flight, frame, camera, reverse, reset);
    }
};
} // namespace kit_fsr
