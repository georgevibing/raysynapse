#include "../device.hpp"
#include "slot.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace engine::gpu {
namespace d3d12 {
namespace {
enum Root : UINT { FRAME, DRAW, INSTANCES, MATERIAL };
constexpr auto PRESENT = D3D12_RESOURCE_STATE_PRESENT;
constexpr auto RENDER = D3D12_RESOURCE_STATE_RENDER_TARGET;

ComPtr<ID3D12RootSignature> forwardSignature(ID3D12Device& gpu) {
    const D3D12_DESCRIPTOR_RANGE maps{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 1, 0, 0};
    D3D12_ROOT_PARAMETER draw{};
    draw.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    draw.Constants = {1, 0, 1};
    const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), draw,
                            descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0), table(maps)};
    const std::array samplers{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP)};
    return signature(gpu, params, samplers);
}

struct Forward {
    ComPtr<ID3D12RootSignature> root;
    std::array<Pipeline, 2> opaque, transparent;

    void create(Context& context, const std::filesystem::path& directory) {
        root = forwardSignature(*context.gpu.Get());
        const Shader vs(directory / "forward-vs.dxil"), ps(directory / "forward-ps.dxil");
        for (size_t side = 0; side < opaque.size(); ++side) {
            auto desc = graphics(root.Get(), vs, ps.code(), side != 0);
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = OUTPUT_FORMAT;
            opaque[side] = build(context, desc);
            desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            auto& target = desc.BlendState.RenderTarget[0];
            target.BlendEnable = TRUE;
            target.SrcBlend = D3D12_BLEND_SRC_ALPHA;
            target.DestBlend = target.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            transparent[side] = build(context, desc);
        }
    }
};

} // namespace
} // namespace d3d12

struct Device::Impl {
    d3d12::Context context;
    d3d12::Display display;
    d3d12::Descriptors rtvs, dsv, heap;
    d3d12::Resource depth;
    d3d12::Geometry geometry;
    std::vector<render::MaterialMaps> originals;
    detail::MapBudget<d3d12::Bindings, d3d12::FRAME_COUNT> maps;
    detail::SkinUpload skin;
    d3d12::Forward pipeline;
    std::array<d3d12::Slot, d3d12::FRAME_COUNT> slots;
    unsigned width = 0, height = 0;
    size_t cursor = 0;
    bool rendered = false;
    glm::vec4 offscreenClear{};

    Impl(render::Scene& scene, const Config& config) : context(config.debug), skin(scene) {
        d3d12::checkExtent(config.width, config.height);
        pipeline.create(context, config.shaderDirectory);
        auto bindings = render::bindMaterials(scene);
        geometry.upload(context, heap, scene, bindings);
        if (config.materialMaps)
            originals = std::move(bindings);
        rtvs.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, d3d12::FRAME_COUNT);
        dsv.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        display.create(context, static_cast<HWND>(config.window), config.width, config.height);
        resize(config.width, config.height, config.offscreenClear);
    }

    ~Impl() {
        // Wait while every referenced allocation is still alive.
        try {
            context.drain();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
        }
    }

    void resize(unsigned w, unsigned h, glm::vec4 hint) {
        validateLighting({.clear = hint});
        if (w == width && h == height)
            return;
        const D3D12_CLEAR_VALUE preferred{d3d12::OUTPUT_FORMAT, {{hint.x, hint.y, hint.z, hint.w}}};
        display.resize(context, rtvs, w, h, &preferred);
        offscreenClear = hint;
        rendered = false;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = d3d12::DEPTH_FORMAT;
        clear.DepthStencil = {1, 0};
        depth =
            context.create(d3d12::imageDesc(w, h, clear.Format, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL),
                           D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_HEAP_TYPE_DEFAULT, L"View depth", &clear);
        context.gpu->CreateDepthStencilView(depth.Get(), nullptr, dsv.cpu(0));
        width = w;
        height = h;
        context.diagnostics();
    }

    void submit(const render::FramePacket<>& packet, const Lighting& lighting) {
        if (maps.failed())
            throw std::logic_error("Recreate the device after a failed submission");
        const auto frame = makeUniforms(packet, lighting, width, height, geometry.draws.size());
        auto& slot = slots[cursor];
        auto& list = slot.begin(context, frame, packet.instances);
        const auto* current = maps.active();
        const auto& active = current ? current->heap : heap;
        slot.updateVertices(context, list, geometry, skin);
        const auto index = display.acquire();
        auto& target = display.surface(index);
        const auto color = rtvs.cpu(index), z = dsv.cpu(0);
        d3d12::transition(list, target, d3d12::PRESENT, d3d12::RENDER);
        d3d12::viewport(list, width, height);
        list.OMSetRenderTargets(1, &color, FALSE, &z);
        list.ClearRenderTargetView(color, &lighting.clear.x, 0, nullptr);
        list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        ID3D12DescriptorHeap* heaps[] = {active.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(pipeline.root.Get());
        const auto base = slot.upload->GetGPUVirtualAddress();
        list.SetGraphicsRootConstantBufferView(d3d12::FRAME, base);
        list.SetGraphicsRootShaderResourceView(d3d12::INSTANCES, base + sizeof(frame));
        geometry.bind(list);
        const auto pass = [&](const auto& ids, const auto& states) {
            geometry.draw(
                list, active, ids, d3d12::DRAW, d3d12::MATERIAL,
                [&](unsigned, unsigned, unsigned side) { return d3d12::Binding{states[side].Get()}; });
        };
        pass(packet.opaque, pipeline.opaque);
        pass(packet.transparent, pipeline.transparent);
        d3d12::transition(list, target, d3d12::RENDER, d3d12::PRESENT);
        try {
            if (maps.pending()) {
                slot.serial = context.submit(*current->batch->list.Get());
            }
            slot.serial = context.submit(list);
            if (!originals.empty())
                maps.submitted(cursor);
        } catch (...) {
            maps.fail();
            throw;
        }
        skin.committed();
        cursor = (cursor + 1) % slots.size();
        display.present(context, true);
        context.diagnostics();
        rendered = true;
    }
};

Device::Device(render::Scene& scene, const Config& config) {
    // Reject a missing build capability before bindMaterials can append fallbacks.
    initMaps(scene, config.materialMaps);
    impl_ = std::make_unique<Impl>(scene, config);
}
Device::~Device() = default;
std::string Device::adapter() const {
    return impl_->context.name;
}
void Device::resize(unsigned width, unsigned height) {
    impl_->resize(width, height, impl_->offscreenClear);
}
void Device::resize(unsigned width, unsigned height, glm::vec4 offscreenClear) {
    impl_->resize(width, height, offscreenClear);
}
void Device::setMaterialMaps(std::span<const MaterialMap> maps) {
    prepareMaps(maps);
    auto& budget = impl_->maps;
    if (budget.failed())
        throw std::logic_error("Recreate the device after a failed submission");
    if (maps.empty()) {
        budget.reset();
        return;
    }
    const detail::MapSet plan(impl_->originals.size(), maps);
    const auto charge = d3d12::measureMaps(*impl_->context.gpu.Get(), plan, 0);
    budget.replace(charge, [&](auto spare) {
        return impl_->geometry.replacePlanned(impl_->context, impl_->originals, plan, 0, std::move(spare));
    });
}
void Device::render(const render::FramePacket<>& packet, const Lighting& lighting) {
    impl_->submit(packet, lighting);
}
void Device::capture(const std::filesystem::path& path) const {
    d3d12::capture(impl_->context, impl_->display, impl_->rendered, path);
}
} // namespace engine::gpu
