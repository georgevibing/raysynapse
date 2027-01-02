#include "../passes/reflection.hpp"
#include "../passes/submission.hpp"
#include <iostream>
#include "../transport.hpp"
#include "../passes/stream.hpp"
#include "../passes/deform.hpp"
#include "../passes/effect-plan.hpp"
#include "../passes/effect-set.hpp"
#include "../passes/capture-steps.hpp"
#include "../passes/page-steps.hpp"
#include "../passes/material.hpp"
#include "../passes/temporal.hpp"
#include "../passes/view-constants.hpp"
#include "../passes/view-images.hpp"
#include "../passes/view-plan.hpp"
#include "../passes/frame-steps.hpp"
#include "../passes/picture-steps.hpp"
#include "../passes/scene-steps.hpp"
#include "../passes/world-steps.hpp"
#include "../passes/scene-table.hpp"
#include "../passes/sky.hpp"
#include "../passes/upscale-bridge.hpp"
#include "../passes/resolve.hpp"
#include "../passes/output.hpp"
#include "../passes/frame-order.hpp"
#include "../../materials/sky.hpp"
#include "../../render/atmosphere.hpp"
#include <cstring>
#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE
#include "adaptive-resolve.hpp"
#endif
#include "draws.hpp"
#include "pipeline.hpp"
#include "scene-programs.hpp"
#include "scene-traits.hpp"
#include "rays.hpp"
#include "diffuse.hpp"
#include "slot.hpp"
#include "overlay.hpp"
#include "open-sky.hpp"
#include "reflections.hpp"
#include "targets.hpp"
#include "upscale-part.hpp"
#include "upscale/transport-owner.hpp"
#include "../passes/falling.hpp"
#include "ray-shadows.hpp"
#include "page-view.hpp"
#include "scene-view.hpp"
#include "lobes.hpp"
#include "material-table.hpp"
#include "pictures.hpp"
#include "terrain-layers.hpp"
#include "timing.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <optional>
#include <unordered_map>

namespace raysynapse::gpu {
void passes::warn(const char* message) {
    std::clog << message << '\n';
}

namespace mx = passes::mixed;
namespace fo = passes::frame;
namespace tx = passes::transparency;
namespace mr = passes::material;
namespace po = passes::output;
namespace d3d12 {
namespace {
struct PipelineVendors final : VendorSession {
    upscale::vendor::TransportOwner owner;
    mutable std::array<UINT64, 2> vendorPeaks{};

    PipelineVendors(const VendorUpscaling& config, bool started) : owner(config, started) {}
    static std::unique_ptr<VendorSession> start(const VendorUpscaling& config, bool prepare, bool started) {
        if (prepare && (!config.nvidiaRuntime.empty() || !config.amdRuntime.empty()))
            return std::make_unique<PipelineVendors>(config, started);
        upscale::vendor::TransportOwner::validate(config);
        return {};
    }
    void bind(ID3D12Device& device) override { owner.bind(device); }
    void attach(IDXGISwapChain3*& chain) override { owner.attach(chain); }
    void presented() override { owner.presented(); }
    void stop() noexcept override { owner.stop(); }
    upscale::vendor::TransportOwner& transport() override { return owner; }
    void memory(render::MemoryReport& report) const override {
        const auto add = [](UINT64 a, UINT64 b) { return b > UINT64_MAX - a ? UINT64_MAX : a + b; };
        for (unsigned index = 0; index < 2; ++index) {
            const bool nvidia = index == 0;
            if (!owner.requested(nvidia)) continue;
            const auto bytes = owner.bytes(nvidia);
            const bool live = nvidia ? owner.dlss() != nullptr : owner.amd() != nullptr;
            if (!bytes && !live) continue;
            vendorPeaks[index] = std::max(vendorPeaks[index], bytes);
            report.uses.push_back({std::string(nvidia ? "DLSS vendor history" : "AMD vendor history") +
                                   (bytes ? "" : " (not known)"), render::MemoryKind::texture,
                                   bytes, vendorPeaks[index], 1});
            report.bytes = add(report.bytes, bytes);
            report.peak = add(report.peak, vendorPeaks[index]);
        }
        std::ranges::stable_sort(report.uses, std::ranges::greater{}, &render::MemoryUse::bytes);
    }
};

constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto DRAWING = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr auto PRESENTING = D3D12_RESOURCE_STATE_PRESENT;
enum Root : UINT {
    FRAME,
    DRAW,
    INSTANCES,
    MATERIAL,
    SUN,
    HIERARCHY,
    VERTICES,
    INDICES,
    OFFSETS,
    MAPS,
    LOCALS,
    ATLAS,
    PAGE_TABLE,
    DEPTH_PAGES,
    ATMOSPHERE
};
enum Target : UINT { NORMALS, FLUX, HDR, MOTION, HISTORY0, HISTORY1, COUNT };
constexpr UINT POST_INPUTS = COUNT;
constexpr UINT RESERVED = POST_INPUTS + 6;
// TargetView stores the view-sized images in the same order, starting at HDR.
static_assert(UINT(MOTION) - UINT(HDR) == UINT(TargetView::MOTION) &&
              UINT(HISTORY0) - UINT(HDR) == UINT(TargetView::HISTORY0) &&
              UINT(HISTORY1) - UINT(HDR) == UINT(TargetView::HISTORY1));

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
// One query set per command slot. Slot::begin waits on the previous use before
// recording again, even if the host skipped reading one or more warmup frames.
struct StudioTimestamps {
    enum Stamp : UINT { FRAME_START, LIGHT_START, SCENE_START, RESOLVE_START, FRAME_END, SHADE_START, SHADE_END, STAMP_COUNT };
    using Ticks = std::array<UINT64, STAMP_COUNT>;
    ComPtr<ID3D12QueryHeap> queries;
    Resource readback;

    void create(Context& context) {
        const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, STAMP_COUNT, 0};
        check(context.gpu->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries)), "Create studio timestamps");
        readback = context.buffer(sizeof(Ticks), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                                  L"Studio timestamp readback");
    }

    void mark(List& list, Stamp stamp) const {
        if (!queries)
            return;
        list.EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, stamp);
        if (stamp == SCENE_START) // Without shade passes their interval is empty.
            for (const auto none : {SHADE_START, SHADE_END})
                list.EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, none);
        if (stamp == FRAME_END)
            list.ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, STAMP_COUNT, readback.Get(),
                                  0);
    }

    BenchmarkSample read(Context& context, UINT64 serial) const {
        if (!queries || !serial)
            throw std::logic_error("Enable benchmarking and render a frame before reading timestamps");
        context.wait(serial);
        context.diagnostics();
        Ticks ticks{};
        const Mapping mapped(*readback.Get(), {0, sizeof(ticks)});
        std::memcpy(ticks.data(), mapped.data(), sizeof(ticks));
        if (!context.frequency || !std::ranges::is_sorted(ticks.begin(), ticks.begin() + SHADE_START) || ticks[SHADE_START] > ticks[SHADE_END] || ticks[FRAME_START] == ticks[FRAME_END])
            throw std::runtime_error("Invalid studio graphics queue timestamps");
        const auto ms = [&](Stamp from, Stamp to) {
            return static_cast<double>(ticks[to] - ticks[from]) * 1000.0 /
                   static_cast<double>(context.frequency);
        };
        return {.lightMs = ms(LIGHT_START, SCENE_START),
                .sceneMs = ms(SCENE_START, RESOLVE_START),
                .resolveMs = ms(RESOLVE_START, FRAME_END),
                .gpuMs = ms(FRAME_START, FRAME_END),
                .videoBytes = context.allocated(),
                .shadeMs = ms(SHADE_START, SHADE_END)};
    }
};
#endif

// Root signature of the scene programs and the indices of its optional parameters. Zero when absent.
struct SceneRoot {
    ComPtr<ID3D12RootSignature> mesh;
    UINT fogVolume = 0;      // Fog volume, or a header marked off.
    UINT reflectTable = 0;   // Followed by mirror motion or the distance behind a surface.
    UINT occlusionField = 0; // Ambient occlusion.
    UINT clusterRoot = 0;    // Quality::virtualGeometry: draw list, pool and hierarchy for the vertex programs.
    UINT pictures = 0;       // Quality::hostPictures.

    // Registers are declared in passes/scene-table.hpp. Those of material maps, rays and clusters are specific to D3D12.
    // With Quality::lobes each material table also holds the lobe maps, t0-t8 in space 2, because the scene colour table
    // (t10 on) is unbounded.
    void create(ID3D12Device& gpu, const passes::scene::SceneTable& scene, bool lobes, bool clusters, bool hostPictures, UINT anisotropy) {
        using passes::scene::Reads;
        const auto slot = [](Reads reads) -> const rhi::Slot& { return passes::scene::row(reads).slot; };
        std::array<D3D12_DESCRIPTOR_RANGE, passes::scene::rows.size()> ranges;
        const auto image = [&](Reads reads, UINT count = 1) {
            auto& range = ranges[std::size_t(reads)] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, count, slot(reads).place, slot(reads).space, 0};
            return table(range);
        };
        const std::array materialRanges{
            D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 1, 0, 0},
            D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT(std::tuple_size_v<render::LobeMaps>), 0, 2, 3}};
        const D3D12_DESCRIPTOR_RANGE maps{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, slot(Reads::sceneColour).place, 0, 0};
        const D3D12_DESCRIPTOR_RANGE painted{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, PictureSet::VIEWS, 0, 4, 0};
        const bool lit = scene.has(Reads::lightSet), pages = scene.has(Reads::shadowTable), hazy = scene.has(Reads::atmosphereAtlas);

        std::vector<D3D12_ROOT_PARAMETER> made(hazy ? ATMOSPHERE + 1 : pages ? DEPTH_PAGES + 1 : lit ? ATLAS + 1 : MAPS + 1);
        made[FRAME] = descriptor(slot(Reads::frame));
        made[DRAW].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        made[DRAW].Constants = {1, 0, 3}; // The Draw block of mesh.slang.
        made[INSTANCES] = descriptor(slot(Reads::instances));
        made[MATERIAL] = table(materialRanges[0]);
        made[MATERIAL].DescriptorTable.NumDescriptorRanges = lobes ? 2 : 1;
        static_assert(passes::scene::row(Reads::radianceMap).slot.place == passes::scene::row(Reads::normalDepth).slot.place + 1);
        made[SUN] = image(Reads::normalDepth, 2); // Followed by the radiance map.
        for (UINT i = 0; i < 4; ++i)
            made[HIERARCHY + i] = descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 6 + i);
        made[MAPS] = table(maps); // All material maps for rays, the scene colour, or terrain layers.
        if (made.size() > LOCALS)
            made[LOCALS] = descriptor(slot(Reads::lightSet)), made[ATLAS] = image(Reads::irradianceAtlas);
        if (made.size() > PAGE_TABLE) // The atmosphere layout includes the page parameters even without pages.
            made[PAGE_TABLE] = descriptor(slot(Reads::shadowTable)), made[DEPTH_PAGES] = image(Reads::shadowAtlas);
        if (made.size() > ATMOSPHERE)
            made[ATMOSPHERE] = image(Reads::atmosphereAtlas);

        const auto add = [&](D3D12_ROOT_PARAMETER parameter) {
            made.push_back(parameter);
            return UINT(made.size() - 1);
        };
        if (lit && !hazy) // Not read by the ray-traced camera.
            fogVolume = add(descriptor(slot(Reads::fogVolume)));
        if (scene.has(Reads::reflectionImage)) // One result for all raster materials. Use the environment as an inert binding when off.
            reflectTable = add(image(Reads::reflectionImage)), add(image(Reads::reflectedMotion));
        if (scene.has(Reads::occlusionField))
            occlusionField = add(descriptor(slot(Reads::occlusionField)));
        if (clusters) {
            clusterRoot = UINT(made.size());
            for (UINT i = 0; i < 3; ++i)
                add(descriptor(rhi::Slot{.number = i, .access = rhi::BindingAccess::storageRead, .place = i, .space = 3}));
        }
        if (hostPictures) { // For the pixel programs of host shaders.
            pictures = add(table(painted));
            made.back().ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        std::vector<D3D12_STATIC_SAMPLER_DESC> samplers;
        scene.each([&](const auto& row) {
            if (row.slot.access == rhi::BindingAccess::sampler)
                samplers.push_back(sampler(row.slot, rhi::Filter::anisotropic, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, anisotropy));
        });
        mesh = signature(gpu, made, samplers);
    }
};

struct TransportStates : SceneRoot, ScenePrograms {
    // Null with a field, which supplies its own resolve. Shared between rasters with the same sample count.
    std::shared_ptr<passes::resolve::ResolvePass<EffectContext>> post;
    bool detailed = false; // The resolve keeps a finer detail history.

    void create(EffectContext& shared, Context& ctx, const std::filesystem::path& dir, bool trace, const Quality& quality,
                bool hasThin = false, bool withClusters = false, bool marks = false) {
        const bool physical = quality.photometric, pages = quality.shadowPages != 0,
                   sky = quality.atmosphere != nullptr;
        const UINT samples = quality.sceneSamples;
        // The scene colour always has a root parameter in this signature: MAPS.
        SceneRoot::create(*ctx.gpu.Get(), passes::scene::cameraTable(quality, {.rays = trace}), quality.lobes, withClusters, !quality.hostPictures.empty(), ctx.anisotropy);
        // The available shader files determine whether the short and the light-point variants exist.
        ScenePrograms::create(ctx, dir, mesh,
                              {.quality = quality,
                               .traits = sceneTraits,
                               .depth = pages && !quality.directionalRefinement, .traced = trace, .rays = quality.rayShadows && ctx.raytracing, .thin = hasThin, .clusters = withClusters, .marks = marks});
        if (!quality.field.enabled()) {
            detailed = quality.temporalScale != TemporalScale::off || (physical && quality.upscale);
            post = std::make_shared<passes::resolve::ResolvePass<EffectContext>>();
            post->create(shared, po::viewSlots,
                         {.light = sky        ? "atmosphere-"
                                   : physical ? "physical-"
                                              : "",
                          .samples = samples, .openSky = quality.openSky, .atmosphere = sky, .temporal = detailed},
                         quality.outputPass, hasThin && detailed);
        }
    }
};
} // namespace
} // namespace d3d12

namespace d3d12 {
// Owns the device context. As the first base it is constructed before the effects and destroyed after them.
struct Card {
    Context context;
    explicit Card(const Context::Choice& choice) : context(choice) {}
};
} // namespace d3d12

struct Pipeline::Impl : d3d12::Card, passes::EffectSet<d3d12::EffectContext> {
    d3d12::Display display;
    d3d12::Descriptors rtvs, dsv, heap;
    d3d12::Geometry geometry;
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
    // Raw scenes can supply signed alpha even though imported colours are normalized.
    bool solidPageInputs = false;
#endif
    struct MapSets {
        std::vector<render::MaterialMaps> originals;
        bool hidden = false;
        detail::MapBudget<d3d12::Bindings, d3d12::FRAME_COUNT> budget;
    };
    std::unique_ptr<MapSets> sets;
    d3d12::PictureSet pictures; // Quality::hostPictures.
    // The terrain_layers host shader reads each material's layers through the MAPS table.
    d3d12::TerrainLayerSet terrainLayers;
    int terrainHost = -1;
    struct WindowImages {
        d3d12::Resource depth;
        std::array<d3d12::Resource, d3d12::COUNT - d3d12::HDR> color;
        UINT64 stockColorBytes = 0;
    };
    // Keep the display, scene and flight slots common. Each prepared profile
    // has a disjoint descriptor range, even when it shares some images.
    struct Raster {
        RasterProfile profile;
        d3d12::TransportStates states;
        struct Deferred {
            Quality quality;
            bool thin;
        };
        std::optional<Deferred> deferred; // Optional upscaling spare: compile only on its first selection.
        WindowImages window;
        std::array<d3d12::Resource, d3d12::HDR> light;
        d3d12::Resource lightDepth;
        UINT srv = 0, rtv = d3d12::FRAME_COUNT, dsv = 0;
    };
    ViewProfile profile;
    d3d12::TemporalPair temporal;
    // A view without a history binds this pair to the reconstruction root. The stock path reads neither.
    d3d12::TemporalPair noDetail;
    passes::view::HistoryWait historyWait; // Of the window. Each render target has its own.
    passes::view::MirrorWait mirrorWait;
    UINT64 submittedBytes = 0;
    bool submittedFiner = false;
    Raster primary;
    std::unique_ptr<Raster> alternate;
    Raster* raster = &primary;
    std::array<d3d12::Slot, d3d12::FRAME_COUNT> slots;
    d3d12::PassTimer timing;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    std::array<d3d12::StudioTimestamps, d3d12::FRAME_COUNT> timestamps;
    // Targets use independent command slots. A dedicated query heap cannot
    // overwrite a direct draw's pending readback. In probe mode only, wait on
    // each view before reusing this heap and collect the whole composition.
    d3d12::StudioTimestamps targetTimer;
    BenchmarkSample targetSum{}, lastComposition{};
    UINT64 lastTargetSerial = 0;

    void measureTarget(UINT64 serial, bool composite) {
        if (!targetTimer.queries)
            return;
        const auto view = targetTimer.read(context, serial);
        if (composite) {
            targetSum.resolveMs += view.gpuMs; // Final clear, display quads and HUD.
        } else {
            targetSum.lightMs += view.lightMs;
            targetSum.sceneMs += view.sceneMs;
            targetSum.resolveMs += view.resolveMs;
        }
        targetSum.gpuMs += view.gpuMs;
        targetSum.videoBytes = std::max(targetSum.videoBytes, view.videoBytes);
    }
#endif
    d3d12::Resource environment, atmosphere;
    bool canPoint = false; // Quality::diffuseGrid or ambientOcclusion.
    LightPointState lastPoints;
    bool canTouch = false; // Quality::contactShadows.
    mx::Sequence cameraOrder;
    bool lastContact = false;
    unsigned lastContactLamps = 0;
    bool lastOutlined = false;
    d3d12::RayShadowPass rayShadows; // Quality::rayShadows, on devices with DXR 1.1.
    RayShadowState lastRays;
    d3d12::Descriptors apart; // RTVs for the two images of the scattering pass.
    // Quality::virtualGeometry: the cluster store, the reason for a fallback and the clusters of the current view.
    std::optional<clusters::Store> clusterStore;
    std::string clusterReason;
    clusters::Current standing;
    d3d12::ComPtr<ID3D12CommandSignature> gatheredDraws; // Indirect draws of clusters and of the occlusion test.
    std::string cullingReason;
    std::vector<unsigned> own, stand;
    passes::DrawOrder drawOrder;
    ScatterMode lastScatter = ScatterMode::none;
    uint64_t lastDiffuseTail = 0;
    uint64_t lightPrefix = 0; // Point offset on a pipeline without a diffuse grid.
    const d3d12::Resource& localData() const { return lightBuffer.buffer().resource; }
    // Grows the light buffer to the largest view so far.
    void reserveLight(uint64_t bytes) {
        if (lightBuffer.reserve(shared(), bytes)) // Descriptor tables of these passes reference the old buffer.
            lightPoints.unbind(), contacts.unbind(), occlusion.unbind(), fog.unbind(), falling.unbind(), volumes.unbind(), diffuse.unbind();
    }
    detail::PointDepthCoverage depthCoverage;
    bool probeLight = false;
    bool depthHolds(const d3d12::TransportStates& states, std::span<const unsigned> draws, const detail::Holes& cut,
                    const detail::LobeRoute& route, bool offscreen) {
        using Status = detail::PointDepthSupport;
        // Without sampleCutouts every stock draw has a depth program.
        const bool masked = states.has(rhi::Look::cutSamples);
        const auto asked = !states.routes && !masked ? draws.first(0) : draws;
        return depthCoverage.complete(offscreen, thin.active, asked, scene, route, seeing, cut, [&](const render::Material& m, bool holes) {
            const bool program = m.shader < 0 || states.has(rhi::Look::depth, {m.shader});
            return program && !(holes && masked) ? Status::ready : Status::missing;
        });
    }
    bool submissionFailed = false;
    // Copy of the opaque scene for transmissive surfaces (Quality::lobes) and the shaders in `seeing`, and the lobe
    // program.
    std::unique_ptr<d3d12::SceneColour> colour;
    std::vector<uint8_t> seeing; // Host shaders that call behind, by Quality::shaders index, or empty.
    std::vector<uint8_t> lobedHosts; // Those staged with LOBES, or empty.
    int lobeProgram = -1;
    detail::ThinDraws thin;
    d3d12::Resource widths, splitIndices;
    D3D12_INDEX_BUFFER_VIEW splitView{};
    D3D12_VERTEX_BUFFER_VIEW widthView{};
    tx::Lists late;
    detail::ReceiverDraws receivers; // Receivers of the reflection pass.
    d3d12::Resource shadowDepth;
    d3d12::Resource shadowStill; // Depth of static casters, with Quality::movingShadows. Rests in COPY_SOURCE.
    UINT pageCapacity = 0;
    std::array<d3d12::Resource, d3d12::FRAME_COUNT> shadowUpload;
    bool reverse = false;
    bool hasEnvironment = false;
    UINT firstMaterial = d3d12::RESERVED;
    const render::Scene& scene;
    detail::SkinUpload skin;
    std::unique_ptr<d3d12::Rays> rays;
    d3d12::DiffusePass diffuse{bounce};
    // Optional, created by the first nonempty setHud, render target set or present. A window frame and a present keep quads
    // of their own, since each has frames in flight of its own.
    Hud hud; // For window frames. A present supplies its own.
    void ensureHud() {
        if (!hudPass.ready())
            hudPass.create(shared(), 2);
    }
    [[nodiscard]] d3d12::EffectContext::Source hudSource(std::uint32_t key) const {
        if (key & HudQuad::feed)
            return {views->targets.at(key & ~HudQuad::feed).images[d3d12::TargetView::COLOR], DXGI_FORMAT_R8G8B8A8_UNORM};
        return {geometry.textures.at(key)};
    }
    // Optional offscreen views, created by the first configureTargets or presentTargets.
    std::unique_ptr<d3d12::TargetSet> views;
    std::vector<render::MaterialMaps> bound; // Scene textures per material. Empty with live maps.
    d3d12::MaterialTable materialTable; // Views of these textures for new render targets.
    bool bent = false;
    passes::deform::Frame posing;
    std::filesystem::path shaderDirectory;
    std::string airName; // Shader name prefix for an open sky or weather. Empty without either.
    std::optional<d3d12::EffectContext> effectContext; // Context of the effects that all graphics APIs share.
    d3d12::EffectContext& shared() { return effectContext ? *effectContext : effectContext.emplace(context, shaderDirectory); }
    d3d12::Descriptors linearView; // RTV of the linear picture.
#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE
    d3d12::AdaptiveResolve adaptive;
#endif
    // Quality::ambientOcclusion: the camera depth is typeless so the pass can read it.
    bool occlusionQueried = false; // Whether the hardware ray program has been looked up.
    bool readableDepth = false;
    // Quality::fogTile: volumetric fog. Every photometric program without atmosphere reads what the
    // fog and the open sky put into `air`, or a header that says off.
    d3d12::EffectContext::Buffer noClouds; // Zero-filled cloud input for bounce light without clouds.
    detail::VolumeFrame smoke; // Volumes of the view being recorded.
    UINT skyMaps = 0; // First sky descriptor in the heap of each view.
    d3d12::OpenSkyPass openSky; // Quality::openSky.
    passes::weather::Falling<d3d12::EffectContext> falling; // Quality::weather.
    // A view owns its result across frames. Each camera program samples the same descriptor.
    d3d12::ReflectionPass reflect;
    d3d12::ReflectionView windowReflection; // Empty while the profile has no reflections.
    // Slot 0 is the window, followed by the render targets.
    d3d12::ReflectionView& reflectionView(unsigned slot) { return slot ? views->targets.at(slot - 1).reflection : windowReflection; }
    bool mirrors = false, temporalMirror = false;
    bool upscalePrepared = false; // Optional history allocations may be refused without losing the frame.
    passes::temporal::SampleSwitch sampleSwitch;
    struct UpscaleView {
        std::unique_ptr<d3d12::UpscalePart> part;
        passes::temporal::UpscalePolicy policy;
        UpscaleReason lastVendorError = UpscaleReason::none;
        std::string lastVendorDetail;
        unsigned lastVendorProvider = 0;
        d3d12::Resource inputColor, inputReflection;
        ID3D12Resource* reflectionHistory = nullptr; // Borrowed from part; descriptors change only after viewFence.
        passes::temporal::Sample sample;
        glm::vec2 clipPlanes{};
    };
    std::shared_ptr<const d3d12::UpscaleShared> upscaleShared;
    std::vector<UpscaleView> upscales; // The window, then the render targets.
    UINT reflectBase = 0;
    Output request;
    OutputState state;
    bool hdrActive = false;
    glm::vec4 clearHint{};
    D3D12_CLEAR_VALUE displayHint(bool hdr) const {
        using namespace d3d12;
        const auto color = hdr ? po::clearColor(clearHint, request.paperWhite / detail::scRgbWhite) : glm::vec4(0, 0, 0, 1);
        return {hdr ? HDR_FORMAT : OUTPUT_FORMAT, {{color.r, color.g, color.b, color.a}}};
    }
    unsigned checks = 0;
    bool vsync = true;
    unsigned width = 0, height = 0, write = 0;
    size_t cursor = 0;
    bool rendered = false;
    std::vector<uint8_t> moving; // Host shaders with materialVertex, by Quality::shaders index.

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    [[nodiscard]] size_t latestSlot() const {
        if (!rendered)
            throw std::logic_error("Render a frame before waiting for a benchmark result");
        return (cursor + slots.size() - 1) % slots.size();
    }
#endif

    Impl(render::Scene& scene, const Config& config, Quality& quality)
        : Card({.validate = config.debug, .validateShaders = config.debugShaders, .mark = config.markPasses, .software = config.softwareAdapter, .follow = config.trackMemory,
                   .preference = config.preferLowPower ? DXGI_GPU_PREFERENCE_MINIMUM_POWER : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, .reservedMiB = config.reservedMiB,
                   .vendorUpscaling = &config.vendorUpscaling, .prepareVendors = quality.upscale.has_value(),
                   .startVendors = d3d12::PipelineVendors::start}),
          scene(scene), skin(scene) {
        using namespace d3d12;
        context.anisotropy = quality.anisotropy;
        context.spare = [this] {
            const auto known = card();
            return known ? std::optional(known->spare()) : std::nullopt;
        };
        detail::checkSkinSource(scene, quality.skinning, quality.computeBend);
        moving = detail::movingShaders(config.shaderDirectory, quality, sceneTraits.layerVertices);
        seeing = detail::seeingShaders(config.shaderDirectory, quality);
        lobedHosts = detail::lobedShaders(config.shaderDirectory, quality);
        detail::checkPicturesRead(config.shaderDirectory, quality);
        checkExtent(config.width, config.height);
        shaderDirectory = config.shaderDirectory;
        airName = passes::programs::Names::air(quality);
        vsync = config.vsync;
        const bool trace = passes::rays::transport(quality.tracing, !context.raytracing     ? "Required DXR 1.1 unavailable"
                                                                         : scene.draws.empty() ? "Ray transport requires a populated triangle scene"
                                                                                               : nullptr);
        detail::resolveShadowFallback(quality, trace);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        if (quality.benchmark)
            for (auto& timer : timestamps)
                timer.create(context);
#endif
        reverse = quality.reversedDepth;
        upscalePrepared = quality.photometric && quality.upscale.has_value();
        profile = {quality.temporalScale, quality.temporalHistory, quality.screenReflections};
        primary.profile = {quality.sceneSamples, quality.shadowResolution};
        detail::checkBaked(scene, quality.bakedLight);
        const auto filled = [&](auto data, std::wstring_view label) {
            auto made = context.buffer(data.size_bytes(), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, label);
            const Mapping mapped(*made.Get());
            std::memcpy(mapped.data(), data.data(), data.size_bytes());
            return made;
        };
        const bool hasThin = thin.create(scene, quality, [&](auto stream) {
            widths = filled(stream, L"Thin geometry");
            widthView = {widths->GetGPUVirtualAddress(), UINT(stream.size_bytes()), sizeof(render::ThinFeature)};
        }, [&](auto split) {
            splitIndices = filled(split, L"Thin camera indices");
            splitView = {splitIndices->GetGPUVirtualAddress(), UINT(split.size_bytes()), DXGI_FORMAT_R32_UINT};
        });
        const auto plan = passes::effects::plan(quality, {.traces = trace, .seeing = !seeing.empty(),
                                                          .rayShadows = !trace && context.raytracing, .upscales = upscalePrepared,
                                                          .clusters = detail::geometryObstacle(quality, scene, config.shaderDirectory, sceneTraits),
                                                          .hiding = detail::cullingObstacle(quality, scene, config.shaderDirectory)});
        readableDepth = plan.depthFirst || plan.depthAfter;
        clusterReason = plan.noClusters ? plan.noClusters : "", cullingReason = plan.noHiding ? plan.noHiding : "";
        if (plan.picks) {
            clusterStore.emplace(std::uint64_t(quality.virtualGeometry) << 20, clusters::ENTRIES);
            picks.open({.paced = false}, po::viewSlots); // Not paced, because a second round costs little here.
            picks.add(shared(), false);
        }
        if (plan.hiding)
            hiding.add(shared(), po::viewSlots, false);
        if (plan.farthest) {
            gatheredDraws = d3d12::indirect(*context.gpu.Get(), D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED, sizeof(D3D12_DRAW_INDEXED_ARGUMENTS));
            farthest.add(shared(), po::viewSlots, 1, false);
            if (plan.draws(4))
                farthest.add(shared(), po::viewSlots, 4, false);
        }
        primary.states.create(shared(), context, config.shaderDirectory, trace, quality, hasThin, clusterStore.has_value(), quality.outlineSamples != 0);
        if (quality.field.enabled())
            field = std::make_unique<passes::field::Simulation<EffectContext>>(shared(), quality.field);
        if (quality.photometric)
            ++firstMaterial;
        if (quality.shadowPages) {
            ++firstMaterial;
            // Keep the alternate profile's depth views clear of a later upgrade.
            pageCapacity = quality.sunCache ? (std::max)(quality.shadowPages, render::shadows::TILE_COUNT) : quality.shadowPages;
        }
        if (plan.sceneCopy) {
            colour = std::make_unique<d3d12::SceneColour>();
            colour->srv = firstMaterial;
            colour->seeing = !seeing.empty();
            firstMaterial += d3d12::SceneColour::VIEWS;
        }
        if (quality.screenReflections) {
            reflectBase = firstMaterial;
            firstMaterial += 2;
            mirrors = !quality.reflectionPlanes.empty() &&
                      quality.reflectionTechnique == ReflectionTechnique::automatic;
            temporalMirror = mirrors && plan.history;
            reflect.create(shared(), {quality.sceneSamples, temporalMirror, quality.weather});
        }
        if (quality.sky) {
            skyMaps = firstMaterial;
            firstMaterial += d3d12::EffectContext::MAPS;
        }
        if (quality.openSky)
            openSky.srv = firstMaterial++;
        for (size_t i = 0; i < quality.shaders.size(); ++i)
            if (quality.shaders[i] == terrainLayersShader) {
                terrainHost = int(i);
                terrainLayers.base = firstMaterial;
                firstMaterial += TerrainLayerSet::DESCRIPTORS;
            }
        if (!quality.hostPictures.empty()) {
            pictures.create(shared(), quality.hostPictures);
            pictures.base = firstMaterial;
            firstMaterial += PictureSet::VIEWS;
        }
        if (quality.atmosphere)
            ++firstMaterial;
        if (quality.alternateRaster) {
            alternate = std::make_unique<Raster>();
            alternate->profile = *quality.alternateRaster;
            alternate->srv = firstMaterial;
            alternate->rtv += COUNT;
            // Page slices own slots [2, 2 + pageCapacity).
            alternate->dsv = 2 + pageCapacity;
            firstMaterial += RESERVED;
            if (alternate->profile.sceneSamples == primary.profile.sceneSamples) {
                alternate->states = primary.states;
            } else {
                auto other = quality;
                other.sceneSamples = alternate->profile.sceneSamples;
                other.shadowResolution = alternate->profile.shadowResolution;
                other.alternateRaster.reset();
                if (quality.upscale)
                    alternate->deferred = Raster::Deferred{std::move(other), hasThin};
                else
                    alternate->states.create(shared(), context, config.shaderDirectory, false, other, hasThin, clusterStore.has_value());
            }
        }
        auto bindings = render::bindMaterials(scene);
        const auto lobeMaps = quality.lobes ? render::bindLobeMaps(scene) : std::vector<render::LobeMaps>{};
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
        solidPageInputs = quality.shadowPages && !quality.materialMaps && !quality.skinning && !quality.computeBend &&
                          std::ranges::none_of(scene.textures, [](const auto& map) { return map.format == render::Format::rgba16f; }) &&
                          std::ranges::all_of(scene.vertices, [](const auto& vertex) { return vertex.color.a >= 0; });
#endif
        geometry.compression.forceUncompressed = config.forceUncompressedTextures;
        geometry.upload(context, heap, scene, bindings,
                        {.reserved = firstMaterial, .hitRecords = trace, .bakedLight = quality.bakedLight,
                         .lobed = quality.lobes, .lobes = lobeMaps,
                         .writableVertices = quality.skinning && quality.skinning->output() == render::Skinning::Output::scene});
        if (terrainHost >= 0) {
            terrainLayers.create(shared(), geometry.compression);
            terrainLayers.views(*context.gpu.Get(), shared(), heap);
        }
        if (pictures)
            pictures.views(shared(), heap);
        if (quality.materialMaps) {
            sets = std::make_unique<MapSets>();
            sets->originals = std::move(bindings);
        } else {
            bound = std::move(bindings);
        }
        bent = quality.computeBend;
        if (quality.sky) {
            sky.create(shared(), {primary.states.mesh.Get(), quality.sceneSamples}, *quality.sky);
            shared().show(sky.texels(), heap, skyMaps);
        }
        if (const auto* scattered = quality.atmosphere) {
            atmosphere = uploadAtlas(context, scattered->width, scattered->height, scattered->rgba16f);
            context.gpu->CreateShaderResourceView(atmosphere.Get(), nullptr, heap.cpu(firstMaterial - 1));
        }
        if (quality.photometric) {
            hasEnvironment = quality.environment != nullptr;
            std::vector<uint16_t> stacked;
            const auto atlas = detail::environmentUpload(quality, stacked);
            environment = uploadAtlas(context, atlas.width, atlas.height, atlas.pixels);
            context.gpu->CreateShaderResourceView(environment.Get(), nullptr, heap.cpu(RESERVED));
            if (quality.openSky) {
                const auto* local = quality.probeEnvironment;
                openSky.create(shared(), config.shaderDirectory,
                               alternate ? std::initializer_list<unsigned>{quality.sceneSamples, alternate->profile.sceneSamples}
                                         : std::initializer_list<unsigned>{quality.sceneSamples},
                               local ? materials::ibl::tileSize(local->width, local->height) : detail::skyTile,
                               local ? std::span<const std::uint16_t>(local->rgba16f) : std::span<const std::uint16_t>{}, quality.reversedDepth);
                openSky.views(*context.gpu.Get(), heap);
            }
            if (plan.hosted)
                hosted = std::make_unique<passes::resolve::HostResolve<EffectContext>>(shared(), quality.resolve, quality.sceneSamples);
            const auto lightBytes = quality.diffuseGrid
                                        ? triangleBegin + detail::DiffuseReservation{}.bytes()
                                        : render::lights::MAX_BYTES + (quality.shadowPages ? render::shadows::MAX_BYTES : 0);
            lightBuffer.reserve(shared(), lightBytes);
            lightPrefix = lightBytes;
            probeLight = quality.diffuseGrid;
            canPoint = plan.lightPoints, canTouch = plan.contacts;
            if (quality.rayShadows && !trace && context.raytracing)
                rayShadows.create(context, config.shaderDirectory);
            if (quality.diffuseGrid && plan.history)
                (void)diffuse.prepare(context, shared(), airName, geometry, scene, skin.firstDraw(), DiffuseLight::shared);
        }
        if (quality.computeBend) {
            const auto pose = skin.bindPose();
            bends.create(shared(), pose, pose.size(), {.slots = po::viewSlots});
        }
        if (quality.skinning) {
            if (quality.skinning->vertices()) // A setup that takes actors later may start empty.
                (void)skin.bindPose();
            skins.create(shared(), *quality.skinning, scene, po::viewSlots,
                         {.direct = quality.skinning->output() == render::Skinning::Output::scene,
                          .retained = plan.history});
        }
        const UINT profiles = alternate ? 2 : 1;
        rtvs.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, FRAME_COUNT + profiles * COUNT);
        if (colour) {
            const auto add = [&](UINT samples, bool reflective) {
                sceneCopy.add(shared(), po::viewSlots, samples, reflective, reflective, colour->seeing);
            };
            add(quality.sceneSamples, quality.lobes && quality.screenReflections);
            if (alternate && alternate->profile.sceneSamples != quality.sceneSamples)
                add(alternate->profile.sceneSamples, false);
            colour->picture = colour->prepare(shared(), 1, 1);
            colour->views(context, heap);
            if (quality.lobes)
                lobeProgram = int(quality.shaders.size());
        }
        if (quality.scatterBlur) {
            scatter.create(shared(), po::viewSlots, quality.sceneSamples);
            apart.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2);
        }
        dsv.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 2 * profiles + pageCapacity);
        if (quality.shadowPages)
            allocatePages(quality.shadowPages, quality.pageSize, quality.movingShadows);
        if (trace) {
            rays = std::make_unique<Rays>();
            std::vector<RayPolicy> rules;
            // A live policy can turn any slot into a cutout. Keep candidate tests available.
            for (size_t i = 0; i < scene.draws.size(); ++i)
                rules.push_back({.mask = 3, .opaque = false, .refittable = i >= scene.deform.firstDraw});
            rays->create(context, geometry, rules);
            for (auto& slot : slots)
                slot.acceleration = context.buffer(rays->stagingBytes(), D3D12_RESOURCE_STATE_GENERIC_READ,
                                                   D3D12_HEAP_TYPE_UPLOAD, L"TLAS updates");
        } else {
            lightTargets(primary);
            if (alternate)
                lightTargets(*alternate);
        }
        if (quality.ambientOcclusion)
            occlusion.create(shared(), po::viewSlots, quality.sceneSamples, quality.diffuseGrid, passes::programs::Names::air(quality), true);
        if (quality.volumes)
            volumes.create(shared(), po::viewSlots, quality.volumes, passes::programs::Names::air(quality), quality.shadowPages != 0, quality.sceneSamples);
        clearHint = config.offscreenClear;
        display.create(context, static_cast<HWND>(config.window), config.width, config.height);
        if (primary.states.detailed)
            noDetail = historyPair(16);
        resize(config.width, config.height);
        if (quality.outputPass) {
            mapping.create(shared(), po::viewSlots, quality.openSky ? "open-sky-output-ps" : "output-ps", quality.bloomPyramid);
            mapping.enableHdr(shared());
            linearView.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1);
#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE
            if (!quality.openSky)
                adaptive.create(context, config.shaderDirectory);
#endif
        }
        if (quality.focusBlur)
            focus.create(shared(), po::viewSlots);
        if (quality.outlineSamples) {
            outlines.create(shared(), po::viewSlots, quality.outlineSamples);
        }
        if (quality.debugDraw)
            debugShapes.create(shared(), po::viewSlots);
        if (primary.states.fogVolume) // The root signature declares the fog volume, also for a ray-traced camera.
            air.create(shared());
        if (!airName.empty())
            noClouds = shared().buffer({.bytes = detail::fogSampleOffset, .label = "No clouds", .zeroed = true});
        if (quality.fogTile)
            fog.create(shared(), {primary.states.mesh.Get(), quality.sceneSamples}, po::viewSlots, passes::programs::Names::air(quality),
                       quality.shadowPages != 0, quality.fogTile, quality.fogSlices);
        if (quality.weather) {
            std::vector<d3d12::EffectContext::SceneLayout> scenes{{primary.states.mesh.Get(), quality.sceneSamples}};
            if (alternate && alternate->profile.sceneSamples != quality.sceneSamples)
                scenes.push_back({primary.states.mesh.Get(), alternate->profile.sceneSamples});
            falling.create(shared(), scenes, po::viewSlots, quality.shadowPages != 0);
        }
        state.format = "R8G8B8A8_UNORM sRGB";
    }

    // Decide SDR or HDR for the window and switch the swap chain when it changes.
    void evaluate() {
        static_assert(noexcept(display.probe()), "A display check must never throw out of a frame");
        const auto found = request.hdr == Hdr::off ? detail::DisplayProbe{} : display.probe();
        auto next = po::state(request, found, state, mapping.ready(),
                              {"R16G16B16A16_FLOAT scRGB (linear Rec.709, 1 = 80 nits)", "R8G8B8A8_UNORM sRGB"});
        if (next.hdr != display.hdr()) {
            display.encode(context, rtvs, next.hdr, displayHint(next.hdr));
            rendered = false;
        }
        hdrActive = next.hdr;
        state = std::move(next);
        context.diagnostics();
    }
    // scRGB value of display white, zero in SDR.
    [[nodiscard]] float hdrScale() const { return hdrActive ? request.paperWhite / detail::scRgbWhite : 0.f; }
    void pageView(const d3d12::Descriptors& table, UINT layers) {
        using namespace d3d12;
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R32_FLOAT;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = 1;
        view.Texture2DArray.ArraySize = layers;
        context.gpu->CreateShaderResourceView(shadowDepth.Get(), &view, table.cpu(RESERVED + 1));
    }
    d3d12::Resource pageImage(UINT layers, UINT size, D3D12_RESOURCE_STATES first = d3d12::READ, bool optional = false) {
        using namespace d3d12;
        auto desc = imageDesc(size, size, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        desc.DepthOrArraySize = static_cast<UINT16>(layers);
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DEPTH_FORMAT;
        if (optional)
            return context.tryCreate(desc, first, D3D12_HEAP_TYPE_DEFAULT, L"Shadow pages", &clear);
        return context.create(desc, first, D3D12_HEAP_TYPE_DEFAULT, L"Shadow pages", &clear);
    }
    void pageSlices(UINT layers) {
        using namespace d3d12;
        pageView(heap, layers);
        D3D12_DEPTH_STENCIL_VIEW_DESC slice{};
        slice.Format = DEPTH_FORMAT;
        slice.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
        slice.Texture2DArray.ArraySize = 1;
        for (UINT i = 0; i < layers; ++i) {
            slice.Texture2DArray.FirstArraySlice = i;
            context.gpu->CreateDepthStencilView(shadowDepth.Get(), &slice, dsv.cpu(i + 2));
        }
    }
    void allocatePages(UINT layers, UINT size, bool keepStill) {
        shadowDepth = pageImage(layers, size);
        if (keepStill)
            shadowStill = pageImage(layers, size, D3D12_RESOURCE_STATE_COPY_SOURCE);
        pageSlices(layers);
        for (auto& upload : shadowUpload)
            upload = pageUpload();
    }
    // The new pool exists before the queue is drained, so a failure keeps the old one.
    bool resizePages(UINT layers, UINT size, bool optional) {
        requireUsable();
        auto next = pageImage(layers, size, d3d12::READ, optional);
        if (!next)
            return false;
        d3d12::Resource still;
        if (shadowStill) {
            still = pageImage(layers, size, D3D12_RESOURCE_STATE_COPY_SOURCE, optional);
            if (!still)
                return false;
        }
        context.drain();
        fog.unbind(), falling.unbind(), volumes.unbind(); // Descriptor tables of these passes reference the old pool.
        shadowDepth = std::move(next);
        shadowStill = std::move(still);
        pageSlices(layers);
        if (views)
            for (const auto& target : views->targets)
                pageView(target.heap, layers);
        if (sets && sets->budget.active())
            pageView(sets->budget.active()->heap, layers);
        context.diagnostics();
        return true;
    }
    std::vector<D3D12_RESOURCE_BARRIER> pageBarriers; // Scratch storage for d3d12::PageView.
    d3d12::Resource pageUpload() {
        return context.buffer(pageCapacity * sizeof(detail::PageFrame),
                              D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Shadow updates");
    }
    ~Impl() {
        try {
            display.end(context);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
        }
    }
    void colorViews(const Raster& set, UINT index) {
        auto* image = surface(set, index, nullptr).Get();
        context.gpu->CreateRenderTargetView(image, nullptr, rtvs.cpu(set.rtv + index));
        context.gpu->CreateShaderResourceView(image, nullptr, heap.cpu(set.srv + index));
    }
    void lightTargets(Raster& set) {
        using namespace d3d12;
        const auto size = set.profile.shadowResolution;
        const bool shared = &set != &primary && size == primary.profile.shadowResolution;
        auto list = passes::view::pictures({size, size}, 1); // The sun map uses the same three images.
        for (auto& image : list)
            image.label = "Sun map";
        set.lightDepth = shared ? primary.lightDepth : drawnImage(context, list[passes::view::Picture::depth], {});
        context.gpu->CreateDepthStencilView(set.lightDepth.Get(), nullptr, dsv.cpu(set.dsv + 1));
        for (UINT i = NORMALS; i <= FLUX; ++i) {
            set.light[i] = shared ? primary.light[i] : drawnImage(context, list[i - NORMALS], {});
            colorViews(set, i);
        }
    }
    // A target replaces only the view-sized images. The light map is shared.
    static const d3d12::Resource& surface(const Raster& set, UINT index, d3d12::TargetView* offscreen) {
        if (index < d3d12::HDR)
            return set.light[index];
        return offscreen ? offscreen->images[index - d3d12::HDR] : set.window.color[index - d3d12::HDR];
    }
    void postViews(const Raster& set, const d3d12::Descriptors& table, d3d12::TargetView* offscreen = nullptr) {
        using namespace d3d12;
        if (!offscreen && !set.window.depth)
            return; // A lazy inactive profile has no image descriptors to recreate after a scene edit.
        ID3D12Resource* sharp = nullptr;
        if (!surface(set, HISTORY0, offscreen))
            for (const auto& view : upscales)
                if (view.inputColor.Get() == surface(set, HDR, offscreen).Get() && view.part) {
                    sharp = view.part->result();
                    break;
                }
        for (UINT i = 0; i < 2; ++i) {
            const UINT fields[] = {HDR, MOTION, HISTORY0 + 1 - i};
            for (UINT slot = 0; slot < 3; ++slot) {
                auto* image = slot == 2 && sharp ? sharp : surface(set, fields[slot], offscreen).Get();
                D3D12_SHADER_RESOURCE_VIEW_DESC none{};
                none.Format = HDR_FORMAT; none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; none.Texture2D.MipLevels = 1;
                context.gpu->CreateShaderResourceView(image, image ? nullptr : &none,
                                                      table.cpu(set.srv + POST_INPUTS + 3 * i + slot));
            }
        }
        if (const auto& view = offscreen ? offscreen->reflection : windowReflection; reflectBase && view.trace) {
            context.gpu->CreateShaderResourceView(view.trace.result.resource.Get(), nullptr, table.cpu(reflectBase));
            if (view.motion && view.motion->GetDesc().SampleDesc.Count == 1)
                context.gpu->CreateShaderResourceView(view.motion.Get(), nullptr, table.cpu(reflectBase + 1));
        } else if (reflectBase) {
            // The view profile has no reflections. Never leave a descriptor of a released image.
            D3D12_SHADER_RESOURCE_VIEW_DESC none{};
            none.Format = HDR_FORMAT;
            none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            none.Texture2D.MipLevels = 1;
            for (UINT i = 0; i < 2; ++i)
                context.gpu->CreateShaderResourceView(nullptr, &none, table.cpu(reflectBase + i));
        }
    }
    // Recreate SRVs from resources. Shader-visible heaps cannot be copy sources.
    void reservedViews(const d3d12::Descriptors& table, d3d12::TargetView* offscreen = nullptr) {
        using namespace d3d12;
        for (UINT i = 0; i < COUNT; ++i)
            if (surface(primary, i, offscreen))
                context.gpu->CreateShaderResourceView(surface(primary, i, offscreen).Get(), nullptr, table.cpu(i));
        postViews(primary, table, offscreen);
        if (environment)
            context.gpu->CreateShaderResourceView(environment.Get(), nullptr, table.cpu(RESERVED));
        if (shadowDepth)
            pageView(table, shadowDepth->GetDesc().DepthOrArraySize);
        if (sky.isPanorama())
            shared().show(sky.texels(), table, skyMaps);
        openSky.views(*context.gpu.Get(), table);
        if (atmosphere)
            context.gpu->CreateShaderResourceView(atmosphere.Get(), nullptr, table.cpu(firstMaterial - 1));
        if (colour)
            colour->views(context, table);
        if (terrainLayers)
            terrainLayers.views(*context.gpu.Get(), shared(), table);
        if (pictures)
            pictures.views(shared(), table);
    }
    // The scatter blur of a render target counts towards the shared target budget. Without room the view uses
    // ScatterMode::edge.
    bool scatterFits(UINT slot, UINT w, UINT h) {
        const bool resident = scatter.fits(slot, w, h);
        auto known = resident || !slot ? std::nullopt : card();
        if (known)
            known->drop(scatter.bytes(slot));
        return passes::scatter::fits(slot, resident, {w, h}, primary.profile.sceneSamples,
                                     views ? views->targets.size() : 0, passes::temporal::targetBudget,
                                     [&](unsigned i, bool replacing) {
                                         return views->targets[i].imageBytes + (replacing ? 0 : scatter.bytes(1 + i));
                                     }, known);
    }
    void targetTables(d3d12::TargetView& target, std::span<const UINT> materials) {
        using namespace d3d12;
        const auto albedo = feedView(true);
        // A monitor's own view keeps the scene textures, so it never samples its attachment.
        const bool monitors = target.shape.material == UINT32_MAX;
        for (const auto m : materials)
            for (UINT j = 0; j < geometry.stride; ++j) {
                ID3D12Resource* feed = nullptr;
                if (monitors && j == 0)
                    for (const auto& other : views->targets)
                        if (other.shape.material == m)
                            feed = other.images[TargetView::COLOR].Get();
                const auto image = j < 3 ? bound[m][j] : geometry.lobeMaps.at(m)[j - 3];
                context.gpu->CreateShaderResourceView(feed ? feed : geometry.textures.at(image).Get(),
                                                      feed ? &albedo : nullptr,
                                                      target.heap.cpu(geometry.materialOffset[m] + j));
            }
    }
    SceneStorage edit(const render::SceneEdit& change) {
        using namespace d3d12;
        requireUsable();
        hideWaits.retry();
        historyWait.retry();
        if (views)
            for (auto& target : views->targets)
                target.historyWait.retry();
        picks.retry(farthest);
        (void)detail::SkinUpload{scene}; // The tail must describe the edited scene.
        skins.follows(scene);
        (void)geometry.collect(context);
        const auto vertices = geometry.vbv.SizeInBytes / sizeof(render::Vertex);
        const auto indices = geometry.ibv.SizeInBytes / sizeof(std::uint32_t);
        if (!change.textures.empty())
            materialTable.forget(); // Before the edit, because a failed one can already have replaced an image.
        auto result = geometry.edit(context, heap, scene, change, views ? views->targets.size() : 0);
        if (!change.textures.empty() || !result.materials.empty() || geometry.materialOffset.size() != bound.size())
            materialTable.forget();
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
        // New streams need not obey the original alpha bounds. Avoid a full scan on edits.
        if (!change.vertices.empty() || !change.textures.empty())
            solidPageInputs = false;
#endif
        const auto serial = context.latest();
        if (!change.levelsOnly) {
            diffuse.edited(change, vertices, indices, scene);
            rayShadows.scene.edited(change, vertices, indices, scene);
            skin.rebind();
            skins.edited();
        }
        bound = geometry.maps;
        if (result.heapReplaced) {
            reservedViews(heap);
            if (alternate) {
                for (UINT i = 0; i < COUNT; ++i)
                    if (surface(*alternate, i, nullptr))
                        context.gpu->CreateShaderResourceView(surface(*alternate, i, nullptr).Get(), nullptr,
                                                              heap.cpu(alternate->srv + i));
                postViews(*alternate, heap);
            }
        }
        if (views)
            for (size_t i = 0; i < views->targets.size(); ++i) {
                auto& target = views->targets[i];
                if (result.heapReplaced) {
                    geometry.retired.push_back({serial, {}, std::exchange(target.heap, std::move(result.tables[i])), UINT32_MAX, 0});
                    reservedViews(target.heap, &target);
                }
                targetTables(target, result.materials); // All of them in a new heap.
            }
        if (!change.textures.empty())
            hudPass.forget();
        context.diagnostics();
        UINT64 retiring = geometry.spareImages.held();
        for (const auto& item : geometry.retired)
            retiring += item.bytes;
        return {result.uploaded, geometry.vertexCapacity + geometry.indexCapacity + geometry.bakedCapacity, retiring,
                skins.reserved(),
                result.grew};
    }
    void replaceMaps(std::span<const MaterialMap> maps) {
        if (!sets || sets->budget.failed())
            throw std::logic_error("Material map edits unavailable");
        if (maps.empty()) {
            sets->budget.reset(), sets->hidden = false;
            return;
        }
        const detail::MapSet plan(sets->originals.size(), maps);
        ID3D12QueryHeap* start = nullptr;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        static_assert(d3d12::StudioTimestamps::FRAME_START == 0);
        start = timestamps[cursor].queries.Get();
#endif
        const auto charge = d3d12::measureMaps(*context.gpu.Get(), plan, firstMaterial, geometry.compression);
        sets->budget.replace(charge, localHeadroom(), [&](auto spare) {
            auto next = geometry.replacePlanned(context, sets->originals, plan, firstMaterial,
                                                std::move(spare), start);
            reservedViews(next->heap);
            context.diagnostics();
            return next;
        });
        sets->hidden = false;
    }
    std::optional<UINT64> localHeadroom() const noexcept {
        const auto local = context.localMemory();
        return local ? std::optional(local->free()) : std::nullopt;
    }
    // GPU memory with the optional parts of all views, also those that are created on first use. Empty if the driver does not
    // report it.
    std::optional<passes::view::Card> card() {
        const auto local = context.localMemory();
        if (!local)
            return {};
        passes::view::Card all{.budget = local->budget, .used = local->used};
        for (unsigned slot = 0; slot != 1 + (views ? views->targets.size() : 0); ++slot) {
            const auto& pair = stockDetail(slot);
            all.promised += pair.plan.charge;
            all.histories += pair.plan.charge + pair.allocationBytes;
            all.optional += reflectionView(slot).mirrorBytes + (slot ? scatter.bytes(slot) : 0) + upscaleBytes(slot);
        }
        all.optional += all.histories + rayShadows.scene.bytes() + (volumes.ready() ? volumes.bytes() : 0);
        return all;
    }
    UINT64 upscaleBytes(unsigned slot) const {
        return slot < upscales.size() && upscales[slot].part ? upscales[slot].part->bytes() : 0;
    }
    // For a plan that replaces all images of the render targets.
    void dropTargets(std::optional<passes::view::Card>& known) const {
        if (known && views)
            for (const auto& target : views->targets) {
                const auto pair = target.temporal.plan.charge + target.temporal.allocationBytes, parts = pair + target.reflection.mirrorBytes;
                known->leaving += target.imageBytes - parts;
                known->drop(parts, pair);
            }
    }
    // Largest buffer of a finer history. A view of it has at most 2^27 elements of 8 bytes.
    UINT64 historyLimit() const {
        return (std::min)(context.largestBuffer, UINT64(8) << D3D12_REQ_BUFFER_RESOURCE_TEXEL_COUNT_2_TO_EXP);
    }
    // Requirements of the views. Committed buffers are rounded up to the placement alignment. The larger history needs a
    // known amount of free memory.
    passes::view::Room viewRoom(const std::optional<passes::view::Card>& known) const {
        return {.samples = primary.profile.sceneSamples,
                .reflections = profile.screenReflections,
                .mirrors = mirrors,
                .blends = temporalMirror,
                .finer = profile.temporalScale != TemporalScale::off && primary.states.detailed,
                .history = known ? profile.temporalHistory : TemporalHistory::output,
                .limit = historyLimit(),
                .unit = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT,
                .card = known};
    }
    d3d12::CardSizes cardSizes() const { return d3d12::CardSizes(*context.gpu.Get()); }
    // The history of the window as planned, or the small one, or none when the device refuses both. The view then draws the
    // stock resolve.
    d3d12::TemporalPair windowHistory(UINT64 planned, unsigned w, unsigned h) {
        d3d12::TemporalPair next;
        historyWait.retry();
        (void)historyWait.reserve(planned, {w, h}, [&](UINT64 bytes) {
            next = historyPair(bytes, true);
            return next.bytes != 0;
        });
        return next;
    }
    d3d12::TemporalPair historyPair(UINT64 bytes, bool optional = false) const {
        d3d12::TemporalPair pair;
        pair.bytes = bytes * 2;
        for (auto& buffer : pair.data) {
            buffer = optional
                ? context.tryBuffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Temporal detail",
                                    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)
                : context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Temporal detail",
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            if (!buffer) return {}; // Release a partly prepared pair; the caller records no charge.
        }
        const auto desc = pair.data[0]->GetDesc();
        pair.allocationBytes = 2 * context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        return pair;
    }
    d3d12::ReflectionView reflections(unsigned w, unsigned h) {
        return profile.screenReflections ? d3d12::ReflectionView(shared(), reflect, w, h) : d3d12::ReflectionView{};
    }
    // Returns false when the device refuses the mirrored camera. The view then keeps its screen-space reflections. With
    // NewMemory::unknown the caller submits ReflectionView::clearMirror() before any other use of the images.
    bool addMirror(d3d12::ReflectionView& view, unsigned w, unsigned h, d3d12::NewMemory holds = d3d12::NewMemory::zeroed) {
        try {
            view.addMirror(context, shared(), reflect, w, h, primary.profile.sceneSamples, reverse, holds);
            return true;
        } catch (const NoMemory&) {
            view = {}; // Its images are free before others take their place.
            view = reflections(w, h);
            return false;
        }
    }
    // Creates the optional parts of prospective targets as planned. `holds` applies to the images of a mirrored camera.
    void furnish(std::vector<d3d12::TargetView>& next, std::span<const passes::view::Share> shares, d3d12::NewMemory holds) {
        for (auto& view : next)
            view.reflection = reflections(view.shape.width, view.shape.height);
        for (std::size_t i = 0; i != next.size(); ++i) {
            auto& view = next[i];
            const auto& share = shares[i];
            auto& pair = view.temporal;
            // Provider fallback checks resident pairs before prepareDetail.
            // Keep those eager. All others wait for their first temporal view.
            if (share.history && upscalePrepared) {
                pair = historyPair(share.history, true);
            } else if (share.history) {
                pair.plan = {share.history, passes::temporal::pairBytes(share.history, D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)};
            }
            if (share.mirror)
                (void)addMirror(view.reflection, view.shape.width, view.shape.height, holds);
            view.imageBytes = share.pictures + pair.plan.charge + pair.allocationBytes + view.reflection.mirrorBytes;
        }
    }
    // The share of a view in a new plan, for a part that it does not have: its history, or its mirror. `again`: the part was
    // refused before. Targets that create their history on first use take part.
    passes::view::Share shareAgain(unsigned slot, bool mirror, bool again) {
        auto room = viewRoom(card());
        room.again = again;
        if (!slot)
            return passes::view::windowShare({width, height}, room, cardSizes(), {.bare = mirror, .mirrored = !mirror});
        std::vector<RenderTarget> shapes;
        std::vector<passes::view::Share> shares;
        for (const auto& target : views->targets) {
            const auto& plan = target.temporal.plan;
            shapes.push_back(target.shape);
            shares.push_back({.pictures = target.residentBytes(), .bare = !plan.perBuffer, .mirrored = true});
            if (room.card) {
                room.card->leaving += target.residentBytes(); // The plan charges these images, which exist already.
                room.card->drop(plan.charge, plan.charge);
            }
        }
        auto& share = shares[slot - 1];
        (mirror ? share.mirrored : share.bare) = false;
        passes::view::divide(shapes, shares, room, cardSizes());
        return share;
    }
    // The temporal history of a view. A render target creates it with its first temporal view. A refused one returns after the
    // plan has had room for it for a while.
    bool prepareDetail(unsigned slot) {
        auto& pair = stockDetail(slot);
        if (pair.bytes)
            return true;
        // An upscaler releases the history, and its policy creates it again.
        if (!viewRoom({}).finer || (slot < upscales.size() && upscales[slot].policy.missesHistory()))
            return false;
        auto* const target = slot ? &views->targets[slot - 1] : nullptr;
        auto& wait = target ? target->historyWait : historyWait;
        const auto make = [&](UINT64 bytes) {
            auto next = bytes ? historyPair(bytes, true) : d3d12::TemporalPair{};
            if (target)
                target->setHistory(std::move(next));
            else
                pair = std::move(next);
            return pair.bytes != 0;
        };
        const auto size = target ? rhi::Extent{target->shape.width, target->shape.height} : rhi::Extent{width, height};
        return wait.reserve(shareAgain(slot, false, wait.refused()).history, size, make) || make(0);
    }
    // For a view that was configured without the mirrored camera that its scene needs.
    void returnMirror(unsigned slot) {
        if (!mirrors || !profile.screenReflections)
            return;
        auto* const target = slot ? &views->targets[slot - 1] : nullptr;
        const unsigned w = target ? target->shape.width : width, h = target ? target->shape.height : height;
        (target ? target->mirrorWait : mirrorWait).next(shareAgain(slot, true, true).mirror != 0, [&] {
            d3d12::ReflectionView next;
            try {
                next = reflections(w, h);
                next.addMirror(context, shared(), reflect, w, h, primary.profile.sceneSamples, reverse);
            } catch (const NoMemory&) {
                return false; // The present images stay in use.
            }
            context.drain(); // Submitted frames read the present images.
            unbindResolve(slot), falling.unbind(slot);
            if (target)
                target->imageBytes += next.mirrorBytes;
            reflectionView(slot) = std::move(next);
            rebindView(slot);
            return true;
        });
    }
    // The descriptors of the pictures and reflections of a view, in every table that holds them.
    void rebindView(unsigned slot) {
        if (slot) {
            auto& target = views->targets[slot - 1];
            return postViews(primary, target.heap, &target);
        }
        const auto& shown = lazyRaster() ? *raster : primary;
        postViews(shown, heap);
        if (sets && sets->budget.active())
            postViews(shown, sets->budget.active()->heap);
    }
    struct ViewParts {
        d3d12::TemporalPair history;
        d3d12::ReflectionView reflection;
        std::vector<d3d12::TargetView> targets;
    };
    // Replace what `next` keeps differently. The images and pictures of every view stay. Everything
    // new exists before the queue is drained, so a failure keeps the old profile drawing.
    bool configureViews(const ViewProfile& next) {
        using namespace d3d12;
        requireUsable();
        const auto old = std::exchange(profile, next);
        try {
            const auto sizes = cardSizes();
            const auto make = [&] {
                ViewParts made;
                made.reflection = reflections(width, height);
                std::vector<RenderTarget> shapes;
                if (views)
                    for (const auto& target : views->targets)
                        shapes.push_back(target.shape);
                // Most images of the targets stay, so their memory counts as free and is charged again.
                auto room = viewRoom(card());
                dropTargets(room.card);
                if (room.card) {
                    room.card->leaving += windowReflection.bytes(sizes);
                    room.card->drop(temporal.allocationBytes + windowReflection.mirrorBytes, temporal.allocationBytes);
                }
                auto shares = passes::view::charge(shapes, room, sizes);
                auto& parts = made.targets;
                parts.resize(shapes.size());
                for (size_t i = 0; i < parts.size(); ++i) {
                    parts[i].shape = shapes[i];
                    // Stock histories released for an upscaler are not charged.
                    const auto list = passes::view::pictures({shapes[i].width, shapes[i].height}, primary.profile.sceneSamples);
                    for (const UINT image : {TargetView::HISTORY0, TargetView::HISTORY1})
                        if (upscalePrepared && !views->targets[i].images[image])
                            shares[i].bare = true, shares[i].pictures -= sizes.of(list[image]);
                }
                // Save the new profile while SR owns this view. Do not silently
                // reconstruct stock histories that releaseStock() deliberately freed.
                const bool owned = upscalePrepared && !(stockImage(0, 0) && stockImage(0, 1));
                const auto own = passes::view::divide({width, height}, {.bare = owned}, shapes, shares, room, sizes);
                made.history = windowHistory(own.history, width, height);
                if (own.mirror)
                    (void)addMirror(made.reflection, width, height);
                furnish(parts, shares, NewMemory::zeroed); // No command list runs here that could clear the images.
                return made;
            };
            const auto forget = [&] {
                for (UINT i = 0; i < po::viewSlots; ++i)
                    unbindResolve(i);
                falling.unbind();
            };
            const auto take = [&](ViewParts made) {
                temporal = std::move(made.history);
                windowReflection = std::move(made.reflection);
                mirrorWait = {};
                rebindView(0);
                for (size_t i = 0; i < made.targets.size(); ++i) {
                    auto& target = views->targets[i];
                    target.temporal = std::move(made.targets[i].temporal);
                    target.reflection = std::move(made.targets[i].reflection);
                    target.imageBytes = made.targets[i].imageBytes;
                    target.historyWait = {};
                    target.mirrorWait = {};
                    rebindView(unsigned(i + 1));
                }
            };
            passes::view::replace(make, [&] { context.drain(); }, forget, take);
        } catch (...) {
            profile = old;
            throw;
        }
        context.diagnostics();
        return true;
    }
    bool lazyRaster() const {
        return upscalePrepared && alternate && alternate->profile.sceneSamples != primary.profile.sceneSamples;
    }
    d3d12::Resource& stockImage(unsigned slot, unsigned index) {
        return slot ? views->targets.at(slot - 1).images[d3d12::TargetView::HISTORY0 + index]
                    : raster->window.color[d3d12::HISTORY0 - d3d12::HDR + index];
    }
    d3d12::TemporalPair& stockDetail(unsigned slot) {
        return slot ? views->targets.at(slot - 1).temporal : temporal;
    }
    UINT64& stockColorBytes(unsigned slot) {
        return slot ? views->targets.at(slot - 1).stockColorBytes : raster->window.stockColorBytes;
    }
    UINT64 stockBytes(unsigned slot) {
        return stockColorBytes(slot) + stockDetail(slot).allocationBytes;
    }
    UINT64 viewFence(unsigned slot) const {
        UINT64 serial = 0;
        if (slot) {
            for (const auto& flight : views->targets.at(slot - 1).flights) serial = std::max(serial, flight.slot.serial);
        } else for (const auto& flight : slots) serial = std::max(serial, flight.serial);
        return serial;
    }
    // The resolve retains the images that a view binds until they are rebound or released here. Each frame in flight has
    // its own tables, so no wait is needed.
    void unbindResolve(unsigned slot) {
        for (const auto* set : {&primary, alternate.get()})
            if (set && set->states.post)
                set->states.post->release(slot);
        if (hosted)
            hosted->release(slot);
    }
    // Releases every reference to the resolved pictures of a view. A bound descriptor table would otherwise keep their
    // memory.
    void unbindPictures(unsigned slot) {
        reflectionView(slot).trace.unbind(), outlines.forget(slot), debugShapes.forget(slot), unbindResolve(slot);
        if (focus.ready())
            focus.forget(slot);
        if (mapping.ready())
            mapping.unbind(slot);
        falling.unbind(slot);
    }
    // Releases every reference to the window images. No submitted work may still read them.
    void unbindWindow() {
        unbindPictures(0), occlusion.unbind(0);
        passes::released(0, lightPoints, contacts, farthest, volumes);
        if (scatter.ready())
            scatter.unbind(0);
        if (openSky.ready())
            openSky.unbind(0);
        if (colour)
            sceneCopy.release(0);
    }
    // Reserves the depth pyramid of a view. Passes that bind a replaced pyramid release it.
    template<class Ask>
    [[nodiscard]] rhi::Fit reservePyramid(unsigned slot, Ask&& ask) {
        const auto* const old = farthest.has(slot) ? farthest.texels(slot).resource.Get() : nullptr;
        const auto fit = ask();
        if (old && farthest.texels(slot).resource.Get() != old)
            passes::released(slot, hiding, picks);
        return fit;
    }
    // At an edit boundary only. Do not overwrite descriptors or release a view
    // still referenced by a submitted list. The display keeps its last picture
    // while the fence advances; this does not wait on the device.
    bool releaseStock(unsigned slot) {
        if (!stockBytes(slot)) return true;
        if (!context.finished(viewFence(slot))) return false;
        const auto old = stockBytes(slot);
        unbindPictures(slot);
        if (stockDetail(slot).bytes && slot < upscales.size()) upscales[slot].policy.gaveUp();
        stockImage(slot, 0).Reset(); stockImage(slot, 1).Reset(); stockDetail(slot) = {};
        stockColorBytes(slot) = 0;
        if (!slot && alternate && alternate->profile.sceneSamples == primary.profile.sceneSamples) {
            // A shadow-only alternate borrows these same two images.
            auto& spare = raster == &primary ? *alternate : primary;
            for (unsigned i = 0; i != 2; ++i) spare.window.color[d3d12::HISTORY0 - d3d12::HDR + i].Reset();
            spare.window.stockColorBytes = 0;
        }
        if (slot) {
            auto& target = views->targets.at(slot - 1);
            target.imageBytes -= std::min(target.imageBytes, old);
        }
        return true;
    }
    // Bytes of one stock picture, as the device rounds it up.
    UINT64 stockPicture(upscaling::Extent size) const {
        const auto desc = d3d12::imageDesc(size.width, size.height, d3d12::HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        return context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
    }
    // Everything `wanted` or nothing. The caller has checked the fence of this view and its budget.
    passes::temporal::UpscaleHost::Answer restoreStock(unsigned slot, upscaling::Extent size,
                                                       const passes::temporal::UpscaleHost::Wanted& wanted) {
        using namespace d3d12;
        using Answer = passes::temporal::UpscaleHost::Answer;
        const auto refuse = [](const char* what) {
            return Answer{Answer::State::refused, UpscaleReason::memoryRefused, what};
        };
        std::array<Resource, 2> next;
        TemporalPair pair;
        const bool colors = wanted.pictures, fields = wanted.field != 0;
        const auto one = colors ? stockPicture(size) : 0;
        const auto desc = imageDesc(size.width, size.height, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_CLEAR_VALUE clear{}; clear.Format = HDR_FORMAT;
        if (colors) for (auto& image : next) {
            image = context.tryCreate(desc, READ, D3D12_HEAP_TYPE_DEFAULT, L"Upscale fallback history", &clear);
            // Both candidate images are released; no size or descriptor was published.
            if (!image) return refuse("The GPU has no memory left for an image of the upscale fallback");
        }
        if (fields) {
            pair = historyPair(wanted.field, true);
            if (!pair.bytes) return refuse("The GPU has no memory left for the finer history of the upscale fallback");
        }
        const auto charge = 2 * one + pair.allocationBytes;
        if (colors) {
            for (unsigned i = 0; i != 2; ++i) stockImage(slot, i) = std::move(next[i]);
            stockColorBytes(slot) = 2 * one;
        }
        if (fields) stockDetail(slot) = std::move(pair);
        if (slot) {
            auto& target = views->targets.at(slot - 1);
            target.imageBytes += charge;
            for (unsigned i = 0; i != 2; ++i)
                context.gpu->CreateRenderTargetView(stockImage(slot, i).Get(), nullptr, target.rtvs.cpu(TargetView::HISTORY0 + i));
            postViews(primary, target.heap, &target);
        } else {
            for (unsigned i = 0; i != 2; ++i) colorViews(*raster, HISTORY0 + i);
            if (alternate && alternate->profile.sceneSamples == primary.profile.sceneSamples) {
                auto& spare = raster == &primary ? *alternate : primary;
                for (unsigned i = 0; i != 2; ++i) {
                    spare.window.color[HISTORY0 - HDR + i] = stockImage(0, i);
                    colorViews(spare, HISTORY0 + i);
                }
                spare.window.stockColorBytes = stockColorBytes(0);
            }
            postViews(*raster, heap);
            if (sets && sets->budget.active()) postViews(*raster, sets->budget.active()->heap);
        }
        reflectionView(slot).trace.release(); // At a view's edit boundary, after its preceding submission.
        return {};
    }
    static mx::Attachment attachmentShape(const d3d12::Resource& image) {
        const auto shape = image->GetDesc();
        return {{UINT(shape.Width), shape.Height}, shape.SampleDesc.Count};
    }
    // With upscaling prepared, an image of the window can be freed before the commands of clearWindow() have run.
    d3d12::NewMemory windowMemory() const { return upscalePrepared ? d3d12::NewMemory::zeroed : d3d12::NewMemory::unknown; }
    bool windowImages(WindowImages& next, unsigned w, unsigned h, UINT samples, bool optional = false) {
        using namespace d3d12;
        next.stockColorBytes = 0;
        const auto list = passes::view::pictures({w, h}, samples);
        const Drawn how{.reverse = reverse, .readableDepth = readableDepth, .optional = optional, .holds = windowMemory()};
        next.depth = drawnImage(context, list[passes::view::Picture::depth], how);
        if (!next.depth) {
            if (optional) sampleSwitch.refuse(UpscaleReason::memoryRefused, "The GPU has no memory left for the depth image of another sample count. The previous one is kept");
            return false;
        }
        for (UINT i = HDR; i < COUNT; ++i) {
            next.color[i - HDR] = drawnImage(context, list[i - HDR], how);
            if (!next.color[i - HDR]) {
                if (optional) sampleSwitch.refuse(UpscaleReason::memoryRefused, "The GPU has no memory left for the colour images of another sample count. The previous one is kept");
                return false;
            }
        }
        mx::checkAttachments({w, h}, samples, attachmentShape(next.depth), attachmentShape(next.color[0]),
                             attachmentShape(next.color[MOTION - HDR]));
        next.stockColorBytes = 2 * CardSizes(*context.gpu.Get()).of(list[passes::view::Picture::history]);
        return true;
    }
    // Called between frames. Descriptors change only after every old user has
    // finished; until the candidate succeeds, the selected profile stays intact.
    bool switchRaster(bool wait) {
        auto* next = raster == &primary ? alternate.get() : &primary;
        if (!next)
            return false;
        if (lazyRaster()) {
            if (sampleSwitch.rests())
                return false;
            // Only direct window submissions read these attachments. Targets
            // own their images and must not postpone a window-only switch.
            if (wait) context.wait(viewFence(0));
            if (!context.finished(viewFence(0))) {
                sampleSwitch.hold(UpscaleReason::notPrepared, "Waiting for the previous view before replacing raster images");
                return false;
            }
            try {
                WindowImages images;
                if (!windowImages(images, width, height, next->profile.sceneSamples, true))
                    return false;
                if (next->deferred) {
                    d3d12::TransportStates states;
                    const auto& deferred = *next->deferred;
                    states.create(shared(), context, shaderDirectory, false, deferred.quality, deferred.thin, clusterStore.has_value());
                    next->states = std::move(states);
                    next->deferred.reset();
                }
                if (farthest.ready())
                    farthest.add(shared(), po::viewSlots, next->profile.sceneSamples, false);
                context.diagnostics();
                next->window = std::move(images);
                windowViews(*next);
                unbindWindow();
                raster->window = {};
            } catch (const DeviceLost&) { throw; }
              catch (const std::bad_alloc&) {
                sampleSwitch.refuse(UpscaleReason::memoryRefused, "The requested raster profile could not allocate its programs");
                return false;
            } catch (const std::exception& e) {
                sampleSwitch.refuse(UpscaleReason::evaluationFailed, e.what());
                return false;
            }
        }
        raster = next;
        sampleSwitch.done();
        write = 0;
        return true;
    }
    // Prewarm the shared scene-colour copy only when the scene already has a consumer.
    // Scenes without transmissive materials or behind-reading shaders keep the 1x1 placeholder until needed.
    [[nodiscard]] bool sceneUsesColour() const {
        if (!colour)
            return false;
        if (colour->seeing)
            return true;
        if (lobeProgram < 0 || (context.software && shadowDepth))
            return false;
        const detail::LobeRoute route{lobeProgram, lobedHosts};
        return std::ranges::any_of(scene.materials, [&](const render::Material& material) {
            return detail::transmissive(material, route);
        });
    }
    // Drain the queue, swap in a prepared transmission copy and rebind every live descriptor table.
    void adoptColour(d3d12::SceneColour::Copy::Picture&& next) {
        if (!colour || !next)
            return;
        context.drain();
        sceneCopy.unbind();
        colour->picture = std::move(next);
        colour->views(context, heap);
        if (views)
            for (const auto& target : views->targets)
                colour->views(context, target.heap);
        if (sets && sets->budget.active())
            colour->views(context, sets->budget.active()->heap);
    }
    // Grow the shared transmission copy to cover a view. Builds the replacement before draining
    // so an allocation failure leaves the existing image and descriptors intact.
    void growColour(unsigned w, unsigned h) {
        if (!colour || colour->fits(w, h))
            return;
        adoptColour(colour->prepare(shared(), w, h));
    }
    void windowViews(const Raster& set) {
        using namespace d3d12;
        depthStencilView(*context.gpu.Get(), *set.window.depth.Get(), dsv.cpu(set.dsv));
        for (UINT i = HDR; i < COUNT; ++i)
            colorViews(set, i);
        postViews(set, heap);
    }
    // Clears new window images that were not created zeroed. Call after windowViews() and before the first view.
    void clearWindow() {
        using namespace d3d12;
        if (windowMemory() == NewMemory::zeroed)
            return;
        auto& list = context.ahead();
        const auto clearImages = [&](const Raster& set) {
            constexpr std::array<float, 4> none{};
            for (UINT i = HDR; i < COUNT; ++i) {
                auto& image = *set.window.color[i - HDR].Get();
                transition(list, image, READ, DRAWING);
                list.ClearRenderTargetView(rtvs.cpu(set.rtv + i), none.data(), 0, nullptr);
                transition(list, image, DRAWING, READ);
            }
            list.ClearDepthStencilView(dsv.cpu(set.dsv), D3D12_CLEAR_FLAG_DEPTH, emptyDepth(reverse), 0, 0, nullptr);
        };
        clearImages(primary);
        // Profiles with the same number of samples share the images.
        if (alternate && alternate->window.depth != primary.window.depth)
            clearImages(*alternate);
        // Submitted immediately, because a refused scene edit discards pending commands.
        context.wait(context.flush()); // A constructor that fails later can then free the images.
    }
    void resize(unsigned w, unsigned h) {
        using namespace d3d12;
        if (w == width && h == height)
            return;
        checkExtent(w, h);
        struct Window {
            WindowImages first, second;
            TemporalPair history;
            ReflectionView reflection;
            SceneColour::Copy::Picture colour;
        };
        const auto make = [&] {
            Window next;
            const auto& shown = lazyRaster() ? *raster : primary;
            windowImages(next.first, w, h, shown.profile.sceneSamples);
            if (alternate && !lazyRaster()) {
                // A shadow-only change can share the window images.
                if (alternate->profile.sceneSamples == primary.profile.sceneSamples)
                    next.second = next.first;
                else
                    windowImages(next.second, w, h, alternate->profile.sceneSamples);
            }
            next.reflection = reflections(w, h);
            if (sceneUsesColour() && !colour->fits(w, h))
                next.colour = colour->prepare(shared(), w, h);
            // All required images exist now, except for those of the blur, which its pass creates. The plan divides the rest.
            auto room = viewRoom(card());
            if (room.card) {
                const auto blur = scatter.bytes(0);
                room.card->promised += blur ? detail::scatterBytes(w, h, primary.profile.sceneSamples) : 0;
                room.card->leaving += windowBytes() + blur + (next.colour ? colour->bytes(colour->picture.size) : 0);
                room.card->drop(temporal.allocationBytes + windowReflection.mirrorBytes, temporal.allocationBytes);
            }
            const auto share = passes::view::windowShare({w, h}, room, cardSizes());
            // Allocated here, so the first temporal frame allocates nothing.
            next.history = windowHistory(share.history, w, h);
            if (share.mirror)
                (void)addMirror(next.reflection, w, h);
            (void)context.ahead(); // Opens the list of clearWindow(), which then allocates nothing.
            return next;
        };
        // Only presentTargets clears the window. The hint matches its usual opaque black.
        const auto hint = displayHint(display.hdr());
        const auto settle = [&] { display.resize(context, rtvs, w, h, &hint); }; // The last part that can fail. It also drains the queue.
        const auto forget = [&] {
            unbindWindow();
            passes::released(0, scatter, outlines, focus); // These passes hold images of the old size.
        };
        passes::view::replace(make, settle, forget, [&](Window next) {
            temporal = std::move(next.history);
            windowReflection = std::move(next.reflection);
            mirrorWait = {};
            if (lazyRaster()) {
                primary.window = {};
                alternate->window = {};
                raster->window = std::move(next.first);
            } else {
                primary.window = std::move(next.first);
                if (alternate) {
                    alternate->window = std::move(next.second);
                    windowViews(*alternate);
                }
            }
            windowViews(lazyRaster() ? *raster : primary);
            clearWindow();
            // Retain the explicit drain, because Display::resize only drains when it had images.
            adoptColour(std::move(next.colour));
            // Spare tables get a fresh prefix on the next edit.
            if (sets && sets->budget.active())
                reservedViews(sets->budget.active()->heap);
        });
        rendered = false;
        width = w;
        height = h;
        write = 0;
        context.diagnostics();
    }
    // Bytes of the required window images.
    UINT64 windowBytes() const {
        const auto sizes = cardSizes();
        auto bytes = windowReflection.bytes(sizes);
        for (const auto* set : std::array<const Raster*, 2>{&primary, alternate.get()})
            if (set && (set == &primary || set->window.depth != primary.window.depth)) {
                bytes += sizes.of(set->window.depth);
                for (const auto& image : set->window.color)
                    bytes += sizes.of(image);
            }
        return bytes;
    }

    void requireUsable() const {
        if (submissionFailed || (views && views->failed))
            throw std::logic_error("Recreate the pipeline after a failed submission");
    }

    d3d12::TargetSet& ensureViews() {
        if (views)
            return *views;
        if (!localData())
            throw std::logic_error("Pipeline render targets require Quality::photometric");
        if (rays)
            throw std::logic_error("Pipeline render targets require Tracing::raster");
        if (sets)
            throw std::logic_error("Pipeline render targets require Quality::materialMaps = false");
        if (bent)
            throw std::logic_error("Pipeline render targets require Quality::computeBend = false");
        auto next = std::make_unique<d3d12::TargetSet>();
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        if (timestamps[0].queries)
            targetTimer.create(context);
#endif
        views = std::move(next);
        return *views;
    }

    void releaseTargets() {
        for (UINT i = 1; i < po::viewSlots; ++i) {
            if (mapping.ready())
                mapping.forget(*effectContext, i);
#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE
            adaptive.release(i);
#endif
            passes::releaseView(i, *this, openSky, falling, farthest, hiding, hideWaits, picks);
            unbindResolve(i);
        }
        hudPass.forget();
    }

    void configureTargets(std::span<const RenderTarget> list) {
        using namespace d3d12;
        requireUsable();
        detail::validateTargets(list, geometry.materialOffset.size(), D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION);
        if (list.empty()) {
            if (views && !views->targets.empty()) {
                context.drain();
                releaseTargets();
                views->targets.clear();
                views->drawn.clear();
            }
            return;
        }
        auto& v = ensureViews();
        if (std::ranges::equal(list, v.targets, {}, {}, &TargetView::shape))
            return;
        const auto& offsets = geometry.materialOffset;
        const UINT descriptors = heap.count(); // Same layout as the window table, spare room included.
        if (descriptors > D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1 / list.size())
            throw std::length_error("Too many materials for this number of pipeline render targets");
        const auto samples = primary.profile.sceneSamples;
        // The scene copy behind glass covers the largest view.
        unsigned maxW = 0, maxH = 0;
        for (const auto& shape : list) {
            maxW = std::max(maxW, shape.width);
            maxH = std::max(maxH, shape.height);
        }
        const bool grows = sceneUsesColour() && !colour->fits(maxW, maxH);
        const auto sizes = cardSizes();
        auto room = viewRoom(card());
        dropTargets(room.card);
        if (room.card) {
            for (unsigned i = 1; i <= v.targets.size(); ++i)
                room.card->drop(scatter.bytes(i) + upscaleBytes(i));
            if (grows) {
                room.card->leaving += colour->bytes(colour->picture.size);
                room.card->promised += colour->bytes(colour->grown(maxW, maxH));
            }
        }
        auto shares = passes::view::charge(list, room, sizes, temporal.allocationBytes + windowReflection.mirrorBytes);
        passes::view::divide(list, shares, room, sizes);
        ensureHud(); // Targets are presented as HUD quads. Created after the checks, so a refused set allocates nothing.
        if (grows)
            growColour(maxW, maxH);

        // The commands clear the new images.
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<List> commands;
        std::vector<uint8_t> drawn(list.size(), 0);
        const auto make = [&] {
            std::vector<TargetView> next;
            next.reserve(list.size());
            for (size_t i = 0; i < list.size(); ++i) {
                next.push_back(createTarget(context, list[i], samples, reverse, descriptors, readableDepth));
                const auto& images = next.back().images;
                mx::checkAttachments({list[i].width, list[i].height}, samples, attachmentShape(images[TargetView::DEPTH]),
                                     attachmentShape(images[TargetView::HDR]), attachmentShape(images[TargetView::MOTION]));
            }
            furnish(next, shares, NewMemory::unknown); // clearTarget() clears the images.
            const auto albedo = feedView(true);
            for (auto& target : next) {
                reservedViews(target.heap, &target);
                // A monitor's own view keeps the scene textures, so it never samples its attachment.
                const bool monitors = target.shape.material == UINT32_MAX;
                materialTable.copy(*context.gpu.Get(), geometry, bound, target.heap);
                for (const auto& feed : next)
                    if (monitors && feed.shape.material != UINT32_MAX)
                        context.gpu->CreateShaderResourceView(feed.images[TargetView::COLOR].Get(), &albedo,
                                                              target.heap.cpu(offsets[feed.shape.material]));
            }
            allocator = context.allocator();
            commands = context.commandList(*allocator.Get());
            for (const auto& target : next)
                clearTarget(*commands.Get(), target);
            return next;
        };
        // Like resize, retire every frame that can read the old set. This also finishes the clears.
        const auto settle = [&] {
            v.failed = true;
            (void)context.submit(*commands.Get());
            context.drain();
        };
        passes::view::replace(make, settle, [&] { releaseTargets(); }, [&](std::vector<TargetView> next) {
            v.targets = std::move(next);
            v.drawn = std::move(drawn);
        });
        context.diagnostics();
        v.failed = false;
    }

    // Count window frames once, regardless of how many targets were drawn for the HUD.
    void checkDisplay() {
        if (po::checkDisplay(request.hdr, true, checks)) {
            checks = 0;
            evaluate();
        }
    }

    void presentTargets(const Hud& overlay, glm::vec4 clear) {
        using namespace d3d12;
        requireUsable();
        // Validation failures record nothing, so the caller can correct the input and retry.
        validateLighting({.clear = clear});
        auto& v = ensureViews();
        ensureHud();
        detail::checkHud(overlay.quads(), geometry.formats(), v.drawn);
        checkDisplay();
        auto& slot = v.slots[v.cursor];
        Unsent unsent{*this, 0};
        unsent.scene = false;
        PassTimer::Submission timed(timing, context);
        auto& list = openCommands(context, slot);
        unsent.list = &list;
        shared().begin(UINT(v.cursor));
        shared().open();
        const auto index = display.acquire();
        auto& window = display.surface(index);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        // The composite has no light or scene draw. Populate all five slots
        // for the shared readback validator and charge it entirely to resolve.
        targetTimer.mark(list, StudioTimestamps::FRAME_START);
        targetTimer.mark(list, StudioTimestamps::LIGHT_START);
        targetTimer.mark(list, StudioTimestamps::SCENE_START);
        targetTimer.mark(list, StudioTimestamps::RESOLVE_START);
#endif
        transition(list, window, PRESENTING, DRAWING);
        const float scale = hdrScale();
        const po::Surface picture{reinterpret_cast<std::uintptr_t>(&window), {width, height},
                                  std::uint32_t(hdrActive ? HDR_FORMAT : OUTPUT_FORMAT), hdrActive, scale};
        clear = picture.clear(clear);
        hudPass.prepare(shared(), 1, overlay, {width, height}, picture.hdr, scale, geometry.formats(), [&](auto key) { return hudSource(key); });
        EffectContext::Recorder recorder(list, shared());
        hudPass.record(shared(), recorder, {.view = rtvs.cpu(index), .background = &clear});
        transition(list, window, DRAWING, PRESENTING);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        targetTimer.mark(list, StudioTimestamps::FRAME_END);
#endif
        timed.close(list);
        unsent.sent = submissionFailed = true; // As in a draw: a failure from here on leaves the submission state unknown.
        slot.serial = context.submit(list);
        passes::submitted(slot.serial, effectContext, hudPass);
        timed.sent(slot.serial);
        submissionFailed = false;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        measureTarget(slot.serial, true);
        lastTargetSerial = slot.serial;
        lastComposition = targetSum;
        targetSum = {};
#endif
        v.cursor = (v.cursor + 1) % v.slots.size();
        posing.presented();
        display.present(context, vsync);
        context.diagnostics();
        rendered = true;
    }

    // All views share one pair of outline images. The largest size avoids a reallocation when views alternate.
    glm::uvec2 largestView() const {
        glm::uvec2 out(width, height);
        if (views)
            for (const auto& target : views->targets)
                out = glm::max(out, glm::uvec2(target.shape.width, target.shape.height));
        return out;
    }

    // Null selects the window path. Throws before anything is recorded.
    d3d12::TargetView* selectTarget(const Packet& packet) {
        if (packet.target == UINT32_MAX)
            return nullptr;
        if (!views || packet.target >= views->targets.size())
            throw std::invalid_argument("Render target out of range");
        auto& target = views->targets[packet.target];
        const auto expected = detail::targetViewport(packet.temporal.scale, target.shape.width, target.shape.height,
                                                     packet.upscalePrepared, packet.upscale);
        if (packet.view.screen.x != float(expected.width) || packet.view.screen.y != float(expected.height))
            throw std::invalid_argument("Prepare the view at its render target size");
        const auto lightBytes = packet.lightWords.size_bytes();
        if (packet.instances.size() != geometry.draws.size() || !lightBytes ||
            lightBytes > render::lights::MAX_BYTES + (packet.diffuseOffset ? packet.reservation.grid : 0))
            throw std::invalid_argument("Invalid render target packet");
        (void)skin.changed(); // Reject a changed vertex or draw range here.
        return &target;
    }

    // A frame that is not submitted yet. The destructor discards it unless `sent` is set, so that the next frame can
    // begin and no pass relies on commands that were not executed.
    struct Unsent {
        Impl& my;
        UINT view;                          // The output slot.
        UINT flight = 0;                    // Index of the view's frame in flight.
        d3d12::List* list = nullptr;        // Set once the list is open.
        d3d12::UpscalePart* upscale = nullptr;
        d3d12::UpscalePart::Ticket upscaleTicket{};
        bool scene = true;                  // Draws the scene, not only the HUD.
        bool sent = false;
        bool vendorSubmitted = false;
        ~Unsent() {
            if (!sent)
                my.giveUp(*this);
        }
    };
    // Reverts the state that passes change while they record. Images begin and end each list in the same state, and
    // buffers decay to COMMON. Painted pictures, skinning, clusters, temporal histories and the field commit at
    // submission. Gas and fog belong to the scene list, even if a separate display list fails.
    void giveUp(const Unsent& frame) noexcept {
        if (frame.vendorSubmitted && frame.upscale) {
            try { frame.upscale->reset(); } catch (...) {}
        }
        if (!frame.view || frame.vendorSubmitted)
            if (auto* vendors = context.vendors()) vendors->advanceFrame();
        if (frame.upscaleTicket.value) {
            try { frame.upscale->discarded(frame.upscaleTicket); } catch (...) {}
        }
        if (frame.list)
            (void)frame.list->Close(); // An open list keeps its allocator in use, which would block the next frame.
        try {
            context.drain(); // Submitted frames can still read what this one replaced.
        } catch (const std::exception&) { // The next call reports a lost device. Other errors are in the log.
        }
        // After a failed drain, as on a lost device, resources stay alive until end() has released the queue.
        if (frame.scene && context.finished(context.latest()))
            passes::lost(rays, diffuse, rayShadows.scene, air, falling);
        openSky.lost();
        if (frame.view)
            views->failed = false; // No work of this view was submitted.
    }

    bool record(const Packet& packet, const Lighting& lights, const Effects& effects, FrameStats::Totals* stats) {
        using namespace d3d12;
        requireUsable();
        if (sets && sets->budget.failed())
            throw std::logic_error("Recreate the pipeline after a failed submission");
        if (!geometry.retired.empty())
            (void)geometry.collect(context);
        if (field)
            field->prepare(shared(), packet.field);
        auto* const offscreen = selectTarget(packet);
        const auto poseView = posing.begin(packet.windowFrame, offscreen != nullptr, packet.view.reset, skin);
        passes::pages::Batch pageWork;
        if (shadowDepth) {
            const auto pool = shadowDepth->GetDesc();
            pageWork = {packet.shadowWords, packet.changes, pool.Height, pool.DepthOrArraySize, bool(shadowStill)};
        }
        auto* const flight = offscreen ? &offscreen->flights[offscreen->cursor] : nullptr;
        auto& slot = flight ? flight->slot : slots[cursor];
        const UINT viewWidth = offscreen ? offscreen->shape.width : width;
        const UINT viewHeight = offscreen ? offscreen->shape.height : height;
        const UINT historyWrite = offscreen ? offscreen->write : write;
        auto& detailPair = offscreen ? offscreen->temporal : temporal;
        submittedBytes = detailPair.bytes;
        const bool finer = passes::temporal::finer(detailPair.bytes / 2, {viewWidth, viewHeight});
        submittedFiner = finer;
        const auto& states = raster->states;
        const auto resolution = raster->profile.shadowResolution;
        if (!offscreen)
            checkDisplay();
        const UINT outputSlot = offscreen ? 1 + packet.target : 0;
        const po::Mapping finishing(effects, outputSlot, hdrActive, falling.ready() && packet.weather.drops.count > 0,
                                    focus.ready());
        const po::Overlays overlays(outputSlot, packet.outline.active(), packet.debug.active(),
                                    !hud.empty(), effects.lastPass != nullptr);
        const bool automatic = finishing.automatic;
        const bool defocused = finishing.defocused, raining = finishing.rain;
        auto* const upscale = packet.upscalePrepared && outputSlot < upscales.size() ? &upscales[outputSlot] : nullptr;
        if (upscale) { upscale->lastVendorError = UpscaleReason::none; upscale->lastVendorDetail.clear(); }
        auto* const upPart = upscale ? upscale->part.get() : nullptr;
        const auto resolveRoute = passes::temporal::route(packet.upscale.active, upPart != nullptr, upscale && upscale->policy.stockOnly(),
                                                          [&] { return upPart->vendorActive(); },
                                                          [&] { return upPart->status().spatialReady; });
        const bool fsr = resolveRoute == mx::Resolve::upscale, spatial = resolveRoute == mx::Resolve::spatial;
        const bool vendor = fsr && packet.upscale.active != UpscaleActive::fsr31;
        if (states.upscaleCameras) {
            states.upscaleCameras->begin(fsr);
            if (fsr && states.upscaleCameras->waiting()) return false;
        }
#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE
        const bool revisit = adaptive.acceptsTiles(viewWidth, viewHeight) && packet.recoverEdges && !finer &&
                             raster->profile.sceneSamples == 1 && packet.temporal.width < viewWidth &&
                             packet.temporal.height < viewHeight && !fsr && !spatial && !field &&
                             finishing.plain() &&
                             !(reflect.ready() && profile.screenReflections && effects.reflections > 0) &&
                             !effects.openSky.enabled() && effects.measurement == Measurement::none;
#else
        constexpr bool revisit = false;
#endif
        const bool linear = finishing.linear(mapping.ready(), revisit);
        // Thin draws go over the resolved picture. Without an upscaling resolve they belong to the opaque pass.
        const bool thinOverlay = po::foreground(!thin.features.empty(), packet.temporal.scale != TemporalScale::off, fsr);
        late.begin();
        Lighting exposed = lights;
        Unsent unsent{*this, outputSlot};
        unsent.upscale = upPart;
        if (mapping.ready()) {
            // Runs in every frame of the view, so that the history scale stays current across paths. The exposure reading
            // comes from the previous use of this flight slot. Waiting for it keeps scripted runs deterministic.
            static_assert(detail::OutputTrack::latency == FRAME_COUNT);
            if (automatic)
                context.wait(slot.serial);
            exposed.exposure = mapping.begin(*effectContext, outputSlot, lights.exposure, packet.hostCut, automatic);
        }
        const auto feedbackImage = [&] {
            return mx::feedback(mx::resolve(fsr, spatial),
                                [&] { return surface(*raster, HISTORY0 + historyWrite, offscreen).Get(); },
                                [&] { return surface(*raster, HDR, offscreen).Get(); },
                                [&] { return upPart->result(); });
        };
        if (defocused)
            focus.prepare(*effectContext, outputSlot, {viewWidth, viewHeight});
        if (overlays.outline)
            outlines.prepare(shared(), outputSlot, packet.outline, {viewWidth, viewHeight}, largestView(), finishing.hdr);
        const bool opened = openSky.ready() && effects.openSky.enabled();
        const bool readsDetail = packet.temporal.scale != TemporalScale::off;
        const passes::view::History last{.drawn = !offscreen || views->drawn[packet.target], .picture = !readsDetail || detailPair.written};
        const detail::ViewState known{
            .shadowResolution = resolution, .firstDraw = skin.firstDraw(), .samples = raster->profile.sceneSamples,
            .output = {viewWidth, viewHeight}, .fsr = fsr, .defocused = defocused, .supersampled = finer,
            .history = last.color(), .photometric = localData() != nullptr,
            .environment = hasEnvironment || opened,
            .strands = localData() && lobeProgram >= 0 && detail::anyHair(scene, detail::LobeRoute{lobeProgram, lobedHosts}),
            .alternate = states.has(rhi::Look::coverage), .thin = widths != nullptr, .atmosphere = atmosphere != nullptr,
            .pages = shadowDepth != nullptr, .reversed = reverse};
        // Reject CPU tail revisions and unsupported packing before recording.
        const auto skinning = skins.profile(effects.packedMotion, effects.firstPackedDraw);
        auto* const poseOwner = poseView.owns(skinning.count) ? &skins : nullptr;
        if (skinning.count || packet.bend.count)
            (void)skin.bindPose();
        const std::span<const render::Instance> rows = packet.instances;
        const passes::stream::Frame streams(skin, rows, geometry.draws.size(), geometry.vbv.SizeInBytes,
                                            rows.size_bytes(), skinning.count || packet.bend.count);
        slot.stageVertices(context, skin, streams.skin);
        const passes::lighting::Bounce bounceWork(packet.diffuseCells, packet.diffuseField, packet.diffuseWide,
                                                  D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION);
        // A view may be recorded several times before the window path advances,
        // so each flight stages its own table. slot.begin() waits for its last use.
        auto& pageStage = flight ? flight->shadows : shadowUpload[cursor];
        if (shadowDepth && !pageStage)
            pageStage = pageUpload();
        const UINT samples = raster->profile.sceneSamples;
        const auto lightBegin = probeLight ? packet.pointsBegin() : lightPrefix;
        const bool depths = states.has(rhi::Look::depth), shades = !rays && depths;
        const glm::uvec2 pixels{packet.temporal.width, packet.temporal.height};
        ID3D12Resource* linearImage = nullptr;
        const auto linearTarget = linear ? linearView.cpu(0) : D3D12_CPU_DESCRIPTOR_HANDLE{};
        d3d12::RayScene::Look casting;
        std::optional<passes::rays::Shadows> rayBatch;
        detail::RayFrame rayPlan;
        detail::ContactLights traced; // Lights traced with rays, once the acceleration structures are ready.
        using PreparedView = passes::view::Prepared<detail::Constants>;
        const auto prepared = passes::view::prepare(
            detail::viewConstants(packet, exposed, effects, known), packet, exposed, effects,
            {.scene = scene, .state = known, .surfaces = {lobeProgram, lobedHosts, seeing, scatter.ready()},
             .lights = {.points = canPoint && shades, .contacts = canTouch && shades, .occlusion = occlusion.ready()},
             .room = {lightBegin, lightBegin, UINT64_MAX}, .bounce = bounceWork,
             .behind = {.opened = opened, .panorama = sky.isPanorama(), .atmosphere = sky.isAtmosphere(), .fsr = fsr},
             .falls = falling.ready(),
             .froxels = fog.ready() ? fog.froxelBytes(pixels) : 0},
            [&] { return scatterFits(outputSlot, viewWidth, viewHeight); },
            [&](const detail::SkyWork::Inputs& inputs) -> const auto& {
                openSky.plan(outputSlot, effects.openSky, packet.camera, inputs);
                return openSky;
            },
            [&](PreparedView& view) {
                if (!linear)
                    return false;
                mapping.prepare(*effectContext, outputSlot, finishing, view.frame, {viewWidth, viewHeight},
                                finishing.hdr ? state.peak / state.paperWhite : 1.f, hdrScale());
                linearImage = mapping.picture(outputSlot).resource.Get();
                context.gpu->CreateRenderTargetView(linearImage, nullptr, linearTarget);
#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE
                if (revisit)
                    adaptive.prepare(context, outputSlot, viewWidth, viewHeight, *linearImage);
#endif
                return true;
            },
            [&](const detail::LobeRoute& route, const detail::Constants& frame) {
                return depthHolds(states, packet.opaque, {packet.instances, frame}, route, offscreen != nullptr);
            },
            [&](PreparedView& view) {
                auto& frame = view.frame;
                const auto shade = view.lights.shade;
                if (rayShadows.created() && shades)
                    traced = detail::raysShown(effects, frame, packet.shadowWords);
                // The acceleration structures of a new scene are built over several frames. Shadow maps are used until
                // they are complete.
                if (traced.any())
                    casting = rayShadows.scene.look(context, scene, geometry, packet.instances, packet.casters, packet.rayLevels,
                                                    frame.temporal.z >= 0 ? unsigned(frame.temporal.z) : UINT32_MAX,
                                                    [&](unsigned id, const render::Material& material, const render::Instance& inst) {
                                                        const auto mesh = packet.store && !packet.choices.empty() ? packet.choices[id].mesh : render::clusters::NONE;
                                                        return passes::rays::caster(material, inst,
                                                            {.lobes = colour && !effects.disableLobes,
                                                             .solid = material.shader >= 0 && !packet.motion.moves(material.shader) &&
                                                                      states.has(rhi::Look::depth, {material.shader}),
                                                             .streamed = mesh != render::clusters::NONE && !scene.clusters.meshes[mesh]->away.empty()});
                                                    },
                                                    [&] {
                                                        const auto left = card();
                                                        return left ? passes::rays::Card{.free = left->free(), .spare = left->spare()}
                                                                    : passes::rays::Card{};
                                                    });
                if (traced.any() && casting.ready)
                    rayBatch = passes::rays::layout(pixels.x, pixels.y, samples, shade, UINT64_MAX);
                if (rayBatch)
                    try {
                        rayShadows.prepare(context, *rayBatch);
                        reserveLight(rayBatch->coverage.offset + rayBatch->coverage.size);
                    } catch (const DeviceLost&) {
                        throw;
                    } catch (const std::runtime_error&) { // Handled like a failed allocation of acceleration structures.
                        rayShadows.scene.pause();
                        casting.full = true;
                        rayBatch.reset();
                    }
                unsigned lamps = 0;
                if (rayBatch)
                    rayPlan = detail::rayView(frame, effects, traced, packet.lightWords, packet.shadowWords, packet.temporal.width,
                                              packet.temporal.height, reverse, unsigned(shade / 4), casting.mapped, lamps);
                const auto obstacle = passes::rays::obstacle(
                    {.device = rayShadows.created(), .pages = shadowDepth != nullptr, .program = depths,
                     .light = traced.any(), .memory = !casting.full, .binding = rayBatch || !casting.ready,
                     .caster = !casting.empty, .built = casting.ready});
                return passes::rays::shadows(effects.rayShadows.enabled, obstacle, traced.sun, lamps);
            },
            [&](const PreparedView& view, std::uint64_t bytes) {
                if (view.lights.points.bytes && !lightPoints.ready(samples))
                    lightPoints.add(shared(), po::viewSlots, samples, probeLight, occlusion.ready());
                if (view.contact && !contacts.ready(samples))
                    contacts.add(shared(), po::viewSlots, samples);
                if (bytes)
                    reserveLight(bytes);
            },
            [&](const PreparedView& view) {
                const auto& [occlude, points, occluder, touching, first, shade] = view.lights;
                return occlusion.ready() ? occlusion.prepare(shared(), outputSlot, passes::view::seen(packet, last), occlude, occluder, first)
                                         : view.frame.occlusion;
            },
            [&] { return reflect.ready() && profile.screenReflections ? &reflectionView(outputSlot).trace.past : nullptr; });
        const auto& frame = prepared.frame;
        const auto& [route, inspect, copies, scatterMode] = prepared.surfaces;
        const auto& [occlude, pointWork, occluder, touching, pointsBegin, contactBegin] = prepared.lights;
        const auto& airView = prepared.air;
        const auto& [airPlan, airs] = airView;
        const auto& contactPlan = prepared.contacts;
        const auto& trace = prepared.reflection;
        const bool needColour = copies.first, blurs = scatterMode == ScatterMode::blur;
        if (needColour)
            growColour(viewWidth, viewHeight);
        const auto atPoints = pointWork.selected;
        const bool points = pointWork.bytes != 0, contact = prepared.contact, tracing = prepared.rays.drawn;
        const bool reflecting = trace.active, pictured = prepared.pictured;
        lastScatter = scatterMode;
        lastRays = prepared.rays;
        lastContact = contact;
        lastContactLamps = contactPlan.count - unsigned(contactPlan.sun);
        lastOutlined = overlays.outline;
        const auto sceneImage = [&](UINT attachment) {
            return reinterpret_cast<std::uintptr_t>(surface(*raster, attachment, offscreen).Get());
        };
        auto& depth = offscreen ? *offscreen->images[TargetView::DEPTH].Get() : *raster->window.depth.Get();
        const auto cameraInputs = [&] {
            return mx::Inputs{reinterpret_cast<std::uintptr_t>(&depth), sceneImage(HDR), sceneImage(MOTION),
                              {sceneImage(HISTORY0 + 1 - historyWrite), sceneImage(HISTORY0 + historyWrite)},
                              fsr ? reinterpret_cast<std::uintptr_t>(upPart->result()) : 0};
        };
        const auto depthDesc = contact ? depth.GetDesc() : D3D12_RESOURCE_DESC{};
        const auto contactCapacity = contact ? lightBuffer.bytes() : 0;
        const auto contactBinding = [&]() -> mx::Binding {
            if (!contact) return {};
            const auto id = reinterpret_cast<std::uintptr_t>(&depth); // The SRV is made from this resource.
            return {id, id, {UINT(depthDesc.Width), depthDesc.Height}, depthDesc.SampleDesc.Count,
                    reinterpret_cast<std::uintptr_t>(localData().Get()), contactCapacity, contactBegin, frame.contact};
        };
        const mx::Camera mixed(
            {.slot = outputSlot, .samples = samples, .raster = {packet.temporal.width, packet.temporal.height},
             .output = {viewWidth, viewHeight}, .reverse = reverse, .points = points, .traced = tracing,
             .occlusion = occlusion.running(), .current = occlusion.current(),
             .upscale = fsr, .spatial = spatial, .linear = linear},
            cameraInputs(), contact ? &contactPlan : nullptr, contactCapacity);
        mx::Recording cameraWork(cameraOrder, mixed, contactBinding());
        if (blurs)
            scatter.reserve(*effectContext, outputSlot, {viewWidth, viewHeight});
        // A view that reuses the diffuse field reads it as submitted. Do not update the TLAS, consume an upload slot or
        // report a new tracing preference for a skipped dispatch.
        const bool reuseField = packet.diffuseField && packet.diffuseReuse && diffuse.hasField();
        const auto technique = packet.diffuseOffset && !reuseField
                                   ? diffuse.prepare(context, shared(), airName, geometry, scene, skin.firstDraw(),
                                                     effects.diffuseLight, !packet.probeMasks.empty(), packet.probeRanges)
                                   : DiffuseTechnique::off;
        bool queryContact = false;
#ifndef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        queryContact = technique == DiffuseTechnique::hardwareProbes && occluder.rays;
#endif
        if (queryContact && !occlusionQueried) {
            if (std::filesystem::exists(shaderDirectory / (occlusion.queryFile() + ".dxil")))
                occlusion.addQuery(shared());
            occlusionQueried = true;
        }
        // Optional resources are allocated before the list opens. A later failure would discard the frame.
        const UINT flightIndex = unsent.flight = UINT(offscreen ? offscreen->cursor : cursor);
        if (effectContext)
            effectContext->begin(flightIndex);
        const bool breathing = airPlan.fogged || airPlan.clear; // Effects write into the air buffer.
        const auto opaqueDraws = thin.partition(packet.opaque, inspect, scene);
        const std::span<const render::Draw> triangleDraws = packet.ranges.empty() ? scene.draws : packet.ranges;
        const bool picking = packet.store && packet.picked.active();
        auto* const feed = picking ? packet.store : packet.feed;
        bool culling = packet.hidden.active();
        const bool gas = packet.volumes && !packet.volumes->empty();
        if (feed || hiding.ready() || poseOwner || overlays.hud || overlays.debug || opened || gas)
            context.wait(slot.serial);
        if (opened)
            openSky.prepare(*effectContext);
        passes::view::smoke(smoke, packet, effects, frame, airView, samples, "The GPU has no memory left for more cells",
                            [&] { return volumes.reserve(*effectContext, smoke, *packet.volumes, packet.lamps.size(), pixels); });
        if (states.fogVolume && air.begin(*effectContext, airs, airPlan.fogged)) // Descriptor tables of these passes reference the old volume.
            fog.unbind(), openSky.unbindAir(), falling.unbind(), volumes.unbind();
        if (overlays.hud)
            hudPass.prepare(shared(), 0, hud, {width, height}, finishing.hdr, hdrScale(), geometry.formats(), [&](auto key) { return hudSource(key); });
        if (overlays.debug)
            debugShapes.prepare(shared(), outputSlot, packet.debug, finishing.hdr, finishing.hdr ? hdrScale() : 0);
        constexpr auto drawn = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
        const EffectContext::Lent tail{{geometry.vertices, DXGI_FORMAT_UNKNOWN, skin.offset()}, drawn,
                                       skins.direct() ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_COPY_DEST};
        const bool posed = poseOwner && skins.prepare(shared(), outputSlot, {skinning, packet.pose, poseView.reset, offscreen != nullptr,
                                                                             geometry.vertices->GetDesc().Width - skin.offset()}, tail);
        const bool bending = packet.bend.count;
        if (bending)
            bends.prepare(shared(), outputSlot, packet.bend, skin.offset(), geometry.vertices->GetDesc().Width);
        const auto hides = passes::visibility::lookAtOnce(shared(), farthest, hiding, hideWaits,
            {outputSlot, pixels, reverse, packet.view.reset, picking, frame.vp, packet.hidden},
            [&] { return reservePyramid(outputSlot, [&] { return farthest.reserve(shared(), outputSlot, pixels); }); });
        culling = hides.culling;
        if (picking)
            picks.begin(shared(), *packet.store, farthest, {outputSlot, packet.picked, frame.vp, pixels, samples, reverse, hides.seen, 0, hides.looks});
        else if (feed)
            picks.feed(shared(), *feed, outputSlot);
        const bool upscaleForeground = fsr && widths;
        const auto foreground = [&] {
            return passes::temporal::Feedback::foreground(frame, viewWidth, viewHeight,
                                                          !thin.radialCoverage && !effects.continuousLighting);
        };
        auto& list = upscaleForeground ? slot.begin(context, std::array{frame, foreground()}, streams.instances)
                                       : slot.begin(context, frame, streams.instances);
        unsent.list = &list;
        if (effectContext)
            effectContext->open();
        PassTimer::Submission timed(timing, context); // After the wait for this slot, so that its timestamps are available.
        if (fsr) upPart->begin(list);
        if (offscreen)
            views->failed = true; // Cleared once this view is submitted.
        if (pictures)
            pictures.record(shared(), EffectContext::Recorder(list, shared()));
        if (terrainLayers)
            terrainLayers.record(shared(), EffectContext::Recorder(list, shared()));
        // Hidden bindings stay charged as live. Resize refreshes their descriptor
        // prefix too. Only a submitted set can be hidden, so it has no transfer.
        const auto* current = sets && !sets->hidden ? sets->budget.active() : nullptr;
        const auto& active = offscreen ? offscreen->heap : current ? current->heap : heap;
        const UINT around = opened ? openSky.srv : RESERVED; // First descriptor of the environment light for surfaces.
        auto* transfer = sets && sets->budget.pending() ? current->batch->list.Get() : nullptr;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        const auto& timer = offscreen ? targetTimer : timestamps[cursor];
        if (!transfer)
            timer.mark(list, StudioTimestamps::FRAME_START);
#endif
        ID3D12Resource* shade = nullptr; // Cloud shadow.
        passes::volume::Pending gasWork;
        passes::fog::Pending fogWork;
        const auto submittedScene = [&] {
            passes::submitted(slot.serial, gasWork, fogWork);
            openSky.submitted();
        };
        const auto airAddress = [&] { return air.buffer().resource->GetGPUVirtualAddress(); };
        bool deformed = false;
        const bool mirrorActive = packet.mirror.index != UINT32_MAX;
        EffectContext::Source reflectedCamera{}, surfaceCamera{}; // The constants of rhi::Place::mirror and capture.
        const auto base = slot.upload->GetGPUVirtualAddress();
        const EffectContext::Source resolveFrame{.resource = slot.upload};
        const auto instances = base + (upscaleForeground ? 2 : 1) * sizeof(frame);
        if (picking) {
            d3d12::EffectContext::Recorder recorder(list, *effectContext);
            farthest.keep(recorder, outputSlot);
        }
        if (feed) {
            d3d12::EffectContext::Recorder recorder(list, *effectContext);
            picks.record(*effectContext, recorder, *feed, {slot.upload, DXGI_FORMAT_UNKNOWN, instances - base});
        }
        d3d12::DrawSources drawSources{.constants = FRAME, .object = DRAW, .materials = MATERIAL, .beside = MAPS, .slot = d3d12::Geometry::NUMBERS,
                                       .triangles = geometry.ibv, .numbers = geometry.numbersView};
        if (culling) {
            const auto [listed, objects, commands] = hiding.drawn(shared(), outputSlot);
            const UINT size = 4 * packet.hidden.places();
            drawSources.expected = {listed.resource->GetGPUVirtualAddress() + listed.offset, size, 4};
            drawSources.counted = {objects.resource->GetGPUVirtualAddress(), size, 4};
            drawSources.tested = {gatheredDraws.Get(), commands.resource.Get()};
        }
        if (picking) {
            drawSources.collected = {picks.indices.buffer().resource->GetGPUVirtualAddress(), UINT(picks.indices.bytes()), DXGI_FORMAT_R32_UINT};
            drawSources.gathered = {gatheredDraws.Get(), picks.args.buffer().resource.Get()};
        }
        const passes::visibility::Recovery recovery{picking && picks.again(), culling};
        passes::visibility::Rounds rounds(standing, picking ? &packet.picked : nullptr, packet.hidden, scene.draws.size(), recovery);
        bool reflectReady = false; // The reflections of this view can be read.
        bool measured = false;     // The second table holds the distance of the opaque scene.
        bool mirrorMoves = packet.mirror.moving; // Otherwise it holds the motion in the mirror.
        const auto secondTable = [&] {
            return measured ? colour->srv + 1 : reflectReady && mirrorMoves ? reflectBase + 1 : RESERVED;
        };
        d3d12::SceneBindings bindings(list, states.mesh.Get(), drawSources, active, shared().taken());
        bindings.view(INSTANCES, instances);
        if (localData()) {
            bindings.view(LOCALS, localData()->GetGPUVirtualAddress());
            bindings.table(ATLAS, around);
        }
        if (rays) {
            bindings.view(VERTICES, geometry.vertices->GetGPUVirtualAddress());
            bindings.view(INDICES, geometry.indices->GetGPUVirtualAddress());
            bindings.view(OFFSETS, geometry.hitDraws->GetGPUVirtualAddress());
        }
        if (atmosphere)
            bindings.table(ATMOSPHERE, firstMaterial - 1);
        if (rays || colour) // Lobes read the scene copy through MAPS.
            bindings.table(MAPS, rays ? firstMaterial : colour->srv);
        if (states.occlusionField) {
            // Any buffer is valid while the field is off: the shader reads it only with a nonzero strength.
            const auto* const shown = occlusion.current() ? nullptr : occlusion.field(outputSlot);
            bindings.view(states.occlusionField, (shown ? shown->resource : localData())->GetGPUVirtualAddress());
        }
        if (states.reflectTable) {
            bindings.table(states.reflectTable, RESERVED);
            bindings.table(states.reflectTable + 1, RESERVED);
        }
        if (states.pictures)
            bindings.table(states.pictures, pictures.base);
        if (picking) {
            const std::array corners{&picks.drawn, &picks.pool.pages, &picks.pool.tree};
            for (UINT i = 0; i < corners.size(); ++i)
                bindings.view(states.clusterRoot + i, corners[i]->buffer().resource->GetGPUVirtualAddress());
        }
        using Recorder = d3d12::SceneRecorder<>;
        const std::span<const render::Draw> triangles = packet.ranges.empty() ? std::span<const render::Draw>(geometry.draws) : packet.ranges;
        auto* const tested = culling ? &packet.hidden : nullptr;
        const passes::GatheredDraws gathered{standing, unsigned(packet.picked.parts[clusters::PICTURE].bins.size()),
                                             picking ? picks.args.bytes() : 0, own, stand};
        const bool clusterView = effects.finish.debug == int(PictureLayer::clusters);
        // Fills in the bindings of a material.
        const auto fill = [&](const TransportStates::Chosen& programs, unsigned material, bool collected, auto& bound, D3D12_GPU_DESCRIPTOR_HANDLE beside, bool plain) {
            const auto& [set, words] = programs;
            const size_t side = geometry.twoSided.at(material) ? 1 : 0;
            const bool layer = collected && clusterView && set->later;
            const auto& made = (collected ? set->clusters : set->list)[side];
            const auto& program = layer || !made ? states.layer(context, shaderDirectory, *set, side) : made;
            const bool ground = !plain && terrainHost >= 0 && scene.materials[material].shader == terrainHost;
            // Assign the members in place. Copying a temporary causes a store-forwarding stall for every material change.
            bound.program.state = states.upscaleCameras ? states.upscaleCameras->pick(program) : program.Get();
            bound.program.words.cutDone = words.cutDone;
            bound.program.words.points = words.points | (layer ? 2u : 0u);
            bound.table.maps = bindings.at(geometry.materialOffset[material]);
            bound.table.beside = ground ? bindings.at(terrainLayers.first(material)) : beside;
        };
        // `plain`: shadow and outline passes read only the maps of a material.
        using rhi::Look;
        const bool custom = states.routes != 0;
        // Local lights, the built-in point light and body shade raise the register count of every pixel.
        const bool sunOnly = packet.shadeOffset == 0 && !detail::localPages(packet.shadowWords);
        // The shortest programs of a look that this view can use. `shader` is numbered as in detail::LobeRoute.
        const auto programs = [&](Look look, int shader = -1) {
            return states.programs->pick(look, passes::programs::Surface::of({shader, route.host(shader), route.lobed(shader)}),
                                         {.bare = sunOnly, .plain = !reflecting});
        };
        const auto meshBinding = [&] {
            return mr::Binding{cameraInputs(), {geometry.vbv.BufferLocation, geometry.ibv.BufferLocation, instances}};
        };
        const mr::Surfaces materialPass(cameraWork, meshBinding().mesh, scene, states.routes, route, seeing);
        const detail::Holes cutOut(packet.instances, frame);
        passes::scene::Solids solids{materialPass, meshBinding, cutOut, inspect, effects.jointFiltering, states.has(Look::cutSamples)};
        // Below this number of triangles per pixel all surfaces are drawn in the depth prepass. Measured on an RTX 4090.
        // See depthPays().
        using passes::scene::Ahead;
        const passes::scene::Early early{!states.ahead ? Ahead::none : recovery.active() ? Ahead::all : Ahead::cuts, states.ahead ? .75f : 0};
        bool pointsDrawn = false; // The probe light of this view has been evaluated at its light points.
        const auto rtv = [&](UINT i) {
            return offscreen && i >= HDR ? offscreen->rtvs.cpu(i - HDR) : rtvs.cpu(raster->rtv + i);
        };
        // Colour and motion stay render targets from the opaque surfaces to the masks of an upscaler, because effects
        // draw into them in between.
        bool drawing = false;
        const auto turnCamera = [&](bool draws) {
            if (std::exchange(drawing, draws) != draws)
                for (UINT i = HDR; i <= MOTION; ++i)
                    transition(list, *surface(*raster, i, offscreen).Get(), draws ? READ : DRAWING, draws ? DRAWING : READ);
        };
        // `constants`: constant buffer of the view that owns the targets.
        const auto drawSky = [&](D3D12_GPU_VIRTUAL_ADDRESS constants, bool mirrored) {
            if (opened) {
                openSky.draw(list, constants, samples, reverse, mirrored);
            } else {
                d3d12::EffectContext::Scene behind{list, DRAW, MATERIAL, active.gpu(skyMaps)};
                sky.draw(behind, reverse);
            }
        };
        auto* const opaqueStats = stats ? &stats->opaque : nullptr;
        // Binds the indices and widths of the thin draws, or restores those of the scene.
        const auto strips = [&](bool on) {
            if (on)
                list.IASetVertexBuffers(1, 1, &widthView);
            if (splitIndices)
                list.IASetIndexBuffer(on ? &splitView : &geometry.ibv);
        };
        const auto shading = [&]([[maybe_unused]] bool ends) {
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
            timer.mark(list, ends ? StudioTimestamps::SHADE_END : StudioTimestamps::SHADE_START);
#endif
        };
        constexpr auto READABLE = READ | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE; // Resting state of effect images.
        using Loan = passes::scene::Image;
        const auto lend = [&](Loan image, bool written) -> EffectContext::Lent {
            constexpr auto compute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            const auto picture = [&](UINT attachment, D3D12_RESOURCE_STATES rests) {
                return EffectContext::Lent{{surface(*raster, attachment, offscreen)}, rests, READABLE};
            };
            if (!shadowDepth && (image == Loan::pages || image == Loan::pageTable))
                return {};
            switch (image) {
            case Loan::depth: return {EffectContext::depth(depth), D3D12_RESOURCE_STATE_DEPTH_WRITE, READABLE};
            case Loan::colour: return picture(HDR, drawing ? DRAWING : READ);
            case Loan::motion: return picture(MOTION, drawing ? DRAWING : READ);
            case Loan::light: return {{localData()}, EffectContext::RESTS, written ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : EffectContext::RESTS};
            case Loan::sunNormals: return picture(NORMALS, READ);
            case Loan::pages: return {EffectContext::depth(*shadowDepth.Get()), READ, READABLE};
            case Loan::pageTable: return {{localData(), DXGI_FORMAT_UNKNOWN, render::lights::MAX_BYTES}, EffectContext::RESTS, EffectContext::RESTS};
            case Loan::air: return {{air.buffer().resource}, written ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : EffectContext::RESTS,
                                    written ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : EffectContext::RESTS};
            case Loan::fogSamples: return {{air.buffer().resource, DXGI_FORMAT_UNKNOWN, detail::fogSampleOffset}, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                           D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
            case Loan::sky: return opened ? EffectContext::Lent{{&openSky.shares()}, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE} : EffectContext::Lent{};
            case Loan::clouds: return {{shade}, compute, compute};
            case Loan::clearSky: return {{noClouds.resource}, compute, compute};
            case Loan::history: break;
            }
            // FSR writes its picture only after the reflections have read the previous one.
            return fsr ? EffectContext::Lent{{upPart->result()}, READABLE, READABLE} : picture(HISTORY0 + 1 - historyWrite, READ);
        };
        // The steps of passes/*-steps.hpp record through this.
        const auto at = [](const EffectContext::Source& block) { return block.resource->GetGPUVirtualAddress() + block.offset; };
        d3d12::SceneView sceneView(
            {list, drawSources, bindings, geometry}, {triangles, geometry.instanceRuns, tested, nullptr, &gathered, &drawOrder},
            [&](const rhi::Opening& opening) -> d3d12::ScenePlace {
                using enum rhi::Place;
                if (opening.place == mirror)
                    return reflectionView(outputSlot).place(at(reflectedCamera), {packet.mirror.size.x, packet.mirror.size.y}, mixed.clear);
                if (opening.place == sun)
                    return {base,
                            {{{rtvs.cpu(raster->rtv + NORMALS), raster->light[NORMALS].Get(), READ},
                              {rtvs.cpu(raster->rtv + FLUX), raster->light[FLUX].Get(), READ}}},
                            2, dsv.cpu(raster->dsv + 1), {resolution, resolution}};
                d3d12::ScenePlace made{base, {{{rtv(HDR)}, {rtv(MOTION)}}}, 2, offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv),
                                       {packet.temporal.width, packet.temporal.height}, mixed.clear};
                switch (opening.place) {
                case depth: made.count = 0; return made;
                case capture:
                case foreground:
                    for (UINT i = 0; i < 2; ++i)
                        made.colours[i].image = surface(*raster, HDR + i, offscreen).Get(), made.colours[i].rests = READ;
                    if (opening.place == capture)
                        made.constants = at(surfaceCamera);
                    else // At display resolution.
                        made.constants = fsr ? base + sizeof(frame) : base, made.size = {viewWidth, viewHeight};
                    return made;
                case skin:
                    for (UINT i = 0; const auto* const image : {&scatter.lit(outputSlot), &scatter.pigment(outputSlot)}) {
                        context.gpu->CreateRenderTargetView(image->resource.Get(), nullptr, apart.cpu(i)); // The list copies the view.
                        made.colours[made.count++] = {apart.cpu(i++), image->resource.Get(), READABLE, true};
                    }
                    break;
                case masks: made.colours[made.count++].view = upPart->maskView(); break;
                case camera: break;
                default: rhi::unanswered(opening.place);
                }
                turnCamera(true);
                return made;
            },
            [&](Look look, const mr::Program& program, [[maybe_unused]] std::span<const unsigned> run) -> TransportStates::Chosen {
                // Only front surfaces have light points. All others look up the probes themselves. A host shader is told
                // that its cutouts are already resolved.
                const bool behind = look == Look::behind || look == Look::recordBehind, front = pointsDrawn && (behind || look == Look::skin);
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                // Test the final instance values, including edits and emitter metadata.
                const auto* const points = states.programs->find(Look::behind, {}, {.points = true, .bare = true});
                if (front && behind && program.shader < 0 && points && sunOnly && !reflecting && !inspect && frame.reserved[0].x <= 0 &&
                    glm::all(glm::lessThanEqual(glm::vec3(frame.pointIntensity), glm::vec3(0))) &&
                    std::ranges::all_of(run, [&](unsigned id) {
                        // A cluster corner has a hash key rather than a bounded vertex ID.
                        return (!standing.any() || standing.bin(id) == clusters::NONE) &&
                               glm::vec3(packet.instances[id].detail) == glm::vec3(0);
                    }))
                    return {points, {.points = 1}};
#endif
#ifdef RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS
                // This stock blend has no prepass cutout. The second draw word is unused here.
                // Leave the points word zero so ordinary shader variants retain the full lookup.
                if (look == Look::blended && program.shader < 0) {
                    bool fitView = passes::temporal::Feedback::recoversEdges(frame.finishBloom.w);
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                    // Native by request. A reduced view can also rasterize at full size on restart.
                    fitView |= profile.temporalScale == TemporalScale::native && packet.temporal.scale == TemporalScale::native &&
                               packet.temporal.width == viewWidth && packet.temporal.height == viewHeight;
#endif
                    const bool allowFit = pointsDrawn && !inspect && samples == 1 && !reflecting && fitView;
                    return {programs(look), {.cutDone = allowFit ? 4u : 0u}};
                }
#endif
                const auto* set = programs(look, program.shader);
                if (!set && (look == Look::record || look == Look::recordBehind)) // Both write the surface record. The full program also lights it.
                    set = programs(behind ? Look::behind : Look::whole, program.shader);
                return {set, {behind && program.shader >= 0, front}};
            },
            [&](const TransportStates::Chosen& of, unsigned material, bool collected, auto& bound) { fill(of, material, collected, bound, bindings.beside(), false); },
            passes::scene::Lends{*effectContext, mixed.view, resolveFrame, cameraInputs, contactBinding, lend});
        static_assert(passes::scene::SceneView<decltype(sceneView)> && passes::scene::RunsEffects<decltype(sceneView)>);
        const passes::scene::Shaders shaders{scene, custom, effects.disableLobes ? -1 : lobeProgram};
        const passes::scene::Shaders lobed{scene, custom, route};
        [[maybe_unused]] const detail::Holes casterHoles(packet.instances);
        const auto pageView = [&] {
            return d3d12::PageView(
                {list, drawSources, bindings, geometry}, {triangles, geometry.instanceRuns, nullptr, nullptr, &gathered, &drawOrder},
                {shadowDepth.Get(), shadowStill.Get(), pageBarriers},
                [&](const rhi::Opening& opening) -> d3d12::ScenePlace {
                    return {.constants = pageStage->GetGPUVirtualAddress() + opening.change * sizeof(detail::PageFrame), .depth = dsv.cpu(2 + opening.layer), .empty = 0};
                },
                [&](Look look, const mr::Program& program, std::span<const unsigned>) -> TransportStates::Chosen {
                    return {look == Look::marks ? primary.states.programs->find(look, {program.shader}) : programs(look, program.shader)};
                },
                [&](const TransportStates::Chosen& of, unsigned material, bool collected, auto& bound) { fill(of, material, collected, bound, {}, true); },
                [&]([[maybe_unused]] const mr::Program& program, [[maybe_unused]] std::span<const unsigned> run) -> const detail::Holes* {
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                    // Stock psPage only discards below the resolved alpha cutoff. Check every instance before material
                    // batching, including overrides on shared meshes. Cluster draws use their own vertex program. Keep
                    // their usual caster.
                    if (program.shader < 0 && states.has(Look::solidPage) && solidPageInputs && !standing.any() &&
                        std::ranges::all_of(run, [&](unsigned id) { return packet.instances[id].base.a >= 0; }))
                        return &casterHoles;
#endif
                    return nullptr;
                },
                [&](unsigned turn) {
                    EffectContext::Recorder recorder(list, *effectContext);
                    picks.pick(*effectContext, recorder, turn);
                });
        };
        auto* const kept = reflecting ? &reflectionView(outputSlot) : nullptr;
        rhi::Piece<EffectContext> pageTable{};
        if (shadowDepth && localData()) {
            pageTable = {.at = render::lights::MAX_BYTES, .bytes = std::as_bytes(std::span(packet.shadowWords))};
            const Mapping data(*pageStage.Get());
            pageWork.constants<detail::PageFrame>(frame.temporal.z, frame.eyeTime.w, [&](size_t change, const detail::PageFrame& constant) {
                std::memcpy(data.data() + change * sizeof(constant), &constant, sizeof(constant));
            });
        }
        // Transmissive surfaces trace the opaque copy. The resolve writes this image later, and reads only the opposite
        // slot.
        passes::scene::Travel<EffectContext> travel;
        if (reflecting && lobeProgram >= 0)
            travel = {EffectContext::Lent{{fsr ? upPart->result() : surface(*raster, HISTORY0 + historyWrite, offscreen).Get()}, fsr ? READABLE : READ, DRAWING},
                      {.view = fsr ? upPart->resultView() : rtv(HISTORY0 + historyWrite)}, {viewWidth, viewHeight}};
        std::array<EffectContext::Source, 3> trees;
        std::span<const EffectContext::Source> hits;
        const auto before = [&](fo::Step step) {
            switch (step) {
            case fo::bounce: {
                const auto& masks = technique == DiffuseTechnique::hardwareProbes ? packet.probeMasks : packet.masks;
                if (!diffuse.update(list, technique, packet.diffuseReuse, masks, packet.instances, deformed, geometry, trees))
                    return false;
                hits = std::span(trees).first(diffuse.usesHierarchy(technique) ? 3 : 0);
                break;
            }
            case fo::surfaces: {
                if (mirrorActive && !kept->radiance)
                    throw std::logic_error("Missing reflection plane target");
                const auto written = [&](EffectContext::Block& block, const detail::Constants& values) {
                    return effectContext->write(block, std::as_bytes(std::span(&values, 1)), false);
                };
                surfaceCamera = written(kept->surfaces, prepared.front());
                if (mirrorActive)
                    reflectedCamera = written(kept->mirrored, prepared.mirrored(packet.mirror, kept->trace.past));
                break;
            }
            case fo::contacts:
            case fo::rays: shading(false); break;
            case fo::ambient:
            case fo::nextAmbient:
                hits = {};
                if (queryContact) {
                    std::ranges::transform(diffuse.contactScene(geometry), trees.begin(), [](const auto& tree) { return EffectContext::Source{tree}; });
                    hits = trees;
                }
                break;
            case fo::opaque:
                pointsDrawn = atPoints.probes;
                break;
            default: break;
            }
            return true;
        };
        const auto after = [&](fo::Step step) {
            switch (step) {
            case fo::sky:
                shade = openSky.shadow();
                return !fsr || upPart->steps().take(openSky.cloudInputs());
            case fo::air:
            case fo::fog: // The air buffer stays in UNORDERED_ACCESS between the two steps.
                if (breathing)
                    transition(list, *air.buffer().resource.Get(), step == fo::air ? EffectContext::RESTS : D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               step == fo::air ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : EffectContext::RESTS);
                if (step == fo::air)
                    break;
                // Only lighting reads these. The shadow pages, the sun map and the air are written up to this step.
                if (!rays)
                    bindings.table(SUN, raster->srv + NORMALS);
                if (shadowDepth) {
                    bindings.view(PAGE_TABLE, localData()->GetGPUVirtualAddress() + render::lights::MAX_BYTES);
                    bindings.table(DEPTH_PAGES, RESERVED + 1);
                }
                if (states.fogVolume)
                    bindings.view(states.fogVolume, airAddress());
                break;
            case fo::reflections:
                if (kept && packet.mirror.moving)
                    transition(list, *kept->motion.Get(), DRAWING, READ);
                reflectReady = true;
                bindings.table(states.reflectTable, reflectBase);
                bindings.table(states.reflectTable + 1, secondTable());
                break;
            case fo::rays: shared().taken().tables = true; // The ray passes bind their own descriptor heap.
                [[fallthrough]];
            case fo::contacts: shading(true); break;
            case fo::ambient: // Keep the new field out of earlier passes, including the depth prepass.
                if (states.occlusionField)
                    bindings.view(states.occlusionField, occlusion.field(outputSlot)->resource->GetGPUVirtualAddress());
                break;
            case fo::front: return !states.upscaleCameras || states.upscaleCameras->finish();
            case fo::masks:
                turnCamera(false);
                if (kept && packet.mirror.moving)
                    transition(list, *kept->motion.Get(), READ, DRAWING);
                break;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
            // The light phase builds the shadow map or updates the DXR hierarchy.
            case fo::pose: timer.mark(list, StudioTimestamps::LIGHT_START); break;
            case fo::smokeLight: timer.mark(list, StudioTimestamps::SCENE_START); break;
#endif
            default: break;
            }
            return true;
        };
        // Experimental options that reuse a spare word in the constants of an effect.
        const auto adjust = [&]([[maybe_unused]] auto& numbers) {
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
            // Point frames have no occlusion history. Reserve its unused valid bit for this view only.
            if constexpr (std::same_as<decltype(numbers), detail::PointFrame&>)
                if (atPoints.probes && samples == 1 && passes::temporal::Feedback::recoversEdges(frame.finishBloom.w) &&
                    frame.reserved[0].w == 0 && !reflecting)
                    numbers.view.temporal.z = 1;
#endif
#ifdef RAYSYNAPSE_EXPERIMENTAL_CONTACT_REUSE
            // Only a completed probe pass fills the directional point rows. Traced contact
            // never needs the horizon slice count. Reserve a negative value for this draw.
            if constexpr (std::same_as<decltype(numbers), detail::OcclusionFrame&>)
                if (occlusion.pending().traced() && queryContact && atPoints.probes && samples == 1 && !reflecting && numbers.temporal.z > 0 &&
                    frame.temporal.x > 0 && passes::temporal::Feedback::recoversEdges(frame.finishBloom.w) &&
                    packet.temporal.width < viewWidth && packet.temporal.height < viewHeight)
                    numbers.control.x = -1.f;
#endif
        };
        auto maskPlan = passes::bridge::masks(fsr, needColour, opened && pictured && openSky.marched(), smoke.any(), reflecting,
                                              packet.upscale.active == UpscaleActive::dlss);
        fo::Body body{
            .content = fo::Content{
                .now = prepared, .packet = packet, .camera = mixed, .work = cameraWork, .shaders = shaders, .lobed = lobed, .solids = solids,
                .opaque = opaqueDraws, .thin = thin, .overlay = thinOverlay, .blended = packet.transparent, .seeing = seeing, .early = early,
                .capture = {.parts = true, .covers = mr::separateDepth(depths, inspect, effects.jointFiltering), .points = points, .brief = true,
                            .mirror = Ahead::plane, .front = Ahead::cuts},
                .blending = {.counted = inspect, .emitters = states.has(Look::emitter), .halves = states.has(Look::coverage)},
                .late = late, .receivers = receivers, .rounds = rounds, .counts = stats},
            .effects = fo::Effects{
                .settings = effects, .parts = *this, .kept = *this,
                .has = {.lights = bool(localData()), .bounce = technique != DiffuseTechnique::off, .pages = !pageWork.empty(), .sun = !rays},
                .sky = opened ? &openSky : nullptr, .rain = &falling, .picks = picking ? &picks : nullptr,
                .trace = &reflect, .traced = kept ? &kept->trace : nullptr, .turn = historyWrite,
                .smoke = smoke, .gas = gasWork, .mist = fogWork, .bounce = bounceWork,
                .pose = fo::Pose{posed, bending, [&]() -> const EffectContext::Lent& { return tail; },
                                 [&] { return EffectContext::Lent{{geometry.vertices}, drawn, D3D12_RESOURCE_STATE_COPY_DEST}; }},
                .picture = {.view = rtv(HDR)}, .pageTable = pageTable},
            .hooks = fo::Hooks{
                .before = before, .after = after,
                .drawSky = [&](bool mirrored) {
                    drawSky(mirrored ? at(reflectedCamera) : base, mirrored);
                    if (!mirrored) // An open sky binds its own root signature, and fog follows.
                        bindings.bind(base, geometry);
                },
                .strips = strips,
                .pages = [&] {
                    // Pages outlive this view. Cut masks with the original maps so a
                    // monitor feed bound for one target never reaches the shared pool.
                    bindings.tables(offscreen ? heap : active);
                    const auto side = packet.shadowWords.front();
                    viewport(list, side, side);
                    transition(list, *shadowDepth.Get(), READ, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                    auto layers = pageView();
                    static_assert(passes::scene::DrawsPages<decltype(layers)> && passes::scene::KnowsHoles<decltype(layers)>);
                    passes::scene::shadowPages(layers, shaders, pageWork, picking ? &packet.picked : nullptr, &rounds);
                    transition(list, *shadowDepth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, READ);
                    bindings.tables(active);
                },
                .above = [&](const auto&, const EffectContext::Source& page, auto&& draw) {
                    bindings.bind(page.resource->GetGPUVirtualAddress() + page.offset, geometry);
                    auto roofView = pageView();
                    Recorder to(list, drawSources, bindings.carried);
                    draw(roofView, to);
                },
                .mirror = [&](ReflectionPass::Loans& loans) {
                    constexpr auto compute = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                    loans.mirror = {{{kept->radiance}, compute, compute}, {{kept->motion}, DRAWING, compute}, reflectedCamera, {}};
                },
                .clouds = [&] {
                    openSky.over(context, list, {&depth, {rtv(HDR), rtv(MOTION)}, base, airAddress(), samples, reverse}, &slot);
                },
                .reads = [&](const passes::scene::Behind& behind) {
                    if (reflecting)
                        bindings.table(states.reflectTable, behind.glass ? raster->srv + POST_INPUTS + 3 * (1 - historyWrite) + 2 : reflectBase);
                    measured = behind.distance;
                    if (states.reflectTable)
                        bindings.table(states.reflectTable + 1, secondTable());
                },
                .copied = [&] {
                    return tx::Binding{outputSlot, sceneImage(HDR), reinterpret_cast<std::uintptr_t>(colour->picture.colour.resource.Get()),
                                       reinterpret_cast<std::uintptr_t>(colour->picture.distance.resource.Get())};
                },
                .copy = [&](bool distance) { passes::scene::copy(sceneView, sceneCopy, colour->picture, {viewWidth, viewHeight}, travel, distance); },
                .snapshot = [&] {
                    maskPlan.begin(trace.usable, opened && pictured, [&] { upPart->steps().reflections(list, {slot.upload}); },
                                   [&] { (void)upPart->steps().clouds(list, {slot.upload}, packet.view.reset); },
                                   [&] { upPart->steps().snapshot(list, {slot.upload}); });
                },
                .masks = [&] {
                    maskPlan.finish([&] { upPart->steps().composite(list, {slot.upload}); }, [&] { upPart->steps().remember(list, {slot.upload}); },
                                    [&] { upPart->steps().coverage(list, {slot.upload}, smoke); });
                }},
            .own = fo::Own{
                .hits = [&] { return hits; },
                .trees = [&] {
                    if (rays) {
                        rays->setMasks(packet.masks);
                        {
                            const TimedPass pass(list, "Ray tracing structures");
                            rays->update(list, packet.instances, *slot.acceleration.Get(), deformed);
                        }
                        bindings.view(HIERARCHY, rays->address());
                    }
                    if (traced.any()) {
                        const TimedPass pass(list, "Trees for shadow rays");
                        rayShadows.scene.update(list, geometry, tracing);
                    }
                },
                .rays = [&] {
                    rayShadows.record(context, list, outputSlot, flightIndex, depth, *localData().Get(), geometry, active, *rayBatch, rayPlan);
                },
                .posed = [&](bool moved) {
                    deformed = moved;
                    if (!deformed && !skinning.count) // A skipped still pose keeps the resident tail and the current BLAS.
                        deformed = slot.updateVertices(list, geometry, streams.skin);
                    if (deformed)
                        rayShadows.scene.posed();
                },
                .adjust = adjust}};
        if (!fo::record<fo::d3d12>(sceneView, body))
            return false;
        lastPoints = atPoints, lastDiffuseTail = std::max(pointWork.bytes, body.solved);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        timer.mark(list, StudioTimestamps::RESOLVE_START);
#endif
        if (packet.temporal.scale != TemporalScale::off || fsr || spatial)
            viewport(list, viewWidth, viewHeight);
        if (field) {
            EffectContext::Recorder recorder(list, shared());
            field->record(shared(), recorder);
        }
        // Write the inputs of the occlusion test before the list that reads them is submitted. Draws recorded later are
        // not tested.
        const auto closeTest = [&] {
            if (std::exchange(culling, false))
                hiding.close(shared(), packet.hidden);
            rounds.untested();
        };
        if (vendor) {
            closeTest(); // The scene list is submitted before the vendor list. A thin foreground draws after both.
            d3d12::upscale::vendor::Frame input;
            input.presentedFrame = context.vendors()->presentedFrame();
            std::memcpy(input.viewProjection.data(), &frame.vp[0][0], sizeof(float) * 16);
            auto previousVp = packet.view.previousVP;
            if (reverse) {
                detail::Constants previous{};
                previous.vp = previousVp;
                const auto previousPlanes = packet.view.reset || upscale->clipPlanes.x <= 0.f ? packet.clipPlanes : upscale->clipPlanes;
                detail::reverseDepth(previous, previousPlanes);
                previousVp = previous.vp;
            }
            std::memcpy(input.previousViewProjection.data(), &previousVp[0][0], sizeof(float) * 16);
            input.eye = {packet.view.eyeTime.x, packet.view.eyeTime.y, packet.view.eyeTime.z};
            input.jitter = {double(packet.view.jitter.x), double(packet.view.jitter.y)};
            input.previousJitter = {double(packet.view.jitter.x - packet.view.jitter.z), double(packet.view.jitter.y - packet.view.jitter.w)};
            input.nearClip = packet.clipPlanes.x; input.farClip = packet.clipPlanes.y;
            input.verticalFov = 2.f * std::atan(packet.camera.halfExtent().y);
            input.preExposure = frame.reserved[1].x;
            input.milliseconds = float(upscale->sample.elapsed(packet.view.eyeTime.w) * 1000.);
            input.reset = packet.view.reset;
            const auto beforeSerial = context.latest();
            cameraWork.split();
            d3d12::UpscalePart::VendorProgress progress{};
            bool accepted = false;
            try {
                accepted = upPart->evaluateVendor(list, *slot.allocator.Get(), input, resolveFrame, flightIndex, &progress, transfer);
            } catch (...) {
                // Either list may have executed before its fence signal failed.
                // A confirmed scene alone does not release the provider flight.
                if (progress.sceneClosed)
                    submissionFailed = true;
                if (progress.sceneSubmitted)
                    submittedScene();
                if (context.latest() != beforeSerial) slot.serial = context.latest();
                if (progress.sceneClosed) unsent.list = nullptr;
                if (progress.vendorSubmitted) unsent.vendorSubmitted = true;
                if (sets && transfer) {
                    if (progress.transferSubmitted) sets->budget.submitted(cursor);
                    else sets->budget.fail();
                }
                throw;
            }
            if (context.latest() != beforeSerial) slot.serial = context.latest(); // Covers all accepted lists before display recording.
            if (progress.sceneSubmitted)
                submittedScene();
            if (!accepted) {
                const auto failure = upPart->status();
                const unsigned failedProvider = packet.upscale.active == UpscaleActive::dlss ? 0u : 1u;
                upscale->policy.refuse(failedProvider, failure.reason, failure.detail);
                upscale->lastVendorError = failure.reason;
                upscale->lastVendorDetail = failure.detail;
                upscale->lastVendorProvider = failedProvider;
                return false;
            }
            if (transfer) {
                sets->budget.submitted(cursor);
                transfer = nullptr;
            }
            unsent.vendorSubmitted = true;
            // Reset opened a fresh display list. Its state is independent of
            // everything a provider changed on its private list.
            bindings.lost();
            list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        }
        // Offscreen views never touch the swap chain. presentTargets acquires it once per frame.
        const UINT index = offscreen ? 0 : display.acquire();
        auto& target = offscreen ? *offscreen->images[TargetView::COLOR].Get() : display.surface(index);
        const auto delivery = cameraWork.output(cameraInputs(), reinterpret_cast<std::uintptr_t>(&target));
        const auto idle = delivery.presents() ? PRESENTING : READ;
        auto& feedback = *feedbackImage();
        const po::Composition composition(
            {reinterpret_cast<std::uintptr_t>(&target), {viewWidth, viewHeight},
             std::uint32_t(finishing.hdr ? HDR_FORMAT : OUTPUT_FORMAT), finishing.hdr, finishing.hdr ? hdrScale() : 0.f},
            delivery.presents(), delivery.bind(reinterpret_cast<std::uintptr_t>(&feedback)),
            reinterpret_cast<std::uintptr_t>(linearImage), {thinOverlay, raining, defocused, delivery.linear});
        transition(list, target, idle, DRAWING);
        const auto shown = offscreen ? offscreen->rtvs.cpu(TargetView::COLOR) : rtvs.cpu(index);
        const auto resolving = po::resolve(bool(field), effects.resolve.enabled);
        const auto picture = delivery.linear ? linearTarget : shown, past = rtv(HISTORY0 + historyWrite);
        const EffectContext::Lent result{{&feedback}, READ, READABLE};
        // The buffer that is read is promoted implicitly. The written one returns to COMMON before the next frame reads
        // it.
        const auto detail = [&](UINT of) -> EffectContext::Source { return {states.detailed ? (detailPair.bytes ? detailPair : noDetail).data[of].Get() : nullptr}; };
        passes::temporal::Sample currentSample;
        po::picture(
            sceneView,
            po::Screen{
                .steps = composition,
                .way = {.turn = historyWrite, .size = {viewWidth, viewHeight}, .resolve = delivery.resolve,
                        .into = delivery.linear ? passes::resolve::Into::linear : passes::resolve::Into::display, .hosted = resolving != po::Resolve::stock,
                        .linear = delivery.linear, .detail = states.detailed},
                .parts = *this, .kept = *this, .stock = states.post.get(), .rain = &falling, .drops = airPlan.work.drops, .lens = effects.finish,
                .resolved = EffectContext::Target{.view = picture, .second = past},
                .over = EffectContext::Target{.view = picture},
                .mapped = EffectContext::Target{.view = shown},
                .linear = EffectContext::Lent{{linearImage}, DRAWING, READABLE},
                .result = result,
                .frame = EffectContext::Source{.resource = slot.upload},
                .foreground = EffectContext::Source{.resource = slot.upload, .offset = fsr ? sizeof(frame) : 0},
                .atmosphere = EffectContext::Source{atmosphere},
                .prior = detail(1 - historyWrite),
                .next = EffectContext::Lent{detail(historyWrite), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
                .turn = [&](po::Turn to) {
                    const bool linear = to == po::Turn::drawLinear || to == po::Turn::readLinear, draws = to == po::Turn::drawLinear || to == po::Turn::drawHistory;
                    const auto rests = linear ? READABLE : READ;
                    transition(list, linear ? *linearImage : feedback, draws ? rests : DRAWING, draws ? DRAWING : rests);
                },
                .upscale = [&](const EffectContext::Source& exposure) {
                    if (delivery.resolve == mx::Resolve::spatial)
                        return upPart->spatial(list, packet.upscale.render, packet.upscale.output, resolveFrame, picture, linear, exposure);
                    const auto render = packet.upscale.render;
                    currentSample = passes::temporal::Sample::from(glm::vec2(packet.view.jitter), render.width, render.height,
                                                                  packet.view.eyeTime.w, frame.reserved[1].x);
                    const auto c = passes::temporal::camera(currentSample, upscale->sample, packet.clipPlanes,
                        packet.camera.halfExtent(), packet.upscalePhaseCount, reverse, packet.view.reset);
                    unsent.upscaleTicket = upPart->encode(list, c, resolveFrame, picture, linear, exposure);
                    // The result rests readable for every stage between frames. Existing
                    // depth consumers below enter and leave pixel-read state.
                    transition(list, feedback, READABLE, READ);
                },
                .thin = [&] {
                    // The camera sources are no longer read. Reuse the full allocation for the unjittered foreground and
                    // its independent depth/motion.
                    bindings.lost(); // The vendor resolve replaced them.
                    mirrorMoves = false;
                    if (states.reflectTable)
                        bindings.table(states.reflectTable + 1, secondTable());
                    if (fsr && states.upscaleCameras)
                        states.upscaleCameras->begin(false);
                    passes::scene::foreground(sceneView, thin, opaqueStats, strips);
                },
                .told = [&] {
                    return po::resolveFrame(frame, lights.ambient, effects.resolve, packet.field, field ? field->program : FieldProgram{});
                },
                .shown = EffectContext::Target{.view = shown},
                .overlays = overlays, .outline = packet.outline, .motion = {frame.temporal.z, frame.eyeTime.w}, .white = composition.target.scale,
                .bind = [&](auto&, const EffectContext::Source& page) {
                    bindings.lost(); // The resolve replaced them.
                    bindings.bind(page.resource->GetGPUVirtualAddress() + page.offset, geometry);
                },
                .emit = [&](auto&, auto shapes) {
                    auto marked = pageView();
                    Recorder to(list, drawSources, bindings.carried);
                    passes::scene::shapes(marked, to, shaders, shapes);
                },
                .window = [&] { return EffectContext::Target{.view = rtvs.cpu(index)}; },
                .host = [&] {
                    const TimedPass pass(list, "Last pass");
                    const auto output = rtvs.cpu(index);
                    viewport(list, width, height);
                    list.OMSetRenderTargets(1, &output, FALSE, nullptr);
                    effects.lastPass->draw(composition.target.host(
                        LastPass::Frame{.device = context.gpu.Get(), .queue = context.queue.Get(), .list = &list}));
                },
#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE
                .own = [&] {
                    if (revisit && passes::temporal::Feedback::recoversEdges(frame.finishBloom.w) && frame.temporal.x > 0) {
                        ID3D12DescriptorHeap* const heaps[] = {active.get()};
                        list.SetDescriptorHeaps(1, heaps);
                        const auto& settings = mapping.settings(outputSlot);
                        if (adaptive.revisit(list, settings, base, active.gpu(raster->srv + POST_INPUTS + 3 * historyWrite),
                                             active.gpu(raster->srv + POST_INPUTS + 3 * (1 - historyWrite) + 2),
                                             {surface(*raster, HDR, offscreen).Get(), surface(*raster, MOTION, offscreen).Get(),
                                              surface(*raster, HISTORY0 + 1 - historyWrite, offscreen).Get(), &feedback}))
                            return adaptive.show(list, settings, shown), true;
                    }
                    return false;
                },
#endif
            });
        if (fsr)
            transition(list, feedback, READ, READABLE);
        transition(list, target, DRAWING, idle);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        timer.mark(list, StudioTimestamps::FRAME_END);
#endif
        timed.close(list);
        cameraWork.seal(true);
        try {
            closeTest();
            unsent.sent = true; // A failure from here on leaves the submission state unknown and ends the pipeline.
            if (transfer) {
                slot.serial = context.submit(*transfer);
            }
            slot.serial = context.submit(list);
            submittedScene();
            passes::deform::submitted(posing, offscreen != nullptr, skin, poseOwner);
            // A vendor prefix alone does not advance this camera or its motion.
            if (occlusion.ready())
                occlusion.submitted(outputSlot, occluder);
            passes::submitted(slot.serial, mapping, effectContext, pictures, terrainLayers, overlays.hud ? &hudPass : nullptr, field);
            if (unsent.upscaleTicket.value) {
                upPart->submitted(unsent.upscaleTicket);
                unsent.upscaleTicket = {};
                upscale->sample = currentSample;
                submittedBytes = upPart->status().bytes;
            }
            if (vendor) {
                upPart->submitted({});
                upscale->sample = currentSample;
                upscale->clipPlanes = packet.clipPlanes;
                submittedBytes = upPart->bytes();
            }
            timed.sent(slot.serial);
            if (feed)
                picks.submitted(*effectContext, *feed);
            lightBuffer.submitted(*effectContext);
            diffuse.submitted(technique, slot.serial, deformed);
            rayShadows.scene.submitted(context, slot.serial);
            lastRays.triangles = rayShadows.scene.triangles(), lastRays.bytes = rayShadows.scene.bytes();
            if (sets)
                sets->budget.submitted(cursor);
        } catch (...) {
            // A failed Signal may follow ExecuteCommandLists. Never recycle
            // this generation through an older fence after that point.
            if (sets)
                sets->budget.fail();
            submissionFailed = true;
            throw;
        }
        if (reflect.ready() && profile.screenReflections)
            reflect.submitted(reflectionView(outputSlot).trace, trace);
        detailPair.written |= readsDetail;
        if (!delivery.presents()) {
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
            measureTarget(slot.serial, false);
#endif
            offscreen->cursor = (offscreen->cursor + 1) % offscreen->flights.size();
            offscreen->write = 1 - offscreen->write;
            context.diagnostics();
            views->drawn[packet.target] = 1;
            views->failed = false;
            return true;
        }
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        lastTargetSerial = 0;
        lastComposition = std::exchange(targetSum, {}); // The render targets of this window frame.
#endif
        cursor = (cursor + 1) % slots.size();
        write = 1 - write;
        display.present(context, vsync);
        context.diagnostics();
        rendered = true;
        return true;
    }
    // Interface that pipeline-calls.hpp requires.
    static constexpr std::uint64_t MORE_COPIES = d3d12::FRAME_COUNT - 1;
    decltype(auto) run(auto&& work) { return work(); } // The context records a lost device itself.
    const std::string& adapterName() const { return context.name; }
    std::optional<LostDevice> lostDevice() const { return context.lost(); }
    void lose() { context.gpu->RemoveDevice(); }
    render::MemoryReport memory() const { return context.memory(); }
    double allocated() const { return double(context.allocated()); }
    std::optional<std::uint64_t> headroom() const noexcept { return localHeadroom(); }
    static DeviceLimits largest() noexcept { return {UINT32_MAX, UINT32_MAX, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION}; } // D3D12_VERTEX_BUFFER_VIEW::SizeInBytes has 32 bits.
    ProgramState programs() const {
        ProgramState result;
        const auto* first = primary.states.upscaleCameras.get();
        const auto* second = alternate ? alternate->states.upscaleCameras.get() : nullptr;
        for (const auto* camera : {first, second == first ? nullptr : second}) if (camera) {
            const auto counts = camera->stats();
            result.compiling += counts.requested - counts.ready - counts.failed;
            result.refused += counts.failed;
            if (result.reason.empty() && counts.failed) result.reason = camera->detail();
        }
        return result;
    }
    unsigned compiling() const { return programs().compiling; }
    TextureStats textureStats() const {
        auto stats = geometry.textureStats();
        stats.anisotropy = context.anisotropy;
        return stats;
    }
    auto formats() const { return geometry.formats(); }
    const OutputState& outputState() const { return state; }
    bool traces() const { return bool(rays); }
    bool raysReady() const { return rayShadows.created() && !rayShadows.scene.resting(); }
    static bool coatMapsLimited() noexcept { return false; } // The material table holds every map.
    const d3d12::OpenSkyPass* clouds() const { return &openSky; }
    const detail::ThinDraws& thinDraws() const { return thin; }
    std::pair<std::uint64_t, bool> shownHistory() const { return {submittedBytes, submittedFiner}; }
    std::optional<ExposureReading> reading(unsigned slot) { return mapping.ready() ? mapping.latest(*effectContext, slot) : std::nullopt; }
    void evaluate(const Output& next) {
        const auto before = std::exchange(request, next);
        try {
            evaluate();
        } catch (...) {
            request = before; // The window still shows the old output.
            throw;
        }
    }
    bool stopped() const noexcept { return context.stopped(); }
    auto& terrain() { return requireUsable(), terrainLayers; }
    auto& hostPictures() { return pictures; }
    auto& clusters() { return picks; }
    auto* fieldToRead() { return field.get(); }
    // The fence of a removed device reports every value as complete.
    void openFieldRead() { d3d12::check(context.gpu->GetDeviceRemovedReason(), "Graphics device lost during field readback"); }
};

Pipeline::Pipeline(render::Scene& scene, const Config& config, Quality quality)
    : upscaleRequestedSamples(quality.sceneSamples),
      upscalePreparedOffRaster(detail::startRaster(detail::prepareQuality(quality, scene.thin.empty()))),
      impl_(std::make_unique<Impl>(scene, config, quality)), renderer(scene), width(config.width),
      height(config.height), bendSize(quality.computeBend ? impl_->skin.bindPose().size() : 0),
      photometric(quality.photometric) {
    adopt(quality);
    initShadows(scene, quality);
    simpleLobes = config.softwareAdapter && quality.lobes && pageCount != 0;
    if (simpleLobes)
        render::writeLog(render::LogLevel::warning, "gpu",
                         "The software adapter cannot draw material lobes together with shadow pages. Skin, glass, cloth, hair and lacquer draw as plain surfaces. "
                         "See Pipeline::plainLobes.");
    geometryReason = impl_->clusterReason;
    cullingAsked = impl_->hiding.ready();
    if (!cullingAsked)
        cullingReason = impl_->cullingReason;
    if (impl_->clusterStore) {
        clusterStore = &*impl_->clusterStore;
    }
    solidWidths = impl_->thin.solidFallback;
    radialWidths = impl_->thin.radialCoverage;
    stripWidths = impl_->thin.active;
    renderer.output().motion.configure(impl_->moving, scene.draws.size());
    lobedHosts = impl_->lobedHosts;
    if (tracing())
        renderer.output().masks.resize(scene.draws.size());
    initializeUpscale(quality, !impl_->seeing.empty());
}
void Pipeline::chargeViewStorage(RasterStorage& storage) const noexcept {
    storage.histories += impl_->temporal.bytes;
    storage.window += impl_->scatter.bytes(0) + impl_->outlines.bytes();
    if (impl_->views)
        for (UINT i = 0; i < impl_->views->targets.size(); ++i)
            storage.targets += impl_->views->targets[i].temporal.bytes + impl_->scatter.bytes(1 + i);
    if (impl_->upscalePrepared) {
        // The shared estimate includes stock RGB/depth histories. FSR owns the
        // replacement instead; count each view's actual graph and retirement.
        if (!impl_->stockImage(0, 0))
            storage.histories -= std::min(storage.histories, std::uint64_t(width) * height * 16);
        if (impl_->views) for (UINT i = 0; i < impl_->views->targets.size(); ++i) {
            const auto& view = impl_->views->targets[i];
            if (!view.images[d3d12::TargetView::HISTORY0])
                storage.targets -= std::min(storage.targets, std::uint64_t(view.shape.width) * view.shape.height * 16);
        }
        for (auto& view : impl_->upscales) if (view.part) storage.histories += view.part->bytes();
    }
}
upscaling::Choice Pipeline::prepareUpscale(unsigned target, upscaling::PlanInput input, upscaling::View& owner) {
    using Part = d3d12::UpscalePart;
    using Status = Part::Status;
    auto& p = *impl_;
    const unsigned slot = target == UINT32_MAX ? 0 : target + 1;
    if (p.upscales.size() <= slot) p.upscales.resize(slot + 1);
    // Allocations, descriptors and fences of one view. UpscalePolicy decides.
    struct Host final : passes::temporal::UpscaleHost {
        Pipeline& pipeline;
        Impl& p;
        Impl::UpscaleView& view;
        const unsigned slot;
        const upscaling::Extent size;
        d3d12::TargetView* const offscreen;
        const d3d12::Resource &color, &motion, &depth, &reflection;
        Status status;
        std::string waiting; // Why this view waits for its previous submission.

        Host(Pipeline& owner, unsigned index, upscaling::Extent output)
            : pipeline(owner), p(*owner.impl_), view(p.upscales[index]), slot(index), size(output),
              offscreen(index ? &p.views->targets.at(index - 1) : nullptr),
              color(Impl::surface(*p.raster, d3d12::HDR, offscreen)), motion(Impl::surface(*p.raster, d3d12::MOTION, offscreen)),
              depth(offscreen ? offscreen->images[d3d12::TargetView::DEPTH] : p.raster->window.depth),
              reflection(p.reflectionView(index).trace.result.resource) {}

        void releaseUpscaleInputs() {
            view.reflectionHistory = nullptr;
            // The bridge and raster own the images that these bind through their submission fences.
            p.unbindResolve(slot);
            if (p.focus.ready())
                p.focus.forget(slot);
            p.outlines.forget(slot);
            p.debugShapes.forget(slot);
            if (p.mapping.ready())
                p.mapping.unbind(slot);
            p.falling.unbind(slot);
        }
        void edited(bool) override {
            view.clipPlanes = {};
            releaseUpscaleInputs();
            if (view.part) {
                // Keep accepted scene bindings across a mode edit, but retry a
                // refused spatial table at this explicit recovery boundary.
                if (!view.part->status().spatialReady) view.inputColor.Reset();
                view.part->release();
            }
            if (auto* camera = p.raster->states.upscaleCameras.get()) camera->retryFailed();
        }
        Offer open() override {
            if (!view.part && d3d12::makeUpscale) {
                if (!p.upscaleShared)
                    p.upscaleShared = d3d12::makeUpscale(p.context, p.shared(), p.shaderDirectory, pipeline.photometric);
                view.part = p.upscaleShared->makeView();
            }
            Offer offer{.tier = UpscaleFormatTier::narrow, .linked = d3d12::makeUpscale != nullptr,
                        .temporal = pipeline.reconstruction ? UpscaleReason::none : UpscaleReason::notPrepared,
                        .history = p.profile.temporalHistory, .restores = p.profile.temporalScale != TemporalScale::off,
                        .historyLimit = p.historyLimit(), .unit = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT};
            offer.limits.textureDimension2D = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
            offer.limits.invocations = offer.limits.workgroupSizeX = D3D12_CS_THREAD_GROUP_MAX_THREADS_PER_GROUP;
            offer.limits.workgroupStorage = D3D12_CS_TGSM_REGISTER_COUNT * 4;
            return offer;
        }
        // A technique that a graphics vendor supplies answers here, before the
        // built-in FSR. A request for `fsr` never reaches it: see upscaling::choose.
        void vendors(UpscaleSupport& support, bool edited, bool fresh) override {
            if (fresh) {
#if defined(RAYSYNAPSE_ENABLE_STREAMLINE)
                upscaling::decline(support.dlss, UpscaleReason::notPrepared, "Config.vendorUpscaling.nvidiaRuntime is empty");
#else
                upscaling::decline(support.dlss, UpscaleReason::notBuilt);
#endif
#if defined(RAYSYNAPSE_ENABLE_FSR_SIGNED)
                upscaling::decline(support.fsrRuntime, UpscaleReason::notPrepared, "Config.vendorUpscaling.amdRuntime is empty");
#else
                upscaling::decline(support.fsrRuntime, UpscaleReason::notBuilt);
#endif
            }
            auto* vendors = p.context.vendors();
            if (!vendors) return;
            const auto querySize = d3d12::upscale::vendor::Size{size.width, size.height};
            if (edited) {
                support.dlss = vendors->query(true, querySize);
                support.fsrRuntime = vendors->query(false, querySize);
            }
            if (const auto* refusal = vendors->refusal(true)) support.dlss = *refusal;
            if (const auto* refusal = vendors->refusal(false)) support.fsrRuntime = *refusal;
            if (view.part) if (const auto* selected = view.part->vendorSelection()) {
                auto& available = selected->provider == UpscaleActive::dlss ? support.dlss : support.fsrRuntime;
                if (available.available) { available.provider = selected->provider; available.providerVersion = selected->version; }
            }
        }
        bool refresh(bool off) override {
            const bool single = !off && p.raster->profile.sceneSamples == 1;
            const bool replaced = view.part && (single ? view.inputColor.Get() != color.Get() || view.inputReflection.Get() != reflection.Get() : bool(view.inputColor));
            if (replaced) {
                Part::Inputs scene;
                if (single) {
                    const auto made = depth->GetDesc();
                    scene = {{color}, {motion}, d3d12::EffectContext::depth(*depth.Get()), {reflection}, {UINT(made.Width), made.Height}};
                }
                releaseUpscaleInputs();
                view.part->prepareSpatial(scene);
                view.inputColor = single ? color : d3d12::Resource{};
                view.inputReflection = single ? reflection : d3d12::Resource{};
            }
            if (view.part) status = view.part->status();
            if (status.state == Status::State::failed && status.provider == UpscaleActive::off)
                view.policy.refuse(2, status.reason, status.detail);
            if (auto* camera = p.raster->states.upscaleCameras.get()) {
                camera->begin(false); // Collect completed background camera compilation before choosing.
                if (camera->reason() == UpscaleReason::deviceLost) {
                    if (auto lost = p.context.lost()) throw DeviceLost(std::move(*lost));
                    throw std::runtime_error("The graphics device stopped while preparing an upscaling camera program");
                }
                if (camera->reason() != UpscaleReason::none) view.policy.refuseAll(camera->reason(), std::string(camera->detail()));
            }
            return replaced;
        }
        // A view releases all its memory before its replacement is allocated, once its fence has completed.
        Memory memory() override {
            std::uint64_t total = 0, cachedVendorBytes = 0;
            for (unsigned i = 0; i != 1 + (p.views ? p.views->targets.size() : 0); ++i) total += p.stockBytes(i);
            for (auto& prepared : p.upscales) if (prepared.part) {
                total += prepared.part->bytes();
                cachedVendorBytes += prepared.part->vendorBytes();
            }
            if (auto* vendors = p.context.vendors())
                total = total - std::min(total, cachedVendorBytes) + vendors->bytes(true) + vendors->bytes(false);
            const auto own = p.stockBytes(slot) + status.bytes;
            return {.live = total, .own = own, .released = own, .stock = p.stockColorBytes(slot)};
        }
        std::optional<detail::GpuMemory> card() override { return p.card(); }

        // Once per attachment generation, after every reader of the old descriptors has finished.
        void prepareEffects() {
            if (p.profile.screenReflections && view.reflectionHistory != view.part->result()) {
                // The trace references its input picture. Retain it until every reader has finished.
                if (!p.context.finished(p.viewFence(slot))) {
                    status.state = Status::State::preparing;
                    waiting = "Waiting for the previous view before preparing reflection history";
                } else {
                    p.reflectionView(slot).trace.release();
                    if (offscreen) p.postViews(*p.raster, offscreen->heap, offscreen);
                    else {
                        p.postViews(*p.raster, p.heap);
                        if (p.sets && p.sets->budget.active()) p.postViews(*p.raster, p.sets->budget.active()->heap);
                    }
                    view.reflectionHistory = view.part->result();
                }
            }
            if (status.state == Status::State::ready && p.atmosphere) {
                try {
                    p.sky.createAtmosphere(p.shared(), {p.primary.states.mesh.Get()});
                } catch (const DeviceLost&) { throw; }
                  catch (const std::exception& e) {
                    status.state = Status::State::failed;
                    status.reason = UpscaleReason::programMissing;
                    status.detail = e.what();
                }
            }
        }
        Answer finish(const char* unfinished) {
            if (status.state == Status::State::ready) prepareEffects();
            switch (status.state) {
            case Status::State::ready: return {};
            case Status::State::failed: return {Answer::State::refused, status.reason, status.detail};
            default: return {Answer::State::hold, UpscaleReason::none, waiting.empty() ? unfinished : waiting};
            }
        }
        Answer attempt(upscaling::Choice& choice, const upscaling::PlanInput& input) override {
            if (!view.part) return {Answer::State::refused, UpscaleReason::notBuilt, {}};
            if (choice.active != UpscaleActive::fsr31) return attemptVendor(choice, input);
            if (!p.releaseStock(slot))
                return {Answer::State::hold, UpscaleReason::none, "Waiting for the previous view before releasing reconstruction histories"};
            view.part->prepare(choice.render, choice.output, input.availableBytes, input.compositeSnapshot);
            status = view.part->status();
            if (status.state == Status::State::ready && (status.render != choice.render || status.output != choice.output))
                status.state = Status::State::preparing;
            return finish("Waiting for the previous view before preparing FSR");
        }
        // Resolve the requested provider before the scene chooses its viewport.
        // AMD can name its implementation only after creating this view's context.
        Answer attemptVendor(upscaling::Choice& choice, const upscaling::PlanInput& input) {
            auto& vendors = *p.context.vendors();
            const bool nvidia = choice.active == UpscaleActive::dlss;
            auto* adapter = nvidia ? vendors.dlss() : vendors.amd();
            if (nvidia && !vendors.canAcquireDlssToken(slot == 0)) {
                if (slot != 0)
                    return {Answer::State::hold, UpscaleReason::none, "Waiting for window presentation before acquiring another DLSS frame token"};
                return {Answer::State::refused, UpscaleReason::limits, {}, true};
            }
            constexpr const char* unfinished = "Waiting for the previous view before preparing its vendor feature";
            if (!p.releaseStock(slot) || !adapter) return {Answer::State::hold, UpscaleReason::none, unfinished};
            // The vendor library accounts for all views together. Its limit is what it holds and what is left for optional parts,
            // or what the other allocations leave of the fixed budget.
            const auto allowance = [&](std::uint64_t others) {
                if (const auto known = p.card())
                    return vendors.bytes(true) + vendors.bytes(false) + std::max(known->spare(), input.availableBytes);
                return upscaling::combinedBudget - std::min(upscaling::combinedBudget, others);
            };
            const auto nonVendor = [&] {
                const auto all = memory().live, vendorBytes = vendors.bytes(true) + vendors.bytes(false);
                return all - std::min(all, vendorBytes);
            };
            const auto ownNonVendor = [&] {
                return p.stockBytes(slot) + (status.bytes - std::min(status.bytes, view.part->vendorBytes()));
            };
            const auto before = nonVendor(), otherNonVendor = before - std::min(before, ownNonVendor());
            vendors.memoryLimit(allowance(otherNonVendor));
            view.part->prepareVendor(*adapter, {{choice.output.width, choice.output.height}, input.request->mode,
                p.reverse ? d3d12::upscale::vendor::Depth::reversed : d3d12::upscale::vendor::Depth::standard}, input.availableBytes, input.compositeSnapshot);
            status = view.part->status();
            // prepareVendor constrains admission to one view's allowance. Restore the aggregate
            // allowance so lazy DLSS allocations across views can use the combined budget.
            const auto nonVendorAfter = otherNonVendor + ownNonVendor();
            vendors.memoryLimit(allowance(nonVendorAfter));
            const auto* selected = view.part->vendorSelection();
            if (status.state == Status::State::ready && !selected) status.state = Status::State::preparing;
            auto answer = finish(unfinished);
            if (answer.state == Answer::State::ready) {
                view.policy.provided(nvidia ? 0 : 1, selected->provider, selected->version);
                choice.active = selected->provider; choice.providerPending = false; choice.draw = true;
                choice.render = {selected->render.width, selected->render.height};
            }
            return answer;
        }

        Live live() override {
            return {.pictures = p.stockImage(slot, 0) && p.stockImage(slot, 1), .fields = p.stockDetail(slot).bytes != 0,
                    .filter = status.spatialReady, .busy = !p.context.finished(p.viewFence(slot))};
        }
        std::uint64_t pictureBytes() override { return 2 * p.stockPicture(size); }
        Answer restore(const Wanted& wanted) override { return p.restoreStock(slot, size, wanted); }
        void release() override {
            releaseUpscaleInputs();
            if (view.part) {
                view.part->release();
                status = view.part->status();
            }
        }
        std::uint64_t bytes() override { return p.stockBytes(slot) + status.bytes; }
    } host(*this, slot, input.output);
    return host.view.policy.prepare(std::move(input), owner, host);
}
void Pipeline::finishVendorFrame() noexcept {
    if (impl_)
        if (auto* vendors = impl_->context.vendors())
            vendors->advanceFrame();
}
bool Pipeline::switchRaster(bool wait) {
    if (direct.upscale)
        impl_->sampleSwitch.ask({{width, height}, direct.upscale->edits, targetTries, viewSet});
    if (impl_->switchRaster(wait))
        return true;
    if (direct.upscale)
        impl_->sampleSwitch.report(direct.upscale->state);
    return false;
}
bool Pipeline::selectResidentMaps(bool enabled) {
    auto& sets = *impl_->sets;
    if (sets.budget.failed())
        throw std::logic_error("Recreate the pipeline after a failed submission");
    if (sets.budget.pending())
        return false;
    sets.hidden = !enabled;
    return true;
}
std::uint64_t Pipeline::layTerrain(unsigned material, unsigned slot, const detail::TerrainPack& pack) {
    auto& impl = *impl_;
    impl.requireUsable();
    const auto bytes = impl.terrainLayers.place(impl.shared(), material, slot, pack);
    impl.terrainLayers.views(*impl.context.gpu.Get(), impl.shared(), impl.heap);
    if (impl.views)
        for (auto& target : impl.views->targets)
            impl.terrainLayers.views(*impl.context.gpu.Get(), impl.shared(), target.heap);
    impl.context.diagnostics();
    return bytes;
}
const char* Pipeline::geometryWaits(unsigned slot, glm::uvec2 pixels, std::uint64_t detail, std::size_t objects, bool early) {
    auto& my = *impl_;
    const auto fit = my.reservePyramid(slot, [&] { return my.picks.reserve(my.shared(), my.farthest, slot, *my.clusterStore, pixels, detail, objects, early); });
    geometryStale |= my.picks.widened();
    return fit == rhi::Fit::yes ? nullptr : clusters::SHORT;
}
bool Pipeline::geometryBegun() const { return impl_->picks.begun(); }
const char* Pipeline::cullingWaits(unsigned slot) {
    if (const auto* const wait = impl_->hideWaits.of(slot).next())
        return wait;
    impl_->farthest.retry(), impl_->hiding.retry();
    return nullptr;
}
void Pipeline::configureTargets(std::span<const RenderTarget> list) {
    auto& p = *impl_;
    const bool retire = upscaleInitial && !list.empty() && p.alternate;
    const bool switched = retire && p.raster == p.alternate.get();
    if (switched) {
        std::swap(p.primary, *p.alternate);
        p.raster = &p.primary;
    }
    try {
        p.configureTargets(list);
    } catch (...) {
        if (switched) {
            std::swap(p.primary, *p.alternate);
            p.raster = p.alternate.get();
        }
        throw;
    }
    // configureTargets has drained every command that can read the spare.
    if (retire) p.alternate.reset();
    // configureTargets has drained old generations. No provider/history may
    // survive at the same numeric slot when it is given to another camera.
    if (!p.upscales.empty()) p.upscales.resize(1);
}
bool Pipeline::resizePages(unsigned count, unsigned side, bool optional) {
    return impl_->resizePages(count, side, optional);
}
bool Pipeline::prepareDetail(unsigned target) {
    const auto& configured = impl_->views;
    if (target == UINT32_MAX)
        return impl_->prepareDetail(0);
    return configured && target < configured->targets.size() && impl_->prepareDetail(target + 1);
}
void Pipeline::returnMirror(unsigned target) {
    impl_->returnMirror(target == UINT32_MAX ? 0 : target + 1);
}
bool Pipeline::mirrorAvailable(unsigned target) const noexcept {
    if (target == UINT32_MAX)
        return impl_->windowReflection.radiance != nullptr;
    const auto& configured = impl_->views;
    return configured && target < configured->targets.size() &&
           configured->targets[target].reflection.radiance != nullptr;
}
std::uint64_t Pipeline::targetStorage(unsigned index) const noexcept {
    const auto& configured = impl_->views;
    if (!configured || index >= configured->targets.size()) return 0;
    const auto part = index + 1 < impl_->upscales.size() ? impl_->upscales[index + 1].part.get() : nullptr;
    return configured->targets[index].residentBytes() + impl_->scatter.bytes(1 + index) + (part ? part->bytes() : 0);
}
void Pipeline::resize(unsigned w, unsigned h) {
    const bool changes = w != width || h != height;
    if (changes && impl_->request.hdr == Hdr::available)
        impl_->evaluate(); // A resize often follows a move to another display. A refusal leaves the old size, as below.
    impl_->resize(w, h);
    if (changes)
        reset();
    width = w;
    height = h;
}
passes::Submission Pipeline::encodeView(const Packet& packet, const Lighting& light, const Effects& effects,
                                        unsigned slot, FrameStats::Totals* stats) {
    using Pending = passes::Submission::Pending;
    if (!impl_->record(packet, light, effects, stats)) {
        const auto* failed = packet.upscalePrepared && slot < impl_->upscales.size() ? &impl_->upscales[slot] : nullptr;
        if (failed && failed->lastVendorError != UpscaleReason::none)
            return Pending{failed->lastVendorProvider == 0 ? Pending::Source::dlss : Pending::Source::fsrRuntime,
                           failed->lastVendorError, failed->lastVendorDetail};
        if (packet.upscalePrepared && impl_->raster->states.upscaleCameras) {
            const auto& camera = *impl_->raster->states.upscaleCameras;
            return Pending{Pending::Source::camera, camera.reason(),
                           camera.reason() == UpscaleReason::none
                               ? "The graphics driver is compiling the camera programs for this view" : camera.detail()};
        }
        return Pending{};
    }
    const auto& sky = impl_->openSky;
    return passes::Submission::Picture{
        .diffuse = packet.diffuseOffset ? impl_->diffuse.active() : DiffuseTechnique::off,
        .diffuseBytes = impl_->diffuse.bytes() + impl_->lastDiffuseTail,
        .points = impl_->lastPoints,
        .contact = impl_->lastContact,
        .lamps = impl_->lastContactLamps,
        .outlined = impl_->lastOutlined,
        .rays = impl_->lastRays,
        .scatter = impl_->lastScatter,
        .layer = PictureLayer(effects.finish.debug),
        .volumeScale = impl_->smoke.drawnScale(),
        .volumeBytes = impl_->volumes.ready() ? impl_->volumes.bytes() : 0,
        .weatherBytes = impl_->falling.memory(),
        .sky = {sky.memory(), float(sky.age()), sky.waits(), sky.cloudy(), sky.fault()}};
}
void Pipeline::capture(const std::filesystem::path& path) const {
    impl_->requireUsable();
    d3d12::capture(impl_->context, impl_->display, impl_->rendered, path,
                   impl_->hdrActive ? impl_->request.paperWhite : 0.f);
}
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
void Pipeline::benchmarkWait() const {
    impl_->requireUsable();
    const auto serial = impl_->rendered && impl_->lastTargetSerial
                            ? impl_->lastTargetSerial
                            : impl_->slots[impl_->latestSlot()].serial;
    impl_->context.wait(serial);
    impl_->context.diagnostics();
}
BenchmarkSample Pipeline::benchmarkSample() const {
    impl_->requireUsable();
    if (impl_->rendered && impl_->lastTargetSerial) {
        if (!impl_->targetTimer.queries)
            throw std::logic_error("Enable benchmarking before reading composition timestamps");
        return impl_->lastComposition;
    }
    const auto latest = impl_->latestSlot();
    auto frame = impl_->timestamps[latest].read(impl_->context, impl_->slots[latest].serial);
    const auto& beside = impl_->lastComposition; // The render targets of the same frame.
    frame.lightMs += beside.lightMs;
    frame.sceneMs += beside.sceneMs;
    frame.resolveMs += beside.resolveMs;
    frame.gpuMs += beside.gpuMs;
    return frame;
}
#endif
} // namespace raysynapse::gpu
#include "../pipeline-calls.hpp"
