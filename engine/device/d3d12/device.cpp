#include "../device.hpp"
#include "slot.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include "overlay.hpp"
#include "cull.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace engine::gpu {
namespace d3d12 {
namespace {
enum Root : UINT { FRAME, DRAW, INSTANCES, MATERIAL };
constexpr auto PRESENT = D3D12_RESOURCE_STATE_PRESENT;
constexpr auto RENDER = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr auto SAMPLED = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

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
    d3d12::CullPass culling; // Config::gpuCulling only
    std::array<d3d12::Slot, d3d12::FRAME_COUNT> slots;
    unsigned width = 0, height = 0;
    size_t cursor = 0;
    bool rendered = false;
    glm::vec4 offscreenClear{};
    bool vsync = true;
    std::filesystem::path shaderDirectory;
    std::vector<render::MaterialMaps> bound;

    // Optional multi-view display. Absent until setTargets or present.
    struct Feed {
        d3d12::Resource color, depth;
        RenderTarget shape;
        bool defined = false; // Drawn, or cleared to black for a view that samples it.
    };
    struct Views {
        d3d12::HudPass hud;
        std::array<d3d12::Slot, d3d12::FRAME_COUNT> slots;
        std::array<d3d12::UploadRing, d3d12::FRAME_COUNT> rings;
        std::vector<Feed> feeds;
        std::vector<uint8_t> rendered;
        d3d12::Descriptors rtv, dsv, monitor;
        bool monitors = false, open = false;
        size_t cursor = 0;
        unsigned recorded = 0;
        DisplayStats stats;
    };
    std::unique_ptr<Views> views;

    Impl(render::Scene& scene, const Config& config) : context({.validate = config.debug, .validateShaders = config.debugShaders, .mark = config.markPasses, .software = config.softwareAdapter, .follow = config.trackMemory,
                   .preference = config.preferLowPower ? DXGI_GPU_PREFERENCE_MINIMUM_POWER : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE}),
          skin(scene) {
        d3d12::checkExtent(config.width, config.height);
        vsync = config.vsync;
        shaderDirectory = config.shaderDirectory;
        pipeline.create(context, config.shaderDirectory);
        if (config.gpuCulling)
            culling.create(context, config.shaderDirectory, *pipeline.root.Get(), d3d12::DRAW, scene);
        auto bindings = render::bindMaterials(scene);
        geometry.compression.forceUncompressed = config.forceUncompressedTextures;
        geometry.upload(context, heap, scene, bindings);
        bound = bindings;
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

    // After a failure, slot serials may no longer cover the work that uses their memory.
    void requireUsable() const {
        if (maps.failed())
            throw std::logic_error("Recreate the device after a failed submission");
    }

    void submit(const render::FramePacket<>& packet, const Lighting& lighting) {
        requireUsable();
        if (views && views->open)
            throw std::logic_error("Present the recorded views before rendering to the window");
        const auto frame =
            makeUniforms(packet, lighting, width, height, geometry.draws.size(), culling.enabled());
        // Plan GPU culling on the host before recording. Overflow culls on the host.
        std::span<const unsigned> solid = packet.opaque;
        const bool indirect = packet.gpuDriven && culling.prepare(geometry, solid, skin.firstDraw());
        if (packet.gpuDriven && !indirect)
            solid = culling.survivors(packet.view.viewProjection, packet.instances, packet.opaque);
        auto& slot = slots[cursor];
        const auto changes = slot.stageVertices(context, skin);
        auto& list = slot.begin(context, frame, packet.instances);
        const auto* current = maps.active();
        const auto& active = current ? current->heap : heap;
        slot.updateVertices(list, geometry, changes);
        if (indirect)
            culling.record(list, static_cast<UINT>(cursor), packet.view.viewProjection,
                           slot.upload->GetGPUVirtualAddress() + sizeof(frame), packet.instances.size());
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
        if (indirect)
            culling.draw(list, geometry, active, d3d12::MATERIAL, pipeline.opaque);
        else
            pass(solid, pipeline.opaque);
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
        display.present(context, vsync);
        context.diagnostics();
        rendered = true;
    }

    Views& ensureViews() {
        if (!originals.empty())
            throw std::logic_error("Display targets require Config::materialMaps = false");
        if (!views) {
            auto next = std::make_unique<Views>();
            next->hud.create(context, shaderDirectory, geometry.textures);
            views = std::move(next);
        }
        return *views;
    }

    // One command list per displayed frame. Its slot fence is waited here only.
    d3d12::List& open(Views& v) {
        auto& slot = v.slots[v.cursor];
        if (v.open)
            return *slot.list.Get();
        const auto changes = slot.stageVertices(context, skin);
        if (!slot.allocator) {
            auto next = context.allocator();
            slot.list = context.commandList(*next.Get());
            slot.allocator = std::move(next);
        } else {
            context.wait(slot.serial);
            d3d12::check(slot.allocator->Reset(), "Reset display allocator");
            d3d12::check(slot.list->Reset(slot.allocator.Get(), nullptr), "Reset display commands");
        }
        v.rings[v.cursor].reset();
        v.open = true;
        v.recorded = 0;
        // Commit the revision copied here, not the one current at present(). This list must
        // be submitted before any other rendering. A failed submission requires a new device.
        if (slot.updateVertices(*slot.list.Get(), geometry, changes))
            skin.committed();
        return *slot.list.Get();
    }

    void release(Views& v) {
        v.feeds.clear();
        v.rendered.clear();
        v.monitors = false;
        v.monitor = {};
        for (UINT i = 0; i < maxTargets; ++i)
            v.hud.setFeed(context, i, nullptr);
    }

    void setTargets(std::span<const RenderTarget> list) {
        using namespace d3d12;
        requireUsable();
        if (!originals.empty())
            throw std::logic_error("Display targets require Config::materialMaps = false");
        detail::validateTargets(list, geometry.materialOffset.size(), D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION);
        if (views && views->open)
            throw std::logic_error("Present the recorded views before changing targets");
        if (list.empty()) {
            if (views && !views->feeds.empty()) {
                context.drain();
                release(*views);
            }
            return;
        }
        auto& v = ensureViews();
        if (std::ranges::equal(list, v.feeds, {}, {}, &Feed::shape))
            return;
        // Allocate the replacement first. A failure leaves the current set intact.
        const auto n = static_cast<UINT>(list.size());
        std::vector<Feed> next(n);
        D3D12_CLEAR_VALUE depthClear{};
        depthClear.Format = DEPTH_FORMAT;
        depthClear.DepthStencil = {1, 0};
        for (UINT i = 0; i < n; ++i) {
            const UINT w = list[i].width, h = list[i].height;
            const auto& hint = list[i].clearHint;
            const D3D12_CLEAR_VALUE preferred{OUTPUT_FORMAT, {{hint.x, hint.y, hint.z, hint.w}}};
            next[i].shape = list[i];
            // Contents stay undefined until renderTo(), which clears before any draw or sample.
            next[i].color = context.create(
                imageDesc(w, h, DXGI_FORMAT_R8G8B8A8_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                SAMPLED, D3D12_HEAP_TYPE_DEFAULT, L"Display target", &preferred);
            next[i].depth =
                context.create(imageDesc(w, h, DEPTH_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL),
                               D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_HEAP_TYPE_DEFAULT,
                               L"Display target depth", &depthClear);
        }
        auto& gpu = *context.gpu.Get();
        Descriptors rtv, newDsv, monitor;
        rtv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, n);
        newDsv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, n);
        D3D12_RENDER_TARGET_VIEW_DESC target{};
        target.Format = OUTPUT_FORMAT;
        target.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        for (UINT i = 0; i < n; ++i) {
            gpu.CreateRenderTargetView(next[i].color.Get(), &target, rtv.cpu(i));
            gpu.CreateDepthStencilView(next[i].depth.Get(), nullptr, newDsv.cpu(i));
        }
        // Monitor table: the same layout as the scene heap with feeds as albedo.
        const bool monitors =
            std::ranges::any_of(list, [](const auto& t) { return t.material != UINT32_MAX; });
        if (monitors) {
            const auto& offsets = geometry.materialOffset;
            monitor.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, offsets.back() + 3);
            const auto albedo = feedView(true);
            for (UINT m = 0; m < offsets.size(); ++m)
                for (UINT j = 0; j < 3; ++j) {
                    const auto slot = monitor.cpu(offsets[m] + j);
                    const auto feed = std::ranges::find(list, m, &RenderTarget::material);
                    if (j == 0 && feed != list.end())
                        gpu.CreateShaderResourceView(next[feed - list.begin()].color.Get(), &albedo, slot);
                    else
                        gpu.CreateShaderResourceView(geometry.textures.at(bound[m][j]).Get(), nullptr, slot);
                }
        }
        // A configuration change, like resize: retire every frame that can read the old set.
        context.drain();
        v.feeds = std::move(next);
        v.rtv = std::move(rtv);
        v.dsv = std::move(newDsv);
        v.monitor = std::move(monitor);
        v.monitors = monitors;
        v.rendered.assign(n, 0);
        for (UINT i = 0; i < maxTargets; ++i)
            v.hud.setFeed(context, i, i < n ? v.feeds[i].color.Get() : nullptr);
        context.diagnostics();
    }

    void renderTo(unsigned id, const render::FramePacket<>& packet, const Lighting& lighting) {
        using namespace d3d12;
        requireUsable();
        if (!views || id >= views->feeds.size())
            throw std::invalid_argument("Render target out of range");
        auto& v = *views;
        auto& feed = v.feeds[id];
        const auto frame =
            makeUniforms(packet, lighting, feed.shape.width, feed.shape.height, geometry.draws.size());
        if (v.recorded >= 4 * maxTargets)
            throw std::logic_error("Present before recording more views");
        auto& list = open(v);
        const std::span<const render::Instance> instances = packet.instances;
        const auto upload = v.rings[v.cursor].allocate(context, sizeof(frame) + instances.size_bytes());
        std::memcpy(upload.cpu, &frame, sizeof(frame));
        if (!instances.empty())
            std::memcpy(upload.cpu + sizeof(frame), instances.data(), instances.size_bytes());
        // A monitor target never samples its own attachment: it keeps the scene materials.
        const bool monitors = v.monitors && feed.shape.material == UINT32_MAX;
        if (monitors) {
            // Monitors stay black until drawn. Drawing them first avoids this one-time clear.
            constexpr float black[4]{0, 0, 0, 1};
            for (UINT i = 0; i < v.feeds.size(); ++i) {
                auto& source = v.feeds[i];
                if (source.defined || source.shape.material == UINT32_MAX)
                    continue;
                transition(list, *source.color.Get(), SAMPLED, RENDER);
                list.ClearRenderTargetView(v.rtv.cpu(i), black, 0, nullptr);
                transition(list, *source.color.Get(), RENDER, SAMPLED);
                source.defined = true;
            }
        }
        auto& image = *feed.color.Get();
        const auto color = v.rtv.cpu(id), z = v.dsv.cpu(id);
        transition(list, image, SAMPLED, RENDER);
        viewport(list, feed.shape.width, feed.shape.height);
        list.OMSetRenderTargets(1, &color, FALSE, &z);
        list.ClearRenderTargetView(color, &lighting.clear.x, 0, nullptr);
        list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        feed.defined = true;
        const auto& active = monitors ? v.monitor : heap;
        ID3D12DescriptorHeap* heaps[] = {active.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(pipeline.root.Get());
        list.SetGraphicsRootConstantBufferView(FRAME, upload.gpu);
        list.SetGraphicsRootShaderResourceView(INSTANCES, upload.gpu + sizeof(frame));
        geometry.bind(list);
        const auto pass = [&](const auto& ids, const auto& states) {
            geometry.draw(list, active, ids, DRAW, MATERIAL,
                          [&](unsigned, unsigned, unsigned side) { return Binding{states[side].Get()}; });
        };
        pass(packet.opaque, pipeline.opaque);
        pass(packet.transparent, pipeline.transparent);
        transition(list, image, RENDER, SAMPLED);
        v.rendered[id] = 1;
        ++v.recorded;
    }

    void present(const Hud& hud, glm::vec4 clear) {
        using namespace d3d12;
        requireUsable();
        // Validation failures record nothing, so the caller can correct the input and retry.
        validateLighting({.clear = clear});
        auto& v = ensureViews();
        detail::checkHud(hud.quads(), v.hud.modes(), v.rendered, v.hud.formats(), geometry.sourceFormats());
        // Past this point a failure can leave partial commands or work without a fence value.
        try {
            auto& list = open(v);
            const auto index = display.acquire();
            auto& target = display.surface(index);
            const auto color = rtvs.cpu(index);
            transition(list, target, PRESENT, RENDER);
            list.ClearRenderTargetView(color, &clear.x, 0, nullptr);
            v.hud.draw(context, list, v.rings[v.cursor], color, width, height, hud.quads(), hud.glyphSheet());
            transition(list, target, RENDER, PRESENT);
            v.open = false;
            v.slots[v.cursor].serial = context.submit(list);
            const DisplayStats stats{v.recorded, hud.size(), hud.batches()};
            v.recorded = 0; // renderTo() checks the cap before open() starts the next list.
            v.cursor = (v.cursor + 1) % v.slots.size();
            display.present(context, vsync);
            context.diagnostics();
            v.stats = stats;
            rendered = true;
        } catch (...) {
            maps.fail();
            throw;
        }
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
TextureStats Device::textureStats() const {
    return impl_->geometry.textureStats();
}
unsigned Device::compiling() const noexcept {
    return 0; // Pipelines are compiled before the constructor returns.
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
    const auto charge = d3d12::measureMaps(*impl_->context.gpu.Get(), plan, 0, impl_->geometry.compression);
    budget.replace(charge, [&](auto spare) {
        return impl_->geometry.replacePlanned(impl_->context, impl_->originals, plan, 0, std::move(spare));
    });
}
void Device::render(const render::FramePacket<>& packet, const Lighting& lighting) {
    impl_->submit(packet, lighting);
}
void Device::setTargets(std::span<const RenderTarget> targets) {
    impl_->setTargets(targets);
}
void Device::renderTo(unsigned target, const render::FramePacket<>& packet, const Lighting& lighting) {
    impl_->renderTo(target, packet, lighting);
}
void Device::present(const Hud& hud, glm::vec4 clear) {
    impl_->present(hud, clear);
}
DisplayStats Device::displayStats() const {
    return impl_->views ? impl_->views->stats : DisplayStats{};
}
void Device::capture(const std::filesystem::path& path) const {
    d3d12::capture(impl_->context, impl_->display, impl_->rendered, path);
}
// Every Direct3D 12 adapter reads BC7.
render::CompressionSupport compressionSupport(const Config& config) {
    return {.bc = true, .forceUncompressed = config.forceUncompressedTextures};
}
} // namespace engine::gpu
