// SPDX-License-Identifier: MIT
// Included in the comparison executable's private copy of the D3D12 backend.
// Each camera owns its inputs, SDK state and history. The renderer submits and fences.
#pragma once
#include <FidelityFX/host/ffx_sssr.h>
#include <FidelityFX/host/backends/dx12/ffx_dx12.h>

namespace kit_sssr {
namespace d3d = engine::gpu::d3d12;
using Camera = engine::render::Perspective;
using Frame = engine::gpu::detail::Constants;
using Handle = D3D12_CPU_DESCRIPTOR_HANDLE;
using Sources = std::array<d3d::Resource, 4>; // HDR, motion, D32, octahedral atlas.
constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto target = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr auto depthWrite = D3D12_RESOURCE_STATE_DEPTH_WRITE;
extern unsigned dispatchCount;

inline void require(FfxErrorCode status, const char* operation) {
    if (status != FFX_OK)
        throw std::runtime_error(std::string("AMD SSSR ") + operation + " failed, code " + std::to_string(status));
}

class History {
    std::vector<std::byte> scratch;
    FfxSssrContext context{};

  public:
    History(ID3D12Device& device, FfxDimensions2D size, bool reverse)
        : scratch(ffxGetScratchMemorySizeDX12(FFX_SSSR_CONTEXT_COUNT)) {
        FfxSssrContextDescription desc{};
        desc.flags = reverse ? FFX_SSSR_ENABLE_DEPTH_INVERTED : 0;
        desc.renderSize = size;
        desc.normalsHistoryBufferFormat = FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT;
        require(ffxGetInterfaceDX12(&desc.backendInterface, ffxGetDeviceDX12(&device), scratch.data(),
                                    scratch.size(), FFX_SSSR_CONTEXT_COUNT), "DX12 setup");
        require(ffxSssrContextCreate(&context, &desc), "context creation");
    }
    History(const History&) = delete;
    History& operator=(const History&) = delete;
    ~History() { ffxSssrContextDestroy(&context); }
    void submit(FfxSssrDispatchDescription& job) {
        require(ffxSssrContextDispatch(&context, &job), "dispatch");
        ++dispatchCount;
    }
};

class View {
    FfxDimensions2D size{};
    bool reverse, first = true;
    UINT samples, side, levels;
    Sources source;
    std::array<d3d::Resource, 4> inputs;
    d3d::Resource surface, weight, result, cube;
    d3d::Descriptors heap, attachments;
    d3d::ComPtr<ID3D12RootSignature> conversion, environment, composite;
    d3d::Pipeline prepare, prefilter, apply;
    std::unique_ptr<History> history;
    enum Slot : UINT { sceneInputs = 0, outputs = 4, composed = 8, atlas = 10, mips = 11 };

    void convertEnvironment(d3d::List& list) {
        // The source is already prefiltered. Convert its ten GGX tiles into
        // the cube mip layout expected by the unmodified SSSR shaders.
        list.SetComputeRootSignature(environment.Get());
        list.SetPipelineState(prefilter.Get());
        list.SetComputeRootDescriptorTable(1, heap.gpu(atlas));
        for (UINT mip = 0; mip < levels; ++mip) {
            const UINT extent = side >> mip;
            const struct {
                UINT extent;
                float roughness;
            } face{extent, float(mip) / float(levels - 1)};
            list.SetComputeRoot32BitConstants(0, 2, &face, 0);
            list.SetComputeRootDescriptorTable(2, heap.gpu(mips + mip));
            list.Dispatch((extent + 7) / 8, (extent + 7) / 8, 6);
        }
        d3d::transition(list, *cube.Get(), write, read);
        first = false;
    }
    void dispatch(d3d::List& list, const Frame& frame, const Camera& camera, const engine::gpu::Effects& effects) {
        FfxSssrDispatchDescription job{};
        const auto input = [](const d3d::Resource& r, const wchar_t* name) {
            return ffxGetResourceDX12(r.Get(), ffxGetResourceDescriptionDX12(r.Get()), name);
        };
        job.commandList = ffxGetCommandListDX12(&list);
        job.color = input(inputs[0], L"Exposed scene");
        job.materialParameters = input(inputs[0], L"Roughness in alpha");
        job.normal = input(inputs[1], L"World normal");
        job.motionVectors = input(inputs[2], L"Previous minus current UV");
        job.depth = input(inputs[3], L"Device depth");
        job.environmentMap = input(cube, L"Prefiltered environment");
        // The SDK exposes a LUT binding. Its sample performs the BRDF at
        // composite time. Here the camera has already sampled atlas tile 11.
        job.brdfTexture = ffxGetResourceDX12(source[3].Get(), ffxGetResourceDescriptionDX12(source[3].Get()),
                                            L"Environment and BRDF atlas", FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        job.output = input(result, L"SSSR denoised radiance");
        const auto view = camera.view(), invView = glm::inverse(view);
        const auto projection = frame.vp * invView; // Includes actual raster jitter and depth convention.
        const auto matrix = [](float (&out)[16], const glm::mat4& m) { std::memcpy(out, &m[0][0], sizeof(out)); };
        matrix(job.invViewProjection, glm::inverse(frame.vp));
        matrix(job.projection, projection);
        matrix(job.invProjection, glm::inverse(projection));
        matrix(job.view, view);
        matrix(job.invView, invView);
        matrix(job.prevViewProjection, frame.previous);
        job.renderSize = size;
        job.motionVectorScale = {1, 1};
        job.normalUnPackMul = 1;
        job.roughnessChannel = 3;
        job.isRoughnessPerceptual = true;
        job.iblFactor = frame.reserved[0].w * frame.reserved[1].x;
        // AMD's SDK sample settings. Preserve the relative thickness of
        // the kit's negative controls. AMD's border fade is fixed in HLSL.
        job.depthBufferThickness = .015f * (effects.screenReflections.thickness / .3f);
        job.temporalStabilityFactor = .7f;
        job.roughnessThreshold = .2f;
        job.varianceThreshold = 0;
        job.maxTraversalIntersections = 128;
        job.minTraversalOccupancy = 4;
        job.mostDetailedMip = 0;
        job.samplesPerQuad = 1;
        job.temporalVarianceGuidedTracingEnabled = 1;
        history->submit(job);
    }

  public:
    View(d3d::Context& owner, const std::filesystem::path& dir, const Sources& sources, bool reversed)
        : reverse(reversed), source(sources) {
        auto& device = *owner.gpu.Get();
        const auto desc = source[0]->GetDesc();
        size = {UINT(desc.Width), desc.Height};
        samples = desc.SampleDesc.Count;
        side = std::max(32u, UINT(source[3]->GetDesc().Width / 4));
        levels = std::bit_width(side);
        heap.create(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, mips + levels);
        attachments.create(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2);
        D3D12_CLEAR_VALUE clear{};
        clear.Format = d3d::HDR_FORMAT;
        surface = owner.create(desc, target, D3D12_HEAP_TYPE_DEFAULT, L"SSSR surface", &clear);
        weight = owner.create(desc, target, D3D12_HEAP_TYPE_DEFAULT, L"SSSR specular response", &clear);
        device.CreateRenderTargetView(surface.Get(), nullptr, attachments.cpu(0));
        device.CreateRenderTargetView(weight.Get(), nullptr, attachments.cpu(1));
        device.CreateShaderResourceView(source[0].Get(), nullptr, heap.cpu(sceneInputs));
        device.CreateShaderResourceView(source[1].Get(), nullptr, heap.cpu(sceneInputs + 1));
        device.CreateShaderResourceView(surface.Get(), nullptr, heap.cpu(sceneInputs + 2));
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Format = DXGI_FORMAT_R32_FLOAT;
        z.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        z.ViewDimension = samples == 4 ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (samples == 1)
            z.Texture2D.MipLevels = 1;
        device.CreateShaderResourceView(source[2].Get(), &z, heap.cpu(sceneInputs + 3));
        const auto image = [&](DXGI_FORMAT format, D3D12_RESOURCE_STATES state) {
            return owner.create(d3d::imageDesc(size.width, size.height, format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),
                                state, D3D12_HEAP_TYPE_DEFAULT, L"SSSR single sample");
        };
        inputs = {image(d3d::HDR_FORMAT, write), image(d3d::HDR_FORMAT, write), image(d3d::VELOCITY_FORMAT, write),
                  image(DXGI_FORMAT_R32_FLOAT, write)};
        for (UINT i = 0; i < inputs.size(); ++i)
            device.CreateUnorderedAccessView(inputs[i].Get(), nullptr, nullptr, heap.cpu(outputs + i));
        result = image(d3d::HDR_FORMAT, read);
        device.CreateShaderResourceView(result.Get(), nullptr, heap.cpu(composed));
        device.CreateShaderResourceView(weight.Get(), nullptr, heap.cpu(composed + 1));
        device.CreateShaderResourceView(source[3].Get(), nullptr, heap.cpu(atlas));
        cube = owner.create(d3d::imageDesc(side, side, d3d::HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                           UINT16(levels), 6), write, D3D12_HEAP_TYPE_DEFAULT, L"SSSR sky");
        for (UINT mip = 0; mip < levels; ++mip) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
            view.Format = d3d::HDR_FORMAT;
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray = {mip, 0, 6, 0};
            device.CreateUnorderedAccessView(cube.Get(), nullptr, &view, heap.cpu(mips + mip));
        }
        const auto convert = [&](const std::string& name, UINT count, UINT words, auto& root, auto samplers) {
            D3D12_ROOT_PARAMETER constants{};
            constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            constants.Constants = {0, 0, words};
            const D3D12_DESCRIPTOR_RANGE in{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, count};
            const D3D12_DESCRIPTOR_RANGE out{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, count};
            const std::array params{constants, d3d::table(in), d3d::table(out)};
            root = d3d::signature(device, params, samplers);
            const d3d::Shader shader(dir / name);
            D3D12_COMPUTE_PIPELINE_STATE_DESC pass{};
            pass.pRootSignature = root.Get();
            pass.CS = shader.code();
            return d3d::build(owner, pass);
        };
        const auto suffix = std::to_string(samples) + ".dxil";
        const auto linear = d3d::sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
        prefilter = convert("kit-sssr-cube.dxil", 1, 2, environment, std::array{linear});
        prepare = convert("kit-sssr-input-" + suffix, 4, 6, conversion, std::array<D3D12_STATIC_SAMPLER_DESC, 0>{});
        const D3D12_DESCRIPTOR_RANGE pair{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2};
        composite = d3d::signature(device, std::array{d3d::table(pair)}, {});
        const d3d::Shader vs(dir / "resolve-vs.dxil"), ps(dir / ("kit-sssr-apply-" + suffix));
        auto pass = d3d::graphics(composite.Get(), vs, ps.code(), true, true);
        pass.NumRenderTargets = 1;
        pass.RTVFormats[0] = d3d::HDR_FORMAT;
        pass.SampleDesc.Count = samples;
        pass.RasterizerState.MultisampleEnable = samples > 1;
        auto& blend = pass.BlendState.RenderTarget[0];
        blend.BlendEnable = TRUE;
        blend.DestBlend = D3D12_BLEND_ONE;
        blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN |
                                      D3D12_COLOR_WRITE_ENABLE_BLUE;
        apply = d3d::build(owner, pass);
    }
    bool matches(const Sources& resources) const { return source == resources; }
    void begin(d3d::Context& owner, d3d::List& list, bool cut, Handle color, Handle motion, Handle z) {
        // 1.5 has no per-dispatch reset. Retire a camera's old context only
        // after its last submission completes. No other view shares it.
        if (cut && history) {
            owner.drain();
            history.reset();
        }
        if (!history)
            history = std::make_unique<History>(*owner.gpu.Get(), size, reverse);
        const Handle handles[]{color, motion, attachments.cpu(0), attachments.cpu(1)};
        list.OMSetRenderTargets(4, handles, FALSE, &z);
        const float black[4]{};
        list.ClearRenderTargetView(handles[2], black, 0, nullptr);
        list.ClearRenderTargetView(handles[3], black, 0, nullptr);
    }
    void record(d3d::List& list, UINT slot, const Frame& frame, const Camera& camera,
                const engine::gpu::Effects& effects, Handle color) {
        ID3D12DescriptorHeap* heaps[]{heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        if (first) {
            convertEnvironment(list);
            std::printf("SSSR 1.5 D3D12 view=%u %ux%u %ux sky=%llu\n", slot, size.width, size.height, samples,
                        source[3]->GetDesc().Width);
        }
        d3d::transition(list, *source[0].Get(), pixel, read);
        d3d::transition(list, *source[1].Get(), pixel, read);
        d3d::transition(list, *source[2].Get(), depthWrite, read);
        d3d::transition(list, *surface.Get(), target, read);
        list.SetComputeRootSignature(conversion.Get());
        list.SetPipelineState(prepare.Get());
        const struct {
            UINT width, height;
            float jitterX, jitterY, invStorage;
            UINT reverse;
        } params{size.width, size.height, frame.jitter.z, frame.jitter.w, 1.f / frame.reserved[1].w, UINT(reverse)};
        list.SetComputeRoot32BitConstants(0, 6, &params, 0);
        list.SetComputeRootDescriptorTable(1, heap.gpu(sceneInputs));
        list.SetComputeRootDescriptorTable(2, heap.gpu(outputs));
        list.Dispatch((size.width + 7) / 8, (size.height + 7) / 8, 1);
        d3d::transition(list, *source[0].Get(), read, target);
        d3d::transition(list, *source[1].Get(), read, pixel);
        d3d::transition(list, *source[2].Get(), read, depthWrite);
        d3d::transition(list, *surface.Get(), read, target);
        for (auto& image : inputs)
            d3d::transition(list, *image.Get(), write, read);
        dispatch(list, frame, camera, effects);
        for (auto& image : inputs)
            d3d::transition(list, *image.Get(), read, write);
        d3d::transition(list, *result.Get(), read, pixel);
        d3d::transition(list, *weight.Get(), target, pixel);
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(composite.Get());
        list.SetGraphicsRootDescriptorTable(0, heap.gpu(composed));
        list.SetPipelineState(apply.Get());
        list.OMSetRenderTargets(1, &color, FALSE, nullptr);
        list.DrawInstanced(3, 1, 0, 0);
        d3d::transition(list, *result.Get(), pixel, read);
        d3d::transition(list, *weight.Get(), pixel, target);
        d3d::transition(list, *source[0].Get(), target, pixel);
    }
};

class Views {
    std::array<std::unique_ptr<View>, engine::gpu::passes::output::viewSlots> views;

  public:
    View& begin(d3d::Context& owner, d3d::List& list, const std::filesystem::path& dir, UINT slot, bool cut,
                bool reverse, const d3d::Resource& hdr, const d3d::Resource& velocity, const d3d::Resource& depth,
                const d3d::Resource& atlas, Handle color, Handle motion, Handle z) {
        auto& view = views.at(slot);
        const Sources source{hdr, velocity, depth, atlas};
        if (!view || !view->matches(source)) {
            if (view)
                owner.drain();
            view = std::make_unique<View>(owner, dir, source, reverse);
        }
        view->begin(owner, list, cut, color, motion, z);
        return *view;
    }
};
} // namespace kit_sssr
