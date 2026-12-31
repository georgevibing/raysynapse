#include "../device.hpp"
#include "../passes/forward-draw.hpp"
#include "../passes/hud.hpp"
#include "../passes/submission.hpp"
#include "slot.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include "overlay.hpp"
#include "effects.hpp"
#include "../passes/cull.hpp"
#include "../passes/stream.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <stdexcept>

namespace engine::gpu {
namespace fw = passes::forward;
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
    struct Culling { // Config::gpuCulling only.
        d3d12::EffectContext effects;
        passes::CullPass<d3d12::EffectContext> pass;
        d3d12::ComPtr<ID3D12CommandSignature> draws; // Sets the number of a draw, then draws.
        Culling(d3d12::Context& context, const Config& config, const render::Scene& scene, ID3D12RootSignature& root)
            : effects(context, config.shaderDirectory) {
            pass.create(effects, scene, cull::ROOT_ID, true);
            std::array<D3D12_INDIRECT_ARGUMENT_DESC, 2> arguments{};
            arguments[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
            arguments[0].Constant = {d3d12::DRAW, 0, 1};
            arguments[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
            const D3D12_COMMAND_SIGNATURE_DESC command{sizeof(cull::RootIndexed), UINT(arguments.size()), arguments.data(), 0};
            d3d12::check(context.gpu->CreateCommandSignature(&command, &root, IID_PPV_ARGS(&draws)), "Create culled draw signature");
        }
        [[nodiscard]] ID3D12Resource* arguments() const { return pass.arguments()->resource.Get(); }
    };
    std::optional<Culling> culling;
    std::array<d3d12::Slot, d3d12::FRAME_COUNT> slots;
    unsigned width = 0, height = 0;
    size_t cursor = 0;
    fw::Display forward;
    std::array<fw::Lease, d3d12::FRAME_COUNT> flights;
    glm::vec4 offscreenClear{};
    bool vsync = true;
    std::filesystem::path shaderDirectory;
    std::vector<render::MaterialMaps> bound;

    // Optional multi-view display. Absent until setTargets or present.
    struct Feed {
        d3d12::Resource color, depth;
        RenderTarget shape;
        rhi::Image identity{};
        bool defined = false; // Drawn, or cleared to black for a view that samples it.
    };
    struct Views {
        d3d12::EffectContext effects; // Of the HUD.
        passes::output::HudPass<d3d12::EffectContext> hud;
        std::array<d3d12::Slot, d3d12::FRAME_COUNT> slots;
        std::array<d3d12::UploadRing, d3d12::FRAME_COUNT> rings;
        std::vector<Feed> feeds;
        d3d12::Descriptors rtv, dsv, monitor;
        std::array<std::array<fw::Lease, 4 * maxTargets>, d3d12::FRAME_COUNT> flights;
        std::optional<detail::SkinUpload::Revision> stagedSkin;
        unsigned recordings = 0;
        bool open = false;
        size_t cursor = 0;
        Views(d3d12::Context& context, const std::filesystem::path& shaders) : effects(context, shaders) { hud.create(effects, 1); }
    };
    std::unique_ptr<Views> views;

    Impl(render::Scene& scene, const Config& config) : context({.validate = config.debug, .validateShaders = config.debugShaders, .mark = config.markPasses, .software = config.softwareAdapter, .follow = config.trackMemory,
                   .preference = config.preferLowPower ? DXGI_GPU_PREFERENCE_MINIMUM_POWER : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE}),
          skin(scene) {
        d3d12::checkExtent(config.width, config.height);
        vsync = config.vsync;
        shaderDirectory = config.shaderDirectory;
        pipeline.create(context, config.shaderDirectory);
        if (config.gpuCulling) {
            culling.emplace(context, config, scene, *pipeline.root.Get());
            forward.bindArguments(reinterpret_cast<uintptr_t>(culling->arguments()), culling->pass.argumentBytes(), sizeof(cull::RootIndexed));
        }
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
        requireUsable();
        validateLighting({.clear = hint});
        if (w == width && h == height)
            return;
        const D3D12_CLEAR_VALUE preferred{d3d12::OUTPUT_FORMAT, {{hint.x, hint.y, hint.z, hint.w}}};
        display.resize(context, rtvs, w, h, &preferred);
        offscreenClear = hint;
        forward.resized();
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

    [[nodiscard]] fw::Commands commands() const {
        if (!culling)
            return {};
        return {reinterpret_cast<uintptr_t>(culling->arguments()), culling->pass.selected().commands.size()};
    }

    auto prepare(fw::View& view, const d3d12::Descriptors& active) {
        const auto id = [](const auto& native) { return reinterpret_cast<std::uintptr_t>(native.Get()); };
        const fw::Mesh mesh{geometry.draws, geometry.instanceRuns, {id(geometry.vertices), geometry.vbv.SizeInBytes},
                            {id(geometry.indices), geometry.ibv.SizeInBytes}, id(pipeline.root)};
        return fw::Batch(view, mesh, culling ? &culling->pass.selected() : nullptr, [this, &active, id](bool blended, unsigned material) {
            const bool side = geometry.twoSided.at(material) != 0;
            const auto& states = blended ? pipeline.transparent : pipeline.opaque;
            return fw::Material{side, id(states[side]), active.gpu(geometry.materialOffset.at(material)).ptr};
        });
    }

    static void bind(auto& batch, fw::Lease& lease, ID3D12Resource& buffer, UINT64 offset) {
        const auto object = reinterpret_cast<std::uintptr_t>(&buffer);
        const auto bytes = buffer.GetDesc().Width;
        batch.bind(lease, {object, bytes, offset}, {object, bytes, offset + sizeof(Uniforms)});
    }

    // Both output paths share a root layout. Each view consumes the upload
    // owned by its native flight slot.
    void draw(fw::View& view, auto& batch, d3d12::List& list, const d3d12::Descriptors& active,
              D3D12_GPU_VIRTUAL_ADDRESS base, D3D12_CPU_DESCRIPTOR_HANDLE color, D3D12_CPU_DESCRIPTOR_HANDLE z) {
        d3d12::viewport(list, view.extent.width, view.extent.height);
        list.OMSetRenderTargets(1, &color, FALSE, &z);
        list.ClearRenderTargetView(color, &view.clear.x, 0, nullptr);
        list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        ID3D12DescriptorHeap* heaps[] = {active.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(pipeline.root.Get());
        list.SetGraphicsRootConstantBufferView(d3d12::FRAME, base);
        list.SetGraphicsRootShaderResourceView(d3d12::INSTANCES, base + sizeof(view.uniforms));
        geometry.bind(list);
        unsigned previous = UINT32_MAX;
        batch.record([&] { return commands(); }, [&](const rhi::GraphicsBinding& state) {
            const auto program = state.pipeline.handle.id.slot;
            if (previous != program) {
                const auto& states = program < 2 ? pipeline.opaque : pipeline.transparent;
                list.SetPipelineState(states[program % 2].Get());
                previous = program;
            }
            list.SetGraphicsRootDescriptorTable(d3d12::MATERIAL, {state.material.object});
        }, [&](rhi::Indexed call) {
            list.SetGraphicsRoot32BitConstant(d3d12::DRAW, call.firstInstance, 0);
            list.DrawIndexedInstanced(call.indexCount, call.instanceCount, call.firstIndex, 0, call.firstInstance);
        }, [&](const rhi::Indirect& run) {
            list.ExecuteIndirect(culling->draws.Get(), run.count, culling->arguments(), run.arguments.range.offset, nullptr, 0);
        });
    }

    // Slot::begin and the display ring allocate exactly the requested instance
    // span (plus uniforms). Reuse the first skin upload for all views on a list.
    auto uploads(std::span<const render::Instance> values, std::size_t draws, bool skipSkin = false) const {
        return passes::stream::Frame(skin, values, draws, geometry.vbv.SizeInBytes, values.size_bytes(), skipSkin);
    }

    void submit(const render::FramePacket<>& packet, const Lighting& lighting) {
        requireUsable();
        if (views && views->open)
            throw std::logic_error("Present the recorded views before rendering to the window");
        auto view = forward.window(packet, lighting, {width, height}, geometry.draws.size(), culling.has_value());
        view.cull([&] { return commands(); },
                  [&] { return culling->pass.prepare(geometry.draws, view.opaque, skin.firstDraw(), geometry.instanceRuns); },
                  [&] { return culling->pass.survivors(view.uniforms.viewProjection, view.instances, view.opaque); });
        auto& slot = slots[cursor];
        const auto* current = maps.active();
        const auto& active = current ? current->heap : heap;
        const bool culled = view.indirect();
        auto work = prepare(view, active);
        const auto batch = uploads(view.instances, geometry.draws.size());
        auto& flight = flights[cursor];
        context.wait(slot.serial);
        fw::retire(flight, context.finished(slot.serial) ? slot.serial : 0);
        slot.stageVertices(context, skin, batch.skin);
        auto& list = slot.begin(context, view.uniforms, batch.instances);
        try {
            bind(work, flight, *slot.upload.Get(), 0);
            const auto base = slot.upload->GetGPUVirtualAddress();
            slot.updateVertices(list, geometry, batch.skin);
            view.dispatch([&] { return commands(); }, [&] {
                auto& effects = culling->effects;
                effects.begin(UINT(cursor)), effects.open();
                d3d12::EffectContext::Recorder recorder(list, effects);
                culling->pass.record(effects, recorder, view.uniforms.viewProjection,
                                     {slot.upload, DXGI_FORMAT_UNKNOWN, sizeof(view.uniforms)}, view.instances.size());
            });
            const auto index = display.acquire();
            auto& target = display.surface(index);
            d3d12::transition(list, target, d3d12::PRESENT, d3d12::RENDER);
            draw(view, work, list, active, base, rtvs.cpu(index), dsv.cpu(0));
            d3d12::transition(list, target, d3d12::RENDER, d3d12::PRESENT);
        } catch (...) {
            // Nothing from this list has reached the queue. An open list
            // prevents its allocator from being reset on the next attempt.
            slot.list.Reset();
            slot.allocator.Reset();
            (void)flight.abandon();
            throw;
        }
        try {
            fw::Submission submission(flight);
            if (maps.pending()) {
                slot.serial = context.submit(*current->batch->list.Get());
            }
            slot.serial = context.submit(list);
            submission.accepted(slot.serial);
            if (culled)
                passes::submitted(slot.serial, culling->effects, culling->pass);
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
        forward.rendered();
    }

    Views& ensureViews() {
        if (!originals.empty())
            throw std::logic_error("Display targets require Config::materialMaps = false");
        if (!views)
            views = std::make_unique<Views>(context, shaderDirectory);
        return *views;
    }

    // One command list per displayed frame. Its slot fence is waited here only.
    d3d12::List& open(Views& v, const detail::SkinUpload::Ranges& changes) {
        auto& slot = v.slots[v.cursor];
        if (v.open)
            return *slot.list.Get();
        context.wait(slot.serial);
        const auto completed = context.finished(slot.serial) ? slot.serial : 0;
        for (auto& flight : v.flights[v.cursor])
            fw::retire(flight, completed);
        v.effects.begin(UINT(v.cursor));
        slot.stageVertices(context, skin, changes);
        if (!slot.allocator) {
            auto next = context.allocator();
            slot.list = context.commandList(*next.Get());
            slot.allocator = std::move(next);
        } else {
            d3d12::check(slot.allocator->Reset(), "Reset display allocator");
            d3d12::check(slot.list->Reset(slot.allocator.Get(), nullptr), "Reset display commands");
        }
        v.recordings = 0;
        v.rings[v.cursor].reset();
        v.effects.open();
        v.open = true;
        // All views in this list read the first recorded tail.
        if (slot.updateVertices(*slot.list.Get(), geometry, changes))
            v.stagedSkin = skin.recorded();
        return *slot.list.Get();
    }

    void release(Views& v) {
        v.feeds.clear();
        v.monitor = {};
        v.hud.forget();
    }

    void setTargets(std::span<const RenderTarget> list) {
        using namespace d3d12;
        requireUsable();
        const auto replacement = forward.targets(list, geometry.materialOffset.size(),
                                                 D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION, !originals.empty());
        if (views && views->open)
            throw std::logic_error("Present the recorded views before changing targets");
        if (!replacement.changed)
            return;
        if (list.empty()) {
            if (views && !views->feeds.empty()) {
                context.drain();
                release(*views);
            }
            forward.install(replacement);
            return;
        }
        auto& v = ensureViews();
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
            next[i].identity = replacement.images[i];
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
        if (replacement.monitors) {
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
        v.hud.forget();
        forward.install(replacement);
        context.diagnostics();
    }

    void renderTo(unsigned id, const render::FramePacket<>& packet, const Lighting& lighting) {
        using namespace d3d12;
        requireUsable();
        if (!views || id >= views->feeds.size())
            throw std::invalid_argument("Render target out of range");
        auto& v = *views;
        auto& feed = v.feeds[id];
        auto view = forward.target(id, feed.identity, packet, lighting, geometry.draws.size());
        const auto& active = view.monitors ? v.monitor : heap;
        auto work = prepare(view, active);
        const auto batch = uploads(view.instances, geometry.draws.size(), v.open);
        auto& list = open(v, batch.skin);
        const auto upload = v.rings[v.cursor].allocate(context, sizeof(view.uniforms) + batch.instances.size_bytes());
        bind(work, v.flights[v.cursor].at(v.recordings), *upload.buffer, upload.offset);
        std::memcpy(upload.cpu, &view.uniforms, sizeof(view.uniforms));
        if (!batch.instances.empty())
            std::memcpy(upload.cpu + sizeof(view.uniforms), batch.instances.data(), batch.instances.size_bytes());
        if (view.monitors) {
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
        transition(list, image, SAMPLED, RENDER);
        draw(view, work, list, active, upload.gpu, v.rtv.cpu(id), v.dsv.cpu(id));
        ++v.recordings;
        feed.defined = true;
        transition(list, image, RENDER, SAMPLED);
        forward.recorded(view);
    }

    void present(const Hud& hud, glm::vec4 clear) {
        using namespace d3d12;
        requireUsable();
        // Validation failures record nothing, so the caller can correct the input and retry.
        validateLighting({.clear = clear});
        auto& v = ensureViews();
        detail::checkHud(hud.quads(), geometry.formats(), forward.drawn());
        // Past this point a failure can leave partial commands or work without a fence value.
        try {
            auto& list = open(v, uploads({}, 0, v.open).skin);
            v.hud.prepare(v.effects, 0, hud, {width, height}, false, 0, geometry.formats(), [&](std::uint32_t key) -> EffectContext::Source {
                if (key & HudQuad::feed)
                    return {v.feeds.at(key & ~HudQuad::feed).color, DXGI_FORMAT_R8G8B8A8_UNORM};
                return {geometry.textures.at(key)};
            });
            const auto index = display.acquire();
            auto& target = display.surface(index);
            transition(list, target, PRESENT, RENDER);
            EffectContext::Recorder recorder(list, v.effects);
            v.hud.record(v.effects, recorder, {.view = rtvs.cpu(index), .background = &clear});
            transition(list, target, RENDER, PRESENT);
            v.open = false;
            const auto imports = std::span(v.flights[v.cursor]).first(v.recordings);
            fw::Submission submission(imports);
            v.slots[v.cursor].serial = context.submit(list);
            submission.accepted(v.slots[v.cursor].serial);
            passes::submitted(v.slots[v.cursor].serial, v.effects, v.hud);
            if (v.stagedSkin) {
                skin.committed(*v.stagedSkin);
                v.stagedSkin.reset();
            }
            const auto stats = forward.submitted(hud);
            v.cursor = (v.cursor + 1) % v.slots.size();
            display.present(context, vsync);
            context.diagnostics();
            forward.presented(stats);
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
    return impl_->forward.stats();
}
void Device::capture(const std::filesystem::path& path) const {
    impl_->requireUsable();
    d3d12::capture(impl_->context, impl_->display, impl_->forward.canCapture(), path);
}
// Every Direct3D 12 adapter reads BC7.
render::CompressionSupport compressionSupport(const Config& config) {
    return {.bc = true, .forceUncompressed = config.forceUncompressedTextures};
}
} // namespace engine::gpu
