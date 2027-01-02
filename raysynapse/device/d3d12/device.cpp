#include "../device.hpp"
#include "../passes/forward-device.hpp"
#include "../passes/stream.hpp"
#include "draws.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "overlay.hpp"
#include "pipeline.hpp"
#include "slot.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <stdexcept>

namespace raysynapse::gpu {
namespace fw = passes::forward;
namespace {
using namespace d3d12;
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
    const std::array samplers{sampler(0, D3D12_FILTER_ANISOTROPIC, D3D12_TEXTURE_ADDRESS_MODE_WRAP)};
    return signature(gpu, params, samplers);
}
} // namespace

// D3D12 backend of gpu::Device. See passes/forward-device.hpp for its interface. All views of a frame are recorded into
// one list, which is submitted with the window.
struct ForwardAdapter {
    using Gpu = EffectContext;
    using Recorder = SceneRecorder<>;
    static constexpr bool together = true, late = false;
    static constexpr auto numbering = cull::ROOT_ID; // An indirect draw first sets the object index.
    struct Feed {
        Resource color, depth;
        RenderTarget shape;
        rhi::Image identity{};
        bool defined = false; // Drawn, or cleared to black for a view that samples it.
    };
    struct Turn { // One frame in flight.
        Slot slot;
        UploadRing ring;
        std::array<fw::Lease, 4 * maxTargets> leases;
        unsigned views = 0; // Completed views in its list.
    };

    Context context;
    Display display;
    Descriptors rtvs, dsv, heap;
    Resource depth;
    Geometry geometry;
    std::vector<render::MaterialMaps> bound;
    const bool editable; // Config::materialMaps.
    detail::MapBudget<Bindings, FRAME_COUNT> maps;
    detail::SkinUpload skin;
    ComPtr<ID3D12RootSignature> root;
    std::array<d3d12::Pipeline, 4> programs; // One-sided and two-sided, then both with blending.
    ComPtr<ID3D12CommandSignature> counted; // Sets the number of a draw, then draws.
    std::filesystem::path shaderDirectory;
    std::array<Turn, FRAME_COUNT> turns;
    size_t cursor = 0;
    bool opened = false;       // The list of this turn is recording.
    std::optional<UINT> shown; // The swap chain image that it renders to.
    std::optional<detail::SkinUpload::Revision> staged;
    unsigned width = 0, height = 0;
    bool vsync = true;
    std::vector<Feed> feeds;
    Descriptors feedColor, feedDepth, monitors;

    ForwardAdapter(render::Scene& scene, const Config& config)
        : context({.validate = config.debug, .validateShaders = config.debugShaders, .mark = config.markPasses, .software = config.softwareAdapter, .follow = config.trackMemory,
                   .preference = config.preferLowPower ? DXGI_GPU_PREFERENCE_MINIMUM_POWER : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                   .reservedMiB = config.reservedMiB}),
          editable(config.materialMaps), skin(scene), shaderDirectory(config.shaderDirectory), vsync(config.vsync) {
        checkExtent(config.width, config.height);
        createPrograms();
        if (config.gpuCulling)
            createCounted();
        bound = render::bindMaterials(scene);
        geometry.compression.forceUncompressed = config.forceUncompressedTextures;
        geometry.upload(context, heap, scene, bound);
        rtvs.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, FRAME_COUNT);
        dsv.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        display.create(context, static_cast<HWND>(config.window), config.width, config.height);
    }
    void createPrograms() {
        root = forwardSignature(*context.gpu.Get());
        const Shader vs(shaderDirectory / "forward-vs.dxil"), ps(shaderDirectory / "forward-ps.dxil");
        for (size_t side = 0; side < 2; ++side) {
            auto desc = graphics(root.Get(), vs, ps.code(), side != 0);
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = OUTPUT_FORMAT;
            programs[side] = build(context, desc);
            desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            auto& target = desc.BlendState.RenderTarget[0];
            target.BlendEnable = TRUE;
            target.SrcBlend = D3D12_BLEND_SRC_ALPHA;
            target.DestBlend = target.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            programs[2 + side] = build(context, desc);
        }
    }

    void createCounted() {
        std::array<D3D12_INDIRECT_ARGUMENT_DESC, 2> arguments{};
        arguments[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
        arguments[0].Constant = {DRAW, 0, 1};
        arguments[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        const D3D12_COMMAND_SIGNATURE_DESC command{sizeof(cull::RootIndexed), UINT(arguments.size()), arguments.data(), 0};
        d3d12::check(context.gpu->CreateCommandSignature(&command, root.Get(), IID_PPV_ARGS(&counted)), "Create culled draw signature");
    }

    [[nodiscard]] EffectContext effects() { return EffectContext(context, shaderDirectory); }
    [[nodiscard]] static cull::Limits cullLimits() { return {}; } // The D3D12 dispatch limits are the same on every device.
    [[nodiscard]] static std::uint64_t number(const EffectContext::Buffer& buffer) { return id(buffer.resource.Get()); }
    [[nodiscard]] static std::uint64_t id(const void* native) { return reinterpret_cast<std::uintptr_t>(native); }

    [[nodiscard]] std::string adapterName() const { return context.name; }
    [[nodiscard]] TextureStats textureStats() const {
        auto stats = geometry.textureStats();
        stats.anisotropy = context.anisotropy;
        return stats;
    }
    [[nodiscard]] unsigned compiling() const noexcept { return 0; } // Pipelines are compiled before the constructor returns.
    [[nodiscard]] rhi::Extent size() const { return {width, height}; }
    [[nodiscard]] bool mapped() const { return editable; }
    [[nodiscard]] auto formats() const { return geometry.formats(); }
    [[nodiscard]] size_t materialCount() const { return geometry.materialOffset.size(); }
    [[nodiscard]] static unsigned limit() { return D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION; }
    [[nodiscard]] std::optional<std::uint64_t> free() const {
        const auto local = context.localMemory();
        return local ? std::optional<std::uint64_t>(local->free()) : std::nullopt;
    }
    [[nodiscard]] unsigned firstSkinned() const { return skin.firstDraw(); }
    [[nodiscard]] fw::Mesh mesh() const {
        return {geometry.draws, geometry.instanceRuns, {id(geometry.vertices.Get()), geometry.vbv.SizeInBytes},
                {id(geometry.indices.Get()), geometry.ibv.SizeInBytes}, id(root.Get())};
    }
    [[nodiscard]] const Descriptors& tables(bool monitored) const {
        const auto* const edited = maps.active();
        return monitored ? monitors : edited ? edited->heap : heap;
    }
    [[nodiscard]] fw::Material<Recorder> material(bool blended, unsigned slot, bool monitored) const {
        const bool twoSided = geometry.twoSided.at(slot);
        auto* const program = programs[2 * blended + twoSided].Get();
        const auto table = tables(monitored).gpu(geometry.materialOffset.at(slot));
        return {twoSided, id(program), table.ptr, {{program}, {table}}};
    }
    [[nodiscard]] static EffectContext::Source picture(const EffectContext&, const Feed& feed) { return {feed.color, DXGI_FORMAT_R8G8B8A8_UNORM}; }
    [[nodiscard]] EffectContext::Source texture(const EffectContext&, unsigned index) const { return {geometry.textures.at(index)}; }

    // After a failure, slot serials may no longer cover the work that uses their memory.
    void check() const {
        if (maps.failed())
            throw std::logic_error("Recreate the device after a failed submission");
    }
    void finish() noexcept {
        try {
            display.end(context);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
        }
    }
    bool resize(unsigned w, unsigned h, const glm::vec4& hint) {
        if (w == width && h == height)
            return false;
        checkExtent(w, h);
        auto next = depthImage(w, h, L"View depth"); // Allocated before the display changes, so a refused size leaves both images in use.
        const D3D12_CLEAR_VALUE preferred{OUTPUT_FORMAT, {{hint.x, hint.y, hint.z, hint.w}}};
        display.resize(context, rtvs, w, h, &preferred); // Waits for frames that read the old depth.
        depth = std::move(next);
        context.gpu->CreateDepthStencilView(depth.Get(), nullptr, dsv.cpu(0));
        width = w;
        height = h;
        context.diagnostics();
        return true;
    }
    [[nodiscard]] Resource depthImage(unsigned w, unsigned h, std::wstring_view label) const {
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DEPTH_FORMAT;
        clear.DepthStencil = {1, 0};
        return context.create(imageDesc(w, h, DEPTH_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                              D3D12_HEAP_TYPE_DEFAULT, label, &clear);
    }
    void changeMaps(std::span<const MaterialMap> changed) {
        if (changed.empty())
            return maps.reset();
        const detail::MapSet plan(bound.size(), changed);
        const auto charge = measureMaps(*context.gpu.Get(), plan, 0, geometry.compression);
        maps.replace(charge, free(), [&](auto spare) { return geometry.replacePlanned(context, bound, plan, 0, std::move(spare)); });
    }

    // Contents stay undefined until a view, which clears before any draw or sample.
    [[nodiscard]] Feed feed(const RenderTarget& shape) const {
        const auto& hint = shape.clearHint;
        const D3D12_CLEAR_VALUE preferred{OUTPUT_FORMAT, {{hint.x, hint.y, hint.z, hint.w}}};
        return {context.create(imageDesc(shape.width, shape.height, DXGI_FORMAT_R8G8B8A8_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                               SAMPLED, D3D12_HEAP_TYPE_DEFAULT, L"Display target", &preferred),
                depthImage(shape.width, shape.height, L"Display target depth"), shape};
    }
    void replace(std::vector<Feed> next, bool monitored) {
        auto& gpu = *context.gpu.Get();
        Descriptors rtv, newDsv, monitor;
        if (const auto n = UINT(next.size())) {
            rtv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, n);
            newDsv.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, n);
            const D3D12_RENDER_TARGET_VIEW_DESC target{.Format = OUTPUT_FORMAT, .ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D};
            for (UINT i = 0; i < n; ++i) {
                gpu.CreateRenderTargetView(next[i].color.Get(), &target, rtv.cpu(i));
                gpu.CreateDepthStencilView(next[i].depth.Get(), nullptr, newDsv.cpu(i));
            }
        }
        // Monitor table: the same layout as the scene heap with feeds as albedo.
        if (monitored) {
            const auto& offsets = geometry.materialOffset;
            monitor.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, offsets.back() + 3);
            const auto albedo = feedView(true);
            for (UINT m = 0; m < offsets.size(); ++m)
                for (UINT j = 0; j < 3; ++j) {
                    const auto slot = monitor.cpu(offsets[m] + j);
                    const auto feed = std::ranges::find(next, m, [](const Feed& each) { return each.shape.material; });
                    if (j == 0 && feed != next.end())
                        gpu.CreateShaderResourceView(feed->color.Get(), &albedo, slot);
                    else
                        gpu.CreateShaderResourceView(geometry.textures.at(bound[m][j]).Get(), nullptr, slot);
                }
        }
        // A configuration change, like resize: retire every frame that can read the old set.
        context.drain();
        feeds = std::move(next);
        feedColor = std::move(rtv);
        feedDepth = std::move(newDsv);
        monitors = std::move(monitor);
        context.diagnostics();
    }

    [[nodiscard]] List& commands() { return *turns[cursor].slot.list.Get(); }
    bool turn(EffectContext& effects, bool) {
        auto& [slot, ring, all, views] = turns[cursor];
        if (opened && views)
            return true; // The views of a frame share its list.
        if (opened) // Left by a view that failed.
            abandon();
        context.wait(slot.serial);
        const auto completed = context.finished(slot.serial) ? slot.serial : 0;
        for (auto& view : leases())
            fw::retire(view, completed);
        views = 0;
        ring.reset();
        effects.begin(UINT(cursor));
        return true;
    }
    void open(EffectContext& effects, const detail::SkinUpload::Ranges& changes = {}) {
        if (opened)
            return;
        auto& slot = turns[cursor].slot;
        slot.stageVertices(context, skin, changes);
        if (!slot.allocator) {
            auto next = context.allocator();
            slot.list = context.commandList(*next.Get());
            slot.allocator = std::move(next);
        } else {
            d3d12::check(slot.allocator->Reset(), "Reset display allocator");
            d3d12::check(slot.list->Reset(slot.allocator.Get(), nullptr), "Reset display commands");
        }
        effects.open();
        opened = true;
        // All views in this list read the first recorded tail.
        if (slot.updateVertices(*slot.list.Get(), geometry, changes))
            staged = skin.recorded();
    }
    [[nodiscard]] fw::Upload<EffectContext> write(EffectContext& effects, const fw::View& view) {
        const passes::stream::Frame batch(skin, view.instances, geometry.draws.size(), geometry.vbv.SizeInBytes, view.instances.size_bytes(), opened);
        open(effects, batch.skin);
        const auto place = turns[cursor].ring.allocate(context, sizeof(view.uniforms) + batch.instances.size_bytes());
        std::memcpy(place.cpu, &view.uniforms, sizeof(view.uniforms));
        if (!batch.instances.empty())
            std::memcpy(place.cpu + sizeof(view.uniforms), batch.instances.data(), batch.instances.size_bytes());
        const auto object = id(place.buffer), bytes = place.buffer->GetDesc().Width, rows = place.offset + sizeof(view.uniforms);
        frame = place.gpu;
        return {{object, bytes, place.offset}, {object, bytes, rows}, {place.buffer, DXGI_FORMAT_UNKNOWN, rows}};
    }
    [[nodiscard]] EffectContext::Recorder recorder(EffectContext& effects, render::ProfileName) { return {commands(), effects}; }

    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE window() {
        shown = display.acquire();
        transition(commands(), display.surface(*shown), PRESENT, RENDER);
        return rtvs.cpu(*shown);
    }
    [[nodiscard]] EffectContext::Target canvas(const glm::vec4& clear) { return {.view = window(), .background = &clear}; }
    // Monitors stay black until drawn. Drawing them first avoids this one-time clear.
    void blacken() {
        constexpr float black[4]{0, 0, 0, 1};
        for (UINT i = 0; i < feeds.size(); ++i) {
            auto& source = feeds[i];
            if (source.defined || source.shape.material == UINT32_MAX)
                continue;
            transition(commands(), *source.color.Get(), SAMPLED, RENDER);
            commands().ClearRenderTargetView(feedColor.cpu(i), black, 0, nullptr);
            transition(commands(), *source.color.Get(), RENDER, SAMPLED);
        }
    }
    template<class Record>
    void pass(Feed* feed, const fw::View& view, const EffectContext::Buffer* arguments, Record record) {
        auto& list = commands();
        if (view.monitors)
            blacken();
        const auto index = feed ? UINT(feed - feeds.data()) : 0;
        if (feed)
            transition(list, *feed->color.Get(), SAMPLED, RENDER);
        const auto color = feed ? feedColor.cpu(index) : window(), z = feed ? feedDepth.cpu(index) : dsv.cpu(0);
        viewport(list, view.extent.width, view.extent.height);
        list.OMSetRenderTargets(1, &color, FALSE, &z);
        list.ClearRenderTargetView(color, &view.clear.x, 0, nullptr);
        list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        ID3D12DescriptorHeap* heaps[] = {tables(view.monitors).get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(root.Get());
        list.SetGraphicsRootConstantBufferView(FRAME, frame);
        list.SetGraphicsRootShaderResourceView(INSTANCES, frame + sizeof(view.uniforms));
        geometry.bind(list);
        DrawSources sources{.object = DRAW, .materials = MATERIAL, .slot = geometry.NUMBERS, .triangles = geometry.ibv, .numbers = geometry.numbersView, .named = true};
        if (arguments)
            sources.tested = {counted.Get(), arguments->resource.Get(), sizeof(cull::RootIndexed)};
        Carried nothing;
        SceneRecorder to(list, sources, nothing);
        record(to);
        if (feed)
            transition(list, *feed->color.Get(), RENDER, SAMPLED);
        for (auto& source : feeds) // Deferred to here, because a list without a completed view is never submitted.
            source.defined |= &source == feed || (view.monitors && source.shape.material != UINT32_MAX);
        ++turns[cursor].views;
    }

    [[nodiscard]] fw::Lease& lease() { return turns[cursor].leases.at(turns[cursor].views); }
    [[nodiscard]] std::span<fw::Lease> leases() { return std::span(turns[cursor].leases).first(turns[cursor].views); }
    template<class Accepted>
    bool send(bool, Accepted accepted) {
        auto& serial = turns[cursor].slot.serial;
        // Past this point a failure can leave work without a fence value.
        try {
            transition(commands(), display.surface(*std::exchange(shown, {})), RENDER, PRESENT);
            if (maps.pending())
                serial = context.submit(*maps.active()->batch->list.Get());
            serial = context.submit(commands());
            opened = false;
            accepted(serial);
            if (editable)
                maps.submitted(cursor);
        } catch (...) {
            maps.fail();
            throw;
        }
        if (staged)
            skin.committed(*std::exchange(staged, {}));
        cursor = (cursor + 1) % turns.size();
        display.present(context, vsync);
        context.diagnostics();
        return true;
    }
    // The views of this frame cannot be recovered once a HUD has started to draw after them.
    void failed() noexcept {
        if (shown && turns[cursor].views)
            maps.fail();
        else if (opened && !turns[cursor].views)
            abandon();
    }
    // The list has not been submitted. Release it, because an open list keeps its allocator from being reset and can
    // reference a swap chain image, which has to be released before a resize.
    void abandon() noexcept {
        auto& slot = turns[cursor].slot;
        slot.list.Reset();
        slot.allocator.Reset();
        opened = false, shown.reset(), staged.reset();
    }

  private:
    GpuAddress frame = 0; // Constants of this view, followed by the instances.
};
} // namespace raysynapse::gpu

#include "../passes/forward-calls.hpp"

namespace raysynapse::gpu {
void Device::capture(const std::filesystem::path& path) const {
    impl_->adapter.check();
    d3d12::capture(impl_->adapter.context, impl_->adapter.display, impl_->canCapture(), path);
}
// BC7 support is mandatory at the required feature level 12_0.
render::CompressionSupport compressionSupport(const Config& config) {
    return {.bc = true, .forceUncompressed = config.forceUncompressedTextures};
}
} // namespace raysynapse::gpu
