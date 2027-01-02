#include "../passes/effect-plan.hpp"
#include "../passes/effect-set.hpp"
#include "../passes/reflection.hpp"
#include "../passes/submission.hpp"
#include "../transport.hpp"
#include "../passes/weather.hpp"
#include "../passes/rays.hpp"
#include "../passes/stream.hpp"
#include "../passes/deform.hpp"
#include "../passes/page-steps.hpp"
#include "../passes/material.hpp"
#include "../passes/temporal.hpp"
#include "../passes/view-constants.hpp"
#include "../passes/view-images.hpp"
#include "../passes/view-plan.hpp"
#include "../passes/sky.hpp"
#include "../passes/upscale-bridge.hpp"
#include "../passes/output.hpp"
#include "../passes/resolve.hpp"
#include "../passes/frame-order.hpp"
#include "../lobe-maps.hpp"
#include <map>
#include <set>
#include "../passes/cluster-walk.hpp"
#include "map-scene.hpp"
#include "../../materials/sky.hpp"
#include "../../render/atmosphere.hpp"
#include "clusters.hpp"
#include "depth-shaders.hpp"
#include "draws.hpp"
#include "page-view.hpp"
#include "scene-view.hpp"
#include "submission-check.hpp"
#include "next-window.hpp"
#include "scene-programs.hpp"
#include "scene-traits.hpp"
#include "../passes/frame-steps.hpp"
#include "../passes/picture-steps.hpp"
#include "../passes/scene-steps.hpp"
#include "../passes/world-steps.hpp"
#include "../passes/capture-steps.hpp"
#include "parts.hpp"
#include "upscale-part.hpp"
#include "targets.hpp"
#include "reflections.hpp"
#include "scene-table.hpp"
#include "pictures.hpp"
#include "terrain-layers.hpp"
#include "timing.hpp"
#include "watch.hpp"
#include <emscripten/emscripten.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <atomic>

namespace raysynapse::gpu {
void passes::warn(const char* message) {
    // Browser players treat stderr output as a failed frame.
    emscripten_log(EM_LOG_CONSOLE | EM_LOG_WARN, "%s", message);
}

using namespace raysynapse::webgpu;
namespace st = passes::stream;
namespace mx = passes::mixed;
namespace fo = passes::frame;
namespace li = passes::lighting;
namespace tx = passes::transparency;
namespace mr = passes::material;
namespace pr = passes::programs;
namespace po = passes::output;

// The scene owns the device, so it is constructed before the effects and destroyed after them.
struct Pipeline::Impl final : MapScene, passes::EffectSet<webgpu::EffectContext, webgpu::ClusterPass> {
    using MapScene::cameraPending;
    using MapScene::replace;
    using MapScene::selectResident;
    detail::SkinUpload skin;
    webgpu::SubmissionCheck skinMemory;
    Image environment, atmosphere;
    wgpu::Buffer pageTable, pageMatrices;
    // Cloud shadow map for ray hits without clouds. Null when the staged shaders do not declare one.
    wgpu::Buffer noClouds;
    // Quality::virtualGeometry: the meshes and the passes that select their clusters.
    std::optional<clusters::Store> clusterStore;
    std::string clusterReason;
    unsigned clusterChanges = 0; // Store version at the last memory request.
    std::string cullingReason;
    std::array<bool, 2> depthSamples{}; // For one and four samples.
    bool auxiliaryProbes = false, auxiliaryOcclusion = false, auxiliaryContacts = false;
    bool clustersAwake = false, clustersReady = false;
    void createFarthest(bool later) {
        for (const unsigned samples : {1u, 4u})
            if (depthSamples[samples == 4])
                farthest.add(shared(), po::viewSlots, samples, later);
    }
    // Called before another prepared raster profile is activated. The optional path starts with kernels for the active
    // sample count only. Turning it off creates the others here, while the last image stays visible.
    bool prepareRasterAuxiliary(unsigned samples) {
        depthSamples[samples == 4] = true;
        if (farthest.ready())
            farthest.add(shared(), po::viewSlots, samples, !repeatable);
        if ((auxiliaryProbes || auxiliaryOcclusion) && !lightPoints.ready(samples))
            lightPoints.add(shared(), po::viewSlots, samples, auxiliaryProbes, auxiliaryOcclusion);
        if (auxiliaryContacts && !contacts.ready(samples))
            contacts.add(shared(), po::viewSlots, samples);
        return !farthest.ready() || farthest.state(shared(), samples) == rhi::Compiled::ready;
    }
    // Whether the pyramid kernels for the camera's sample count are ready.
    bool pyramidReady() { return farthest.state(shared(), camera.samples) == rhi::Compiled::ready; }
    // Sufficient for reserving memory. Allocation results are delayed while the browser compiles programs.
    void openPicks() { picks.open({.bytes = picks.most(limits), .answers = false}, po::viewSlots); }
    void createPicks(bool later) {
        createFarthest(later);
        openPicks();
        picks.add(shared(), later);
    }
    // The last request of a view that culling has no memory for, the reason, and whether the allocation failed.
    struct Uncovered {
        const char* why = nullptr;
        glm::uvec2 pixels{0};
        std::size_t tested = 0;
        unsigned words = 0;
        bool refused = false;
    };
    std::array<Uncovered, po::viewSlots> uncovered; // The window, then each render target.
    void askCulling() {
        farthest.retry(), hiding.retry(), hideWaits.retry();
        for (auto& view : uncovered)
            view.refused = false;
    }
    // Returns why occlusion culling cannot draw a view yet, or null.
    const char* cullingWaits(unsigned slot) {
        if (!pyramidReady() || hiding.state(shared()) != rhi::Compiled::ready)
            return "The browser is still compiling its shaders";
        const auto& view = uncovered[slot];
        const bool again = hideWaits.of(slot).again(view.refused);
        if (again)
            farthest.retry(rhi::Retry::pause), hiding.retry(rhi::Retry::pause);
        if (view.why && (again || !view.refused)) // Another view may have retried in the meantime.
            (void)covers(slot, view.pixels, view.tested, view.words);
        return view.why;
    }
    // Reserves culling memory for a view with this many tested objects. Until it is available, every object is drawn.
    bool covers(unsigned slot, glm::uvec2 pixels, std::size_t tested, unsigned words) {
        const auto depth = farthest.reserve(shared(), slot, pixels), lists = hiding.reserve(shared(), slot, tested, words), fit = std::max(depth, lists);
        uncovered[slot] = {fit == rhi::Fit::yes ? nullptr
                : fit == rhi::Fit::later ? "The browser has not allocated the memory for occlusion culling yet"
                                         : webgpu::shortOfCulling(depth == rhi::Fit::no       ? passes::visibility::Short::depth
                                                                  : hiding.withoutResults() ? passes::visibility::Short::readback
                                                                                            : passes::visibility::Short::lists),
                pixels, tested, words, fit == rhi::Fit::no};
        if (lists == rhi::Fit::yes) // Reserves a third more in advance, so that small growth does not wait for an allocation.
            (void)hiding.reserve(shared(), slot, tested + tested / 3, words + words / 3);
        return fit == rhi::Fit::yes;
    }
    // Called after models were added or removed. Clears an allocation failure before the store grows, or before the
    // lists are reserved.
    void retryClusters() {
        if (std::exchange(clusterChanges, clusterStore->changes()) != clusterStore->changes())
            picks.retry(farthest);
    }
    // Requests cluster memory for a view of the whole scene before any program is created. Allocation results are not
    // delivered while the browser compiles programs, so a request from the first frame would complete later.
    void askEarly(glm::uvec2 window, TemporalScale scale) {
        clusterStore->follow(scene.clusters);
        if (clusterStore->bodiesAlone()) // These wait for a view that benefits from clusters.
            return;
        const auto all = clusters::crowd(scene, *clusterStore);
        const auto view = detail::temporalViewport(scale, window.x, window.y);
        openPicks(), farthest.open(po::viewSlots);
        retryClusters();
        (void)picks.reserve(shared(), farthest, 0, *clusterStore, {view.width, view.height}, all.detail, all.objects);
    }
    // Starts compiling the programs when a view first draws from clusters. Detail levels are drawn until they are
    // ready. Returns why they are not ready, or null.
    const char* wakeClusters() {
        if (clustersReady)
            return nullptr;
        if (!clustersAwake) {
            createPicks(!repeatable);
            wakeCollected();
            clustersAwake = true;
        }
        clustersReady = repeatable || (pyramidReady() && picks.state(shared()) == rhi::Compiled::ready && collectedReady());
        return clustersReady ? nullptr : "The browser is still compiling its shaders";
    }
    mx::Sequence cameraOrder;
    passes::DrawOrder drawOrder;
    unsigned diffuseDraws = 0; // Quality::diffuseDraws, or less when limited by the buffer size.
    const wgpu::Buffer& localData() const { return lightBuffer.buffer().buffer; }
    // Grows the light buffer to the largest view so far.
    void reserveLight(uint64_t bytes) {
        if (bytes > std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize))
            throw std::length_error("Diffuse grid exceeds this device's storage buffer limit");
        if (lightBuffer.reserve(shared(), bytes))
            bindScene();
    }
    // Whether these programs can draw these surfaces now. Starts a compilation that was not requested yet.
    bool available(const Sides& programs, Versions::Drawn drawn) const {
        bool ready = true;
        for (unsigned side = 0; side < 2; ++side)
            if (drawn[side]) {
                if (upscaleCamera)
                    ready &= cameraReady(programs[side]);
                else {
                    programs[side].want();
                    ready &= repeatable || programs[side].ready();
                }
            }
        return ready;
    }
    detail::PointDepthCoverage depthCoverage;
    bool depthHolds(std::span<const unsigned> draws, const detail::Holes& holes,
                    const detail::LobeRoute& route, bool offscreen) {
        using Status = detail::PointDepthSupport;
        return depthCoverage.complete(offscreen, thin.active, draws, scene, route, seeing, holes,
                                      [&](const render::Material& material, bool cut) {
            if (material.shader < 0)
                return cut && (!sides(Look::cutDepth) || sides(Look::cutSamples)) ? Status::missing : Status::ready;
            const auto* const depth = sides(Look::depth, material.shader);
            if (cut || !depth)
                return Status::missing;
            return available(*depth, {!material.doubleSided, material.doubleSided}) ? Status::ready : Status::pending;
        });
    }
    std::vector<wgpu::BindGroup> pageGroups;
    std::vector<detail::PageFrame> transforms;
    bool tiled = false;    // A tile-based GPU.
    bool measured = false; // A GPU where a depth prepass was measured to be faster.
    bool hasEnvironment = false, reverse = false;
    wgpu::BindGroup light;
    SceneTable lightTable, sceneTable; // Contents of bind group 0.
    wgpu::BindGroupLayout lightLayout, sceneLayout, pageBindings;
    // Quality::ambientOcclusion. Photometric scene groups bind the field at 13, the stock group an empty buffer. Cached
    // camera groups store the sceneGeneration they were created with. It changes with the scene buffers and the sun
    // map.
    webgpu::SubmissionCheck occlusionMemory;
    std::array<std::array<ReflectionImages::Binding, 2>, po::viewSlots> fieldGroups; // Both fields of each view.
    wgpu::Buffer noOcclusion;
    unsigned sceneGeneration = 0;
    wgpu::Sampler clamp, pageCompare, pageNearest;
    bool lit = false;
    // Keep the sun map and camera independent. A profile that changes only
    // one dimension reuses the other set, including its shader states.
    struct Sun {
        unsigned resolution;
        Image depth, normals, flux;
        wgpu::BindGroup shading, surface, mirror; // The camera, and the reflection passes when reserved.
    };
    Sun sun;
    std::optional<Sun> spareSun;
    // Programs of the scene and its shadows that do not depend on the sample count. The others are in Camera.
    webgpu::ScenePrograms common;
    // Draw runs are identified by host shader index. With Quality::lobes the lobed stock materials follow, then those
    // of each host shader. See detail::LobeRoute.
    std::size_t routes = 0;
    int lobeProgram = -1;
    wgpu::BindGroupLayout lobeLayout, independentLayout;
    Image noColourImage;
    std::vector<uint8_t> seeing; // Host shaders that call behind, by Quality::shaders index, or empty.
    std::vector<uint8_t> lobedHosts; // Those staged with LOBES, or empty.
    struct LobeView {
        wgpu::TextureView view;
        bool operator==(const LobeView& other) const { return view.Get() == other.view.Get(); }
    };
    detail::LobePlan lobePlan;
    detail::LobeImages<LobeView, wgpu::TextureView> lobeImages;
    wgpu::BindGroup plainLobes;
    detail::ThinDraws thin;
    wgpu::Buffer widths, splitIndices;
    tx::Lists late;
    detail::ReceiverDraws receivers; // Of the reflection pass.
    PictureSet pictures;           // Quality::hostPictures, group 2 of every other host shader.
    TerrainLayerSet terrainLayers; // Group 2 of the terrain_layers host shader, by material.
    int terrainHost = -1;
    // Bindings of a shader in addition to the material maps. Shadows and outlines do not read terrain layers.
    [[nodiscard]] Beside painted(int shader) const {
        const bool reads = pictures && shader >= 0 && shader != terrainHost && (lobeProgram < 0 || shader < lobeProgram);
        return {.pictures = reads ? &pictures.group : nullptr};
    }
    [[nodiscard]] Beside beside(int shader, bool lobed = false) const {
        return lobed ? Beside{.lobes = true} : shader >= 0 && shader == terrainHost ? Beside{.terrain = &terrainLayers} : painted(shader);
    }
    struct Camera {
        unsigned samples;
        std::vector<Prepared> deferred; // Owned recipes of an optional inactive profile.
        ViewImages window; // Direct path. Active depth is shared with ScenePass.
        passes::resolve::ResolvePass<webgpu::EffectContext> post;
        webgpu::ScenePrograms programs;
    };
    Camera camera;
    using Look = rhi::Look;
    // Programs for a surface look, by the shader index of a run. Null when there are none.
    [[nodiscard]] webgpu::LookPrograms* look(Look wanted, int shader = -1) {
        const detail::LobeRoute route{lobeProgram, lobedHosts};
        const bool cast = wanted == Look::sun || wanted == Look::page; // One program for both ways to bind the maps.
        const pr::Surface surface{route.host(shader), !route.lobed(shader) ? pr::Lobes::none : lobePlan.packed && !cast ? pr::Lobes::packed : pr::Lobes::separate};
        auto* const own = camera.programs.find(wanted, surface);
        return own ? own : common.find(wanted, surface);
    }
    [[nodiscard]] const Sides* sides(Look wanted, int shader = -1) {
        const auto* const found = look(wanted, shader);
        return found ? &found->whole : nullptr;
    }
    bool lazyRaster = false;
    struct RasterCandidate {
        ViewImages images;
        DisplayTargets targets;
        wgpu::CommandBuffer clear;
        std::shared_ptr<std::atomic<int>> checked;
        unsigned samples = 0;
        bool replaceTargets = false;
        UpscaleReason failure = UpscaleReason::memoryRefused;
        std::string fault;
    } rasterCandidate;
    // Pending list of setTargets, while the images of the previous list are still drawn. With `lazyRaster` the images
    // are created in rasterCandidate together with the camera's, otherwise in nextTargets.
    std::optional<std::vector<RenderTarget>> targetRequest;
    webgpu::NextTargets nextTargets;
    passes::visibility::MemoryWait targetWait;
    std::string targetReason; // Last allocation failure of this list.
    unsigned targetGeneration = 0; // Accepted scene-image generation, including profile changes.
    passes::temporal::SampleSwitch sampleSwitch;
    bool reconstruction = false; // Quality::temporalScale prepared the programs.
    // Absent Quality::upscale leaves this empty: no programs, queries or allocations.
    struct UpscaleView {
        std::unique_ptr<webgpu::UpscalePart> part;
        passes::temporal::UpscalePolicy policy;
        struct Stock {
            std::array<Image, 2> history;
            TemporalBuffers temporal;
            std::shared_ptr<std::atomic<int>> checked;
            bool missingHistory = false;
            std::uint64_t bytes = 0, requestedBytes = 0;
        } stock;
        passes::temporal::Sample sample;
        struct {
            UpscaleMode mode{};
            bool snapshot = false;
            std::uint64_t room = 0;
        } asked; // Requested by the last frame.
        wgpu::Texture inputColor, inputReflection;
        std::array<std::array<SceneColour::Binding, 3>, 2> foregroundShading;
    };
    std::vector<UpscaleView> upscales;
    webgpu::UpscalePart::SharedPrograms upscalePrograms;
    UpscaleFormatTier upscaleTier = UpscaleFormatTier::none;
    std::shared_ptr<std::atomic<std::uint64_t>> upscaleRetiring;
    bool drawn = false; // A frame was submitted. Until then only programs needed without upscaling are compiled.
    bool repeatable = false;     // Config::repeatable. Compiles synchronously where a frame would otherwise draw a fallback.
    ViewProfile profile;
    // A view without a history binds these to the reconstruction layout. The stock path reads neither.
    std::array<wgpu::Buffer, 2> noDetail;
    std::uint64_t lastHistoryBytes = 0;
    bool lastSupersampled = false;
    LightPointState lastPoints;
    bool lastContact = false;
    unsigned lastContactLamps = 0;
    bool lastOutlined = false;
    ScatterMode lastScatter = ScatterMode::none;
    uint64_t lastDiffuseTail = 0;
    std::optional<Camera> spareCamera;
    const render::Scene& scene;

    // Optional, created by the first nonempty setHud, render target set or present. Window frames and presents
    // alternate their buffers independently.
    Hud hud; // HUD of the window. A present supplies its own.
    unsigned hudTurn = 0; // Of a present.
    void ensureHud() {
        if (!hudPass.ready())
            hudPass.create(shared(), 2);
    }
    // Black image for a target without images. See targetRequest.
    Image noFeed;
    const wgpu::TextureView& feedView(std::size_t index) {
        if (index < display.items.size())
            return display.items[index].view;
        if (!noFeed.view) {
            constexpr wgpu::Extent3D one{1, 1, 1};
            constexpr std::array<std::uint8_t, 4> black{0, 0, 0, 255};
            noFeed = image(one, OUTPUT, wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst, "Render target without images");
            const wgpu::TexelCopyTextureInfo to{.texture = noFeed.texture};
            const wgpu::TexelCopyBufferLayout layout{.bytesPerRow = 4, .rowsPerImage = 1};
            queue.WriteTexture(&to, black.data(), black.size(), &layout, &one);
        }
        return noFeed.view;
    }
    void prepareHud(unsigned view, const Hud& quads) {
        hudPass.prepare(shared(), view, quads, {canvas.width, canvas.height}, hdrActive, 0, formats(), [&](std::uint32_t key) {
            return webgpu::EffectContext::Source{.view = key & HudQuad::feed ? feedView(key & ~HudQuad::feed) : sceneViews.at(key)};
        });
    }
    std::filesystem::path shaderDirectory;
    std::vector<wgpu::TextureView> sceneViews;
    std::vector<MaterialMaps> bound;
    DisplayTargets display;
    passes::deform::Frame posing;
    bool mapsEnabled = false, bent = false;
    std::vector<uint8_t> moving; // Host shaders with materialVertex, by Quality::shaders index.
    std::optional<webgpu::EffectContext> effectContext; // Context of the effects shared by all graphics APIs.
    // Constant set that each view writes next. The last submission may still read the other.
    std::array<unsigned, po::viewSlots> effectTurns{};
    webgpu::EffectContext& shared() {
        return effectContext ? *effectContext
                             : effectContext.emplace(gpu, [this](const char* file) {
                                   // The upscaling shaders are staged as a separate group.
                                   const std::string_view name = file;
                                   return shader(name.starts_with("upscale-") || name.starts_with("fsr31-") ? shaderDirectory / "upscaling" : shaderDirectory, file);
                               }, [this](const Program& program, bool later) {
                                   return pipeline(program, later && !program.behind, nullptr, later);
                               });
    }
    webgpu::PassTimer timing{gpu};
    webgpu::Watch watch;
    // Quality::fogTile: volumetric fog. Photometric scene programs without atmosphere read binding 12: data of the fog
    // and the open sky, or a header that disables both.
    std::uint64_t storageLimit = 0; // Largest storage buffer binding.
    detail::VolumeFrame smoke;  // State for the view being recorded.
    std::unique_ptr<webgpu::OpenSkyPart> openSky; // Quality::openSky.
    std::unique_ptr<webgpu::WeatherPart> falling; // Quality::weather.
    bool skyLit = false;         // The scene groups bind the sky's atlas instead of Quality::environment.
    // Surface pass and scene draw share instances but use different frame constants.
    webgpu::ReflectionPass reflect;
    Image noReflection;
    wgpu::Buffer surfaceFrame, mirrorFrame;
    bool temporalMirror = false;
    Output request;
    OutputState state{.format = "bgra8unorm sRGB"};
    bool hdrActive = false;
    unsigned checks = 0;

    SubmissionCheck fieldSubmission;

    void makeField(FieldProgram program) {
        if (limits.maxStorageBuffersPerShaderStage < (program.graph ? 2u : 3u) ||
            std::max(program.inputs, program.states) > limits.maxStorageBufferBindingSize / sizeof(glm::vec4) ||
            limits.maxComputeWorkgroupSizeX < 64 || limits.maxComputeInvocationsPerWorkgroup < 64 ||
            (program.states + 63) / 64 > limits.maxComputeWorkgroupsPerDimension)
            throw std::invalid_argument("WebGPU field exceeds compute or binding limits");
        field = std::make_unique<passes::field::Simulation<webgpu::EffectContext>>(shared(), program);
    }

    // The textures outlive the caller's CPU bake.
    Image uploadAtlas(unsigned width, unsigned height, std::span<const std::uint16_t> pixels) {
        const wgpu::Extent3D extent{width, height, 1};
        auto texture = image(extent, HDR, wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst, "Sky tables");
        if (!pixels.empty()) {
            const wgpu::TexelCopyTextureInfo out{.texture = texture.texture};
            const wgpu::TexelCopyBufferLayout rows{.bytesPerRow = width * 8, .rowsPerImage = height};
            queue.WriteTexture(&out, pixels.data(), pixels.size_bytes(), &rows, &extent);
        }
        return texture;
    }
    template <class Atlas> Image uploadAtlas(const Atlas* data) {
        return data ? uploadAtlas(data->width, data->height, data->rgba16f) : uploadAtlas(1, 1, {});
    }

    Sun makeSun(unsigned resolution) const {
        const wgpu::Extent3D extent{resolution, resolution, 1};
        return {resolution, image(extent, DEPTH, ATTACH, "Sun map depth"), image(extent, HDR, ATTACH, "Sun map"),
                image(extent, HDR, ATTACH, "Sun map"), {}};
    }

    Impl(render::Scene& scene, const Config& cfg, Quality& quality)
        : MapScene(scene, cfg.canvas, sizeof(detail::Constants), quality.materialMaps, cfg.forceUncompressedTextures, quality.anisotropy),
          skin(scene), scene(scene) {
        detail::checkSkinSource(scene, quality.skinning, quality.computeBend);
        lazyRaster = quality.photometric && quality.upscale.has_value();
        if (quality.photometric && quality.upscale && !quality.field.enabled() && !quality.resolve)
            enableUpscaleCameras();
        if (std::ranges::find(quality.shaders, terrainLayersShader) != quality.shaders.end()) {
            // Count the entire fragment layout, even where an individual shader does not
            // use every entry. Groups 0, 1 and 2 have 3, 3 and 4 textures before extensions.
            const unsigned pages = quality.shadowPages != 0;
            const unsigned textures = 10 + pages + 2 + unsigned(quality.lobes);
            // Instances, lighting, fog (12) and layer weights, then the page table and AO (13).
            const unsigned storageBuffers = 4 + pages + unsigned(quality.ambientOcclusion || quality.lobes);
            wgpu::Limits limits;
            if (gpu.GetLimits(&limits) != wgpu::Status::Success || limits.maxSampledTexturesPerShaderStage < textures ||
                limits.maxStorageBuffersPerShaderStage < storageBuffers || limits.maxBindGroups < 3)
                throw std::invalid_argument("Quality::shaders terrain_layers needs " + std::to_string(textures) +
                                            " sampled textures, " + std::to_string(storageBuffers) +
                                            " storage buffers and 3 bind groups on WebGPU. Use a stock ground material instead.");
        }
        moving = detail::movingShaders(cfg.shaderDirectory, quality, webgpu::sceneTraits.layerVertices);
        seeing = detail::seeingShaders(cfg.shaderDirectory, quality);
        lobedHosts = detail::lobedShaders(cfg.shaderDirectory, quality);
        detail::checkPicturesRead(cfg.shaderDirectory, quality);
        detail::checkBaked(scene, quality.bakedLight);
        bakedLight = quality.bakedLight; // Before uploadScene.
        shaderDirectory = cfg.shaderDirectory;
        const auto plan = passes::effects::plan(quality, {
            .limits = {.buffers = limits.maxStorageBuffersPerShaderStage, .tables = limits.maxBindGroups, .constants = limits.maxUniformBufferBindingSize,
                       .binding = picks.most(limits), .groups = limits.maxComputeWorkgroupsPerDimension, .invocations = limits.maxComputeInvocationsPerWorkgroup,
                       .streams = limits.maxVertexBuffers, .attributes = limits.maxVertexAttributes},
            .seeing = !seeing.empty(),
            .clusters = detail::geometryObstacle(quality, scene, cfg.shaderDirectory, webgpu::sceneTraits),
            .hiding = detail::cullingObstacle(quality, scene, cfg.shaderDirectory)});
        for (const unsigned samples : {1u, 4u})
            depthSamples[samples == 4] = plan.draws(samples);
        clusterReason = plan.noClusters ? plan.noClusters : "", cullingReason = plan.noHiding ? plan.noHiding : "";
        if (plan.picks) { // Before the first program is created.
            clusterStore.emplace((std::min)(std::uint64_t(quality.virtualGeometry) << 20, picks.most(limits)), clusters::ENTRIES);
            clusterStore->fits = [this](std::uint64_t treeBytes, std::uint64_t poolBytes) {
                retryClusters();
                return clusters::Fit(picks.stock(shared(), treeBytes, poolBytes));
            };
            // A scene that draws no clusters yet does not wait for the programs. See wakeClusters.
            clustersAwake = clusters::stands(scene.clusters);
            if (clustersAwake) {
                askEarly({cfg.width, cfg.height}, quality.temporalScale);
                createPicks(false);
            }
            enableCollected(clustersAwake);
        }
        // Until these programs are compiled, every object in view is drawn.
        if (plan.hiding) {
            createFarthest(!cfg.repeatable);
            hiding.add(shared(), po::viewSlots, !cfg.repeatable);
        }
        thin.create(scene, quality,
                    [&](auto stream) { widths = buffer(wgpu::BufferUsage::Vertex, stream.size_bytes(), stream.data(), "Thin edges"); },
                    [&](auto split) { splitIndices = buffer(wgpu::BufferUsage::Index, split.size_bytes(), split.data(), "Thin edges"); });
        const auto maps = render::bindMaterials(scene);
        if (quality.lobes)
            (void)render::bindLobeMaps(scene); // Appends the direction fallback before the upload.
        const auto directPose = detail::fitsSkinOutput(quality.skinning, limits.minStorageBufferOffsetAlignment,
                                                       limits.maxStorageBufferBindingSize);
        const auto views = uploadScene(scene, maps, {}, directPose ? quality.skinning->vertices() * sizeof(render::Vertex) : 0);
        if (quality.materialMaps)
            enableMaps(maps, views);
        shaderDirectory = cfg.shaderDirectory;
        sceneViews = views;
        bound = maps;
        mapsEnabled = quality.materialMaps;
        bent = quality.computeBend;
        if (quality.computeBend) {
            const auto pose = skin.bindPose();
            bends.create(shared(), pose, pose.size(), {.slots = po::viewSlots, .binding = limits.maxStorageBufferBindingSize, .groups = limits.maxComputeWorkgroupsPerDimension});
        }
        if (quality.skinning) {
            if (quality.skinning->vertices()) // A setup for actors added later may start empty.
                (void)skin.bindPose();
            skinMemory.observe(gpu, [&] {
                skins.create(shared(), *quality.skinning, scene, po::viewSlots,
                             {.direct = directPose, .retained = plan.history,
                              .alone = true, .expanded = true, .binding = limits.maxStorageBufferBindingSize, .groups = limits.maxComputeWorkgroupsPerDimension});
            });
        }
        if (quality.lobes || !seeing.empty())
            noColourImage = image({1, 1, 1}, HDR, wgpu::TextureUsage::TextureBinding, "Empty image");
        sun = makeSun(quality.shadowResolution);
        camera.samples = quality.sceneSamples;
        if (const auto& other = quality.alternateRaster) {
            if (other->shadowResolution != sun.resolution)
                spareSun = makeSun(other->shadowResolution);
            if (other->sceneSamples != camera.samples)
                spareCamera.emplace().samples = other->sceneSamples;
        }
        if (quality.atmosphere)
            atmosphere = uploadAtlas(quality.atmosphere);
        lightTable = passes::scene::sunTable(quality), sceneTable = passes::scene::cameraTable(quality, {.behind = !seeing.empty()});
        lightLayout = layout(layoutEntries(lightTable)), sceneLayout = layout(layoutEntries(sceneTable));
        lit = quality.photometric;
        wholeAir = detail::wholeAir(quality.openSky, quality.weather);
        if (quality.photometric && !atmosphere.view)
            noReflection = image({1, 1, 1}, HDR, wgpu::TextureUsage::TextureBinding, "Empty image");
        if (quality.screenReflections) {
            if (!quality.reflectionPlanes.empty() && quality.reflectionTechnique == ReflectionTechnique::automatic)
                mirrorFrame = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
            surfaceFrame = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
            temporalMirror = mirrorFrame && plan.history;
            reflect.create(shared(), {camera.samples, temporalMirror, quality.weather});
        }
        reverse = quality.reversedDepth;
        if (quality.photometric) {
            // The light points of a view are stored behind the probes in this buffer.
            diffuseDraws = quality.diffuseDraws;
            const auto viewBytes = detail::pointLayout(cfg.width, cfg.height).bytes();
            const auto scratch = quality.diffuseGrid ? detail::probeSnapshotBytes(fieldCount * fieldLevels) : 0;
            if (diffuseEnd(diffuseDraws) + std::max(viewBytes, scratch) >
                std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize))
                diffuseDraws = std::min(diffuseDraws, Quality{}.diffuseDraws);
            lightBuffer.reserve(shared(), quality.diffuseGrid ? triangleBegin + detail::DiffuseReservation{}.bytes() : render::lights::MAX_BYTES);
            if (quality.diffuseGrid) {
                if (names(shaderDirectory, "diffuse-field", "@binding(2)")) // The cloud shadow map, found by binding because the npm package shortens names.
                    noClouds = buffer(wgpu::BufferUsage::Storage, 16, nullptr, "No clouds");
                bounce.create(shared(), "", bool(noClouds));
                bounce.add(shared(), false), bounce.add(shared(), true);
            }
            auxiliaryProbes = quality.diffuseGrid;
            auxiliaryOcclusion = quality.ambientOcclusion;
            auxiliaryContacts = quality.contactShadows;
            if (plan.lightPoints)
                for (const auto samples : plan.samples)
                    if (samples)
                        lightPoints.add(shared(), po::viewSlots, samples, quality.diffuseGrid, quality.ambientOcclusion);
            if (plan.contacts)
                for (const auto samples : plan.samples)
                    if (samples)
                        contacts.add(shared(), po::viewSlots, samples);
            if (quality.ambientOcclusion || quality.lobes) { // The lobed programs always declare the field.
                noOcclusion = buffer(wgpu::BufferUsage::Storage, 16, nullptr, "No occlusion");
            }
            if (quality.ambientOcclusion)
                occlusion.create(shared(), po::viewSlots, quality.sceneSamples, quality.diffuseGrid, "", false);
            hasEnvironment = quality.environment != nullptr;
            std::vector<uint16_t> stacked;
            const auto atlas = detail::environmentUpload(quality, stacked);
            environment = uploadAtlas(atlas.width, atlas.height, atlas.pixels);
            if (quality.outlineSamples || quality.shadowPages || quality.weather)
                pageBindings = layout(layoutEntries(passes::scene::depthTable));
            if (quality.outlineSamples)
                outlines.create(shared(), po::viewSlots, quality.outlineSamples);
            if (quality.debugDraw)
                debugShapes.create(shared(), po::viewSlots);
            if (quality.shadowPages) {
                makePages(quality);
                const wgpu::SamplerDescriptor depthFilter{.magFilter = wgpu::FilterMode::Linear,
                                                          .minFilter = wgpu::FilterMode::Linear,
                                                          .compare = wgpu::CompareFunction::GreaterEqual};
                pageCompare = gpu.CreateSampler(&depthFilter);
                const wgpu::SamplerDescriptor point{};
                pageNearest = gpu.CreateSampler(&point);
            }
            if (plan.air)
                air.create(shared());
            if (quality.fogTile) {
                wgpu::Limits limits;
                if (gpu.GetLimits(&limits) != wgpu::Status::Success)
                    throw std::runtime_error("WebGPU device limits unavailable for Quality::fogTile");
                storageLimit = std::min(limits.maxBufferSize, limits.maxStorageBufferBindingSize);
                fog.create(shared(), {sceneLayout, unsigned(quality.sceneSamples)}, po::viewSlots, "", quality.shadowPages != 0,
                           quality.fogTile, quality.fogSlices);
            }
            if (quality.volumes)
                volumes.create(shared(), po::viewSlots, quality.volumes, "", quality.shadowPages != 0, quality.sceneSamples);
            if (quality.openSky) {
                const auto* local = quality.probeEnvironment;
                openSky = webgpu::part(webgpu::makeOpenSky, "Quality::openSky", "raysynapse_stage_open_sky");
                openSky->create(shared(), sceneLayout,
                               spareCamera ? std::initializer_list<unsigned>{camera.samples, spareCamera->samples} : std::initializer_list<unsigned>{camera.samples},
                               local ? materials::ibl::tileSize(local->width, local->height) : detail::skyTile,
                               local ? std::span<const std::uint16_t>(local->rgba16f) : std::span<const std::uint16_t>{}, quality.reversedDepth);
            }
            if (quality.weather) {
                falling = webgpu::part(webgpu::makeWeather, "Quality::weather", "raysynapse_stage_weather");
                std::vector<webgpu::EffectContext::SceneLayout> scenes{{sceneLayout, camera.samples}};
                if (spareCamera)
                    scenes.push_back({sceneLayout, spareCamera->samples});
                falling->create(shared(), scenes, po::viewSlots, quality.shadowPages != 0);
            }
            if (quality.sky)
                sky.create(shared(), {sceneLayout, unsigned(quality.sceneSamples)}, *quality.sky);
        }
        bindScene();
        const wgpu::SamplerDescriptor sampling{.magFilter = wgpu::FilterMode::Linear,
                                               .minFilter = wgpu::FilterMode::Linear};
        clamp = gpu.CreateSampler(&sampling);
        if (!quality.hostPictures.empty())
            pictures.create(shared(), gpu, quality.hostPictures);
        if (const auto ground = std::ranges::find(quality.shaders, terrainLayersShader); ground != quality.shaders.end()) {
            terrainLayers.create(shared(), gpu, compressionSupport());
            terrainHost = int(ground - quality.shaders.begin());
        }
        routes = quality.shaders.size();
        if (quality.lobes) {
            reserveLobes();
            lobeProgram = int(std::exchange(routes, 2 * routes + 1));
        }
        const auto prepare = [&](auto create) {
            create(camera);
            if (spareCamera) {
                if (lazyRaster) deferRasterPrograms(&spareCamera->deferred);
                create(*spareCamera);
                deferRasterPrograms(nullptr);
            }
        };
        makeScenePrograms(cfg, quality);
        if (quality.scatterBlur)
            scatter.create(shared(), po::viewSlots, camera.samples);
        bindLobes();
        if (plan.sceneCopy)
            prepare([&](Camera& view) {
                sceneCopy.add(shared(), po::viewSlots, view.samples, quality.lobes && quality.screenReflections, false,
                              !seeing.empty());
            });
        if (quality.outputPass)
            mapping.create(shared(), po::viewSlots, quality.openSky ? "open-sky-output-ps" : "output-ps", quality.bloomPyramid);
        if (quality.focusBlur)
            focus.create(shared(), po::viewSlots);
        profile = {quality.temporalScale, quality.temporalHistory, quality.screenReflections};
        reconstruction = plan.history;
        if (reconstruction)
            for (auto& field : noDetail)
                field = buffer(wgpu::BufferUsage::Storage, 16, nullptr, "Temporal history");
        prepare([&](Camera& view) {
            // Both programmable paths use the direct window and the primary raster profile.
            if (quality.field.enabled())
                makeField(quality.field);
            if (plan.hosted)
                hosted = std::make_unique<passes::resolve::HostResolve<webgpu::EffectContext>>(shared(), quality.resolve, view.samples,
                    passes::resolve::Room{limits.maxSampledTexturesPerShaderStage, limits.maxSamplersPerShaderStage});
            if (quality.field.enabled())
                return;
            const bool aired = atmosphere.view != nullptr;
            view.post.create(shared(), po::viewSlots,
                             {.light = !quality.photometric ? "" : aired ? "atmosphere-" : "physical-", .samples = view.samples,
                              .openSky = quality.openSky, .atmosphere = aired, .temporal = reconstruction},
                             quality.outputPass, widths && reconstruction, quality.outputPass && !aired);
        });
        resize(cfg.width, cfg.height);
    }

    // Selects SDR or HDR canvas output from the browser's dynamic-range query.
    void evaluate() {
        const bool high = request.hdr != Hdr::off && EM_ASM_INT({
            return typeof matchMedia == 'function' && matchMedia('(dynamic-range: high)').matches ? 1 : 0;
        });
        auto next = po::state(request, {.hdr = high, .reason = "The browser reports a standard dynamic range display"},
                              state, mapping.ready(),
                              {"rgba16float extended sRGB (1 = system SDR white)", "bgra8unorm sRGB"});
        if (next.hdr != hdrSurface) {
            if (next.hdr)
                mapping.enableHdr(shared());
            encodeSurface(next.hdr);
        }
        hdrActive = next.hdr;
        state = std::move(next);
    }

    // Groups that read the frame and instance buffers. They are recreated when an edit replaces the instance buffer.
    // This one is for lit surfaces, with an occlusion field where the table has one.
    wgpu::BindGroup shadingGroup(const Sun& map, const wgpu::Buffer& field,
                                  const wgpu::TextureView& copy = {}, const wgpu::TextureView& reflected = {},
                                  const wgpu::Buffer& constants = {}, const wgpu::TextureView& velocity = {}) const {
        return sceneGroup(
            gpu, sceneLayout, sceneTable,
            {bindTo<Reads::frame>(constants ? constants : frame), bindTo<Reads::instances>(instances), bindTo<Reads::wrap>(wrap),
             bindTo<Reads::normalDepth>(map.normals.view), bindTo<Reads::radianceMap>(map.flux.view), bindTo<Reads::lightSet>(localData()),
             bindTo<Reads::irradianceAtlas>(skyLit ? openSky->atlas() : environment.view), bindTo<Reads::shadowTable>(pageTable),
             bindTo<Reads::shadowAtlas>(pageImages.all), bindTo<Reads::shadowCompare>(pageCompare), bindTo<Reads::shadowNearest>(pageNearest),
             bindTo<Reads::atmosphereAtlas>(atmosphere.view), bindTo<Reads::fogVolume>(air.buffer().buffer), bindTo<Reads::occlusionField>(field),
             bindTo<Reads::reflectionImage>(reflected ? reflected : noReflection.view), bindTo<Reads::sceneColour>(copy ? copy : noColourImage.view),
             bindTo<Reads::reflectedMotion>(velocity ? velocity : noReflection.view)});
    }
    // For depth-only programs, with the matrix of one page.
    wgpu::BindGroup depthGroup(const wgpu::Buffer& matrices, std::uint64_t offset = 0, std::uint64_t size = wgpu::kWholeSize) const {
        auto page = bindTo<Reads::frame>(matrices);
        page.offset = offset, page.size = size;
        return sceneGroup(gpu, pageBindings, passes::scene::depthTable, {page, bindTo<Reads::instances>(instances), bindTo<Reads::wrap>(wrap)});
    }
    void bindScene() {
        ++sceneGeneration;
        light = sceneGroup(gpu, lightLayout, lightTable,
                                   {bindTo<Reads::frame>(frame), bindTo<Reads::instances>(instances), bindTo<Reads::wrap>(wrap),
                                    bindTo<Reads::atmosphereAtlas>(atmosphere.view)});
        const auto prepare = [&](Sun& map) {
            map.shading = shadingGroup(map, noOcclusion);
            if (reflect.ready())
                map.surface = shadingGroup(map, noOcclusion, {}, {}, surfaceFrame);
            if (mirrorFrame)
                map.mirror = shadingGroup(map, noOcclusion, {}, {}, mirrorFrame);
        };
        prepare(sun);
        if (spareSun)
            prepare(*spareSun);
        pageGroups.clear();
        for (unsigned i = 0; i < pageImages.layers.size(); ++i)
            pageGroups.push_back(depthGroup(pageMatrices, sizeof(detail::PageFrame) * i, sizeof(detail::PageFrame)));
    }

    // Scene materials with the feeds of `items` bound to their target materials. Empty without feeds.
    std::vector<SurfaceMaterial> monitorMaterials(std::span<const DisplayTarget> items) const {
        std::vector<SurfaceMaterial> monitor;
        if (std::ranges::none_of(items, [](const auto& t) { return t.shape.material != UINT32_MAX; }))
            return monitor;
        monitor = materials;
        for (const auto& target : items) {
            const auto m = target.shape.material;
            if (m != UINT32_MAX)
                monitor[m].maps = group(materialLayout, {bind(0, target.albedo), bind(1, sceneViews[bound[m][1]]),
                                                         bind(2, sceneViews[bound[m][2]])});
        }
        return monitor;
    }

    SubmissionCheck editSubmission, historySubmission;
    bool incompleteEdit = false;

    void checkEdits() const {
        // Failed allocations first, because rejected views can follow from them.
        windowImages.check("WebGPU refused the images of the window. Recreate the pipeline with a smaller size or a lower quality");
        pageCheck.check("WebGPU refused the shadow pages. Recreate the pipeline with fewer or smaller ones");
        historySubmission.check("WebGPU rejected a view update. Recreate the pipeline and restore the scene");
        fieldSubmission.check("Unconfirmed WebGPU field update. Recreate the pipeline and restore the field");
        if (incompleteEdit)
            throw std::runtime_error("Incomplete WebGPU scene bindings. Recreate the pipeline before drawing");
        editSubmission.check("WebGPU rejected a scene update. Recreate the pipeline from the current scene");
    }

    SceneStorage edit(const render::SceneEdit& change) {
        checkEdits();
        checkMaps();
        (void)detail::SkinUpload{scene};
        skins.follows(scene);
        const auto maps = render::boundMaterials(scene);
        if (lobeLayout)
            (void)render::boundLobeMaps(scene); // Rejects an invalid map before anything changes.
        if (lazyRaster && rasterCandidate.checked) retryRaster();
        lateImages.retry();
        latePages.retry();
        historyWait.retry();
        targetWait.retry();
        SceneStorage outcome{};
        editSubmission.observe(gpu, [&] { outcome = replaceScene(change, maps); });
        return outcome;
    }

    SceneStorage replaceScene(const render::SceneEdit& change, const std::vector<render::MaterialMaps>& maps) {
        // Reserve host tables before replacing any native allocation. A synchronous
        // refusal in ScenePass still leaves the last published set available.
        bound.reserve(maps.size());
        const auto result = ScenePass::edit(scene, change, bound, maps, sceneViews);
        incompleteEdit = true;
        if (!change.levelsOnly) {
            skin.rebind();
            skins.edited();
        }
        if (clusterStore)
            picks.retry(farthest);
        askCulling();
        bound = maps;
        if (result.instances)
            bindScene();
        if (!change.textures.empty())
            hudPass.forget();
        bindLobes(!change.textures.empty());
        if (!display.monitor.empty())
            display.monitor = monitorMaterials(display.items);
        incompleteEdit = false;
        return {result.uploaded, reserved(), result.retiring, skins.reserved(), result.grew};
    }

    // Pages of another size are allocated while the current ones stay in use, like the images of the window. See
    // settlePages.
    webgpu::PageImages pageImages;
    webgpu::NextPages nextPages;
    passes::visibility::LateImages<unsigned> latePages;
    webgpu::SubmissionCheck pageCheck; // For pages used immediately: the first ones, and those with Config::repeatable.
    std::string pagesReason;

    void fillPages(webgpu::PageImages& to, unsigned count, unsigned side, bool keepStill) const {
        const auto usage = keepStill ? ATTACH | wgpu::TextureUsage::CopySrc | wgpu::TextureUsage::CopyDst : ATTACH;
        to.side = side;
        to.depth = image({side, side, count}, DEPTH, usage, "Shadow pages");
        if (keepStill)
            to.still = image({side, side, count}, DEPTH, usage, "Shadow pages that stand still");
        const wgpu::TextureViewDescriptor all{.dimension = wgpu::TextureViewDimension::e2DArray};
        to.all = to.depth.texture.CreateView(&all);
        for (unsigned i = 0; i < count; ++i) {
            const wgpu::TextureViewDescriptor layer{
                .dimension = wgpu::TextureViewDimension::e2D, .baseArrayLayer = i, .arrayLayerCount = 1};
            to.layers.push_back(to.depth.texture.CreateView(&layer));
        }
    }
    void askPages(unsigned side) { fillPages(nextPages.images, unsigned(pageImages.layers.size()), side, pageImages.still.texture != nullptr); }
    void takePages() {
        std::swap(pageImages, nextPages.images);
        bindScene();
        dropPages(); // Frames already submitted can still read them.
    }
    void dropPages() {
        for (const auto* old : {&nextPages.images.depth, &nextPages.images.still})
            if (old->texture)
                old->texture.Destroy();
        nextPages = {};
    }
    // Outline programs are still compiling, so the frame is drawn without outlines. A rejected program is not pending
    // and reports its error when it draws.
    [[nodiscard]] bool outlinesComing() {
        if (repeatable || !outlines.ready())
            return false;
        const auto coming = [](const Sides& sides) {
            return std::ranges::any_of(sides, [](const Prepared& side) { return side && !side.ready() && !side.refused(); });
        };
        if (outlines.state(*effectContext) == rhi::Compiled::coming)
            return true;
        for (int shader = -1; shader < (lobeProgram < 0 ? int(routes) : lobeProgram); ++shader)
            if (const auto* const shapes = sides(Look::marks, shader); shapes && coming(*shapes))
                return true;
        return false;
    }
    void makePages(const Quality& quality) {
        const auto count = quality.shadowPages;
        const auto side = quality.pageSize;
        pageCheck.observe(gpu, [&] { fillPages(pageImages, count, side, quality.movingShadows); });
        pageTable = buffer(wgpu::BufferUsage::Storage, render::shadows::MAX_BYTES, nullptr, "Shadow page table");
        pageMatrices = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::PageFrame) * count, nullptr, "Shadow page table");
        transforms.resize(count);
    }
    void writePages(const Packet& packet, const passes::pages::Batch& pages, float packed, float time) {
        queue.WriteBuffer(pageTable, 0, packet.shadowWords.data(), packet.shadowWords.size_bytes());
        if (pages.empty())
            return;
        // Submit all page constants together. Only the changed slices are cleared.
        pages.constants<detail::PageFrame>(packed, time, [&](size_t i, const detail::PageFrame& frameData) {
            transforms[i] = frameData;
        });
        queue.WriteBuffer(pageMatrices, 0, transforms.data(), packet.changes.size() * sizeof(detail::PageFrame));
    }

    DeviceLimits largest() const noexcept {
        return {limits.maxBufferSize, std::min(limits.maxBufferSize, limits.maxStorageBufferBindingSize), limits.maxTextureDimension2D};
    }

    // Largest buffer of a finer history. The window is also bounded by windowBudget.
    std::uint64_t historyLimit() const { return std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize); }

    TemporalBuffers makeHistory(wgpu::Extent3D extent, std::uint64_t bytesPerBuffer) const {
        TemporalBuffers result;
        if (bytesPerBuffer) {
            for (auto& field : result.fields)
                field = buffer(wgpu::BufferUsage::Storage, std::size_t(bytesPerBuffer), nullptr, "Temporal history");
            result.bytes = 2 * bytesPerBuffer;
            result.supersampled = passes::temporal::finer(bytesPerBuffer, {extent.width, extent.height});
        }
        return result;
    }

    // Memory requirements of the views. WebGPU reports neither image sizes nor free memory.
    passes::view::Room viewRoom(unsigned samples) const {
        return {.samples = samples,
                .reflections = reflect.ready() && profile.screenReflections,
                .mirrors = bool(mirrorFrame),
                .blends = temporalMirror,
                .finer = profile.temporalScale != TemporalScale::off,
                .history = profile.temporalHistory,
                .limit = historyLimit(),
                .joined = limits.maxTextureDimension2D};
    }
    // Each of these throws or returns before anything is allocated.
    std::vector<passes::view::Share> shareViews(std::span<const RenderTarget> list, unsigned samples) const {
        const auto room = viewRoom(samples);
        auto shares = passes::view::charge(list, room);
        passes::view::divide(list, shares, room);
        return shares;
    }
    passes::view::Share windowShare(wgpu::Extent3D extent, unsigned samples) const {
        return passes::view::windowShare({extent.width, extent.height}, viewRoom(samples));
    }

    // The window history is allocated with the first temporal draw of the window, so a game that shows only render
    // targets has none. The stock resolve draws until the allocation succeeds, and after a failure.
    webgpu::NextHistory nextHistory;
    passes::view::HistoryWait historyWait;
    std::string historyReason;
    bool historyStarts = false; // No submitted view has written the current history yet.

    bool windowDetail() {
        auto& window = camera.window;
        if (!reconstruction || field || window.temporal.bytes)
            return window.temporal.bytes != 0;
        if (!upscales.empty() && upscales[0].policy.missesHistory())
            return false; // The policy of this view allocates it, within the upscaling budgets.
        auto& next = nextHistory;
        // Window images of another size and the release of old ones take precedence.
        if (next.grant.pending() || (!next.grant.asked() && (nextWindow.grant.asked() || leaving)))
            return false;
        const gpu::rhi::Extent extent{size.width, size.height};
        const auto planned = windowShare(size, camera.samples).history;
        // The profile has no finer history. The plan changes only with the size and the profile, so nothing waits.
        if (!planned && !next.grant.asked())
            return false;
        std::uint64_t each = 0;
        if (repeatable) {
            windowImages.observe(gpu, [&] { next.buffers = makeHistory(size, planned); });
        } else if (!next.grant.asked()) {
            each = historyWait.next(planned, extent);
        } else if (next.grant.refused()) {
            each = historyWait.refuse(next.buffers.bytes / 2, extent);
            if (!each)
                webgpu::explain(historyReason, next.fault.empty() ? next.grant.fault() : next.fault, "the finer temporal history", "The window draws without it");
            dropHistory();
        } else {
            historyWait.granted();
            historyStarts = true;
        }
        if (next.buffers.bytes) {
            window.temporal = std::exchange(next, {}).buffers;
            if (spareCamera && !lazyRaster)
                spareCamera->window.temporal = window.temporal;
            return true;
        }
        if (each)
            askHistory(each);
        return false;
    }
    void askHistory(std::uint64_t each) {
        nextHistory.buffers.bytes = 2 * each;
        try {
            nextHistory.grant.ask(gpu, [&] { nextHistory.buffers = makeHistory(size, each); });
        } catch (const std::exception& error) {
            nextHistory.fault = error.what(); // Treated as a failed allocation.
        }
    }
    // Not used by any frame, so its memory is released immediately.
    void dropHistory() {
        if (!nextHistory.grant.asked())
            return;
        nextHistory.buffers.destroy();
        nextHistory = {};
    }

    void discardStock(UpscaleView& view) {
        auto& pending = view.stock;
        retireUpscaleBytes(pending.bytes);
        for (auto& item : pending.history)
            gpu.retire(item.texture);
        for (auto& field : pending.temporal.fields)
            gpu.retire(field);
        pending = {};
    }

    // Handles returned by Create do not prove that the allocation succeeded. The current images stay in use until the
    // error scope of restoreStock reports its result.
    passes::temporal::UpscaleHost::Answer acceptStock(UpscaleView& view, ViewImages& images) {
        using Answer = passes::temporal::UpscaleHost::Answer;
        auto& pending = view.stock;
        const int checked = pending.checked->load();
        if (!checked) return {Answer::State::preparing};
        if (checked < 0) {
            const auto refusedBytes = pending.requestedBytes;
            discardStock(view);
            return {Answer::State::refused, UpscaleReason::memoryRefused,
                    "The graphics driver refused upscaling fallback history (" + std::to_string(refusedBytes) + " bytes requested)"};
        }
        if (pending.missingHistory) {
            images.history = std::move(pending.history);
            if (images.reflect) {
                images.reflect->history({});
                if (images.colour) { images.colour->travel = {}; images.colour->glassSeen = {}; }
            }
        }
        if (pending.temporal.bytes)
            images.temporal = std::move(pending.temporal);
        pending = {};
        return {};
    }

    passes::temporal::UpscaleHost::Answer restoreStock(UpscaleView& view, const ViewImages& images, upscaling::Extent extent,
                                                       const passes::temporal::UpscaleHost::Wanted& wanted) {
        using Answer = passes::temporal::UpscaleHost::Answer;
        auto& pending = view.stock;
        pending.checked = std::make_shared<std::atomic<int>>(0);
        pending.missingHistory = wanted.pictures;
        pending.requestedBytes = (wanted.pictures ? std::uint64_t(extent.width) * extent.height * 16 : 0) + 2 * wanted.field;
        gpu.PushErrorScope(wgpu::ErrorFilter::OutOfMemory);
        try {
            const wgpu::Extent3D size{extent.width, extent.height, 1};
            if (pending.missingHistory) {
                for (auto& item : pending.history)
                    item = image(size, HDR, ATTACH, "Upscale fallback history");
                pending.bytes += std::uint64_t(extent.width) * extent.height * 16;
            }
            if (wanted.field) {
                pending.temporal = makeHistory(size, wanted.field);
                pending.bytes += pending.temporal.bytes;
            }
        } catch (...) {
            pending.checked->store(-1);
        }
        gpu.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
            [checked = pending.checked](wgpu::PopErrorScopeStatus status, wgpu::ErrorType error, wgpu::StringView) {
                if (status != wgpu::PopErrorScopeStatus::Success || error != wgpu::ErrorType::NoError)
                    checked->store(-1);
                else {
                    int waiting = 0;
                    checked->compare_exchange_strong(waiting, 1);
                }
            });
        return {Answer::State::preparing};
    }

    void retireUpscaleBytes(std::uint64_t bytes) {
        if (!bytes) return;
        if (!upscaleRetiring) upscaleRetiring = std::make_shared<std::atomic<std::uint64_t>>(0);
        upscaleRetiring->fetch_add(bytes);
        queue.OnSubmittedWorkDone(wgpu::CallbackMode::AllowSpontaneous,
            [counter = upscaleRetiring, bytes](wgpu::QueueWorkDoneStatus, wgpu::StringView) {
                counter->fetch_sub(bytes);
            });
    }

    static std::uint64_t stockBytes(const ViewImages& images) {
        const auto& image = images.history[0].texture;
        return images.temporal.bytes + (image ? std::uint64_t(image.GetWidth()) * image.GetHeight() * 16 : 0);
    }

    void releaseStock(ViewImages& images) {
        if (!images.history[0].texture && !images.temporal.bytes) return;
        retireUpscaleBytes(stockBytes(images));
        for (auto& item : images.history) {
            gpu.retire(item.texture);
            item = {};
        }
        for (auto& field : images.temporal.fields)
            gpu.retire(field);
        images.temporal = {};
        images.write = 0;
    }

    upscaling::Limits upscaleLimits() const {
        return {.sampledTextures = limits.maxSampledTexturesPerShaderStage,
                .storageTextures = limits.maxStorageTexturesPerShaderStage,
                .storageBuffers = limits.maxStorageBuffersPerShaderStage,
                .uniformBuffers = limits.maxUniformBuffersPerShaderStage,
                .samplers = limits.maxSamplersPerShaderStage, .bindGroups = limits.maxBindGroups,
                .invocations = limits.maxComputeInvocationsPerWorkgroup,
                .workgroupSizeX = limits.maxComputeWorkgroupSizeX,
                .workgroupStorage = limits.maxComputeWorkgroupStorageSize,
                .textureDimension2D = limits.maxTextureDimension2D,
                .storageBindingBytes = limits.maxStorageBufferBindingSize, .bufferBytes = limits.maxBufferSize};
    }

    void createUpscale(UpscaleView& view, bool photometric) {
        if (upscaleTier == UpscaleFormatTier::none)
            upscaleTier = gpu.HasFeature(wgpu::FeatureName::TextureFormatsTier1)
                ? UpscaleFormatTier::narrow : UpscaleFormatTier::wide;
        if (!view.part && webgpu::makeUpscale && !view.policy.refuses(2)) {
            view.part = makeUpscalePart(photometric);
            upscalePrograms = view.part->sharedPrograms();
        }
    }
    std::unique_ptr<webgpu::UpscalePart> makeUpscalePart(bool photometric) {
        auto part = webgpu::makeUpscale();
        part->create(gpu, shared(), upscaleTier, photometric, shaderDirectory / "upscaling", upscalePrograms);
        return part;
    }

    using ScenePass::hasUpscaleCameras;

    passes::temporal::UpscaleHost::Answer prepareUpscaleCamera() {
        using Answer = passes::temporal::UpscaleHost::Answer;
        std::string error;
        const auto status = prepareUpscaleCameras(shaderDirectory / "upscaling", error);
        if (status == UpscaleCameraStatus::pending) return {Answer::State::preparing};
        if (status == UpscaleCameraStatus::failed) return {Answer::State::refused, UpscaleReason::evaluationFailed, std::move(error)};
        if (atmosphere.view) {
            try {
                sky.createAtmosphere(shared(), {sceneLayout});
            } catch (const std::exception& e) {
                return {Answer::State::refused, UpscaleReason::programMissing, e.what()};
            }
        }
        return {};
    }
    void retryUpscaleCamera() { retryUpscaleCameras(); }

    // Images for another window size or view profile. WebGPU reports allocation failures after the requesting frame, so
    // the current images stay in use until the new ones are confirmed.
    webgpu::NextWindow nextWindow;
    webgpu::LeavingImages leaving;
    webgpu::WindowShape wanted;
    passes::visibility::LateImages<webgpu::WindowShape> lateImages;
    webgpu::ScaledPicture earlier; // The scene at its previous size, for a canvas with a new size.
    webgpu::SubmissionCheck windowImages; // For images used immediately: the first ones, and those with Config::repeatable.
    std::string imagesReason, pictureReason;
    bool windowDrew = false;

    [[nodiscard]] webgpu::WindowShape shape() const { return {size.width, size.height, profile}; }

    // Returns whether the images changed.
    bool configureViews(const ViewProfile& views) {
        checkEdits();
        checkMaps();
        std::vector<RenderTarget> shapes;
        for (const auto& item : display.items)
            shapes.push_back(item.shape);
        const auto old = std::exchange(profile, views);
        try {
            (void)shareViews(shapes, camera.samples);
        } catch (...) {
            profile = old;
            throw;
        }
        profile = old;
        wanted.views = views;
        return repeatable && replaceWindow();
    }
    bool resize(unsigned w, unsigned h) {
        checkEdits();
        checkMaps();
        if (!w || !h)
            throw std::invalid_argument("Invalid pipeline extent");
        fog.validate({w, h}, storageLimit, "WebGPU");
        // Render targets keep their own size, images and history.
        if (!place(w, h))
            return false;
        const bool first = !camera.window.hdr.texture;
        wanted = {w, h, first ? profile : wanted.views};
        return (repeatable || first) && replaceWindow();
    }
    bool replaceWindow() {
        if (wanted == shape())
            return false;
        windowImages.observe(gpu, [&] { makeNext(false); });
        takeNext();
        return true;
    }

    // Returns whether the images changed. Only a `view` requests new ones, once before it draws.
    bool settle(bool view) {
        using Late = decltype(lateImages);
        for (bool taken = false;;) {
            const auto answer = !nextWindow.grant.asked()    ? leaving || nextTargets.grant.asked() ? Late::Answer::later : Late::Answer::none
                                : nextWindow.grant.pending() ? Late::Answer::later
                                : nextWindow.grant.refused() ? Late::Answer::no
                                : nextUpscale()              ? Late::Answer::yes
                                                             : Late::Answer::later;
            if (answer == Late::Answer::none && !view)
                return taken;
            switch (lateImages.next(shape(), wanted, answer)) {
            case Late::Step::stay:
                return taken;
            case Late::Step::ask:
                // It belongs to the current images and would need memory in addition to the new ones.
                dropHistory();
                // Allocate the small image first. Without it the window stays empty until the large ones are ready.
                if (canvas.width != size.width || canvas.height != size.height) {
                    earlier.retry(gpu);
                    (void)earlierPicture(hdrActive);
                }
                try {
                    nextWindow.grant.ask(gpu, [&] { makeNext(true); });
                } catch (const std::exception& error) {
                    nextWindow.fault = error.what(); // Treated as a failed allocation.
                }
                return taken;
            case Late::Step::take:
                leaving.begin(queue);
                if (current()) {
                    takeNext();
                    lateImages.done();
                    taken = true;
                } else {
                    discardNext(); // The render targets or the sample count changed in the meantime.
                }
                break;
            case Late::Step::drop:
                if (answer == Late::Answer::yes)
                    leaving.begin(queue);
                else if (wanted != shape()) // Otherwise the game has what it wants again, and nothing is missing.
                    refuseNext();
                discardNext();
                break;
            }
        }
    }
    // Whether the upscaler is ready for the next images. Until then the current one stays in use.
    bool nextUpscale() {
        using State = webgpu::UpscalePart::Status::State;
        auto& next = nextWindow;
        if (!std::exchange(next.askedUpscale, true)) {
            if (!next.sized || upscales.empty() || !upscales[0].part || upscales[0].part->status().state != State::ready || camera.samples != 1)
                return true;
            const auto& view = upscales[0];
            const upscaling::Extent output{next.shape.width, next.shape.height};
            next.upscale = makeUpscalePart(lit);
            next.upscale->prepareSpatial(upscaleInputs(next.window));
            next.upscale->prepare(upscaling::renderSize(output, view.asked.mode), output, view.asked.snapshot);
        }
        if (!next.upscale)
            return true;
        next.upscale->progress(upscales[0].asked.room);
        const auto state = next.upscale->status().state;
        if (state == State::failed)
            dropUpscale(next.upscale); // The view requests it again at its new size and receives the reason.
        return state != State::preparing;
    }
    static webgpu::UpscalePart::Inputs upscaleInputs(const ViewImages& images) {
        return {images.hdr.texture, images.motion.texture, images.depth.texture, images.reflected()};
    }
    void dropUpscale(std::unique_ptr<webgpu::UpscalePart>& part) {
        if (!part)
            return;
        part->release();
        retireUpscaleBytes(part->status().bytes);
        part.reset();
    }
    void refuseNext() {
        const auto pixels = [](unsigned w, unsigned h) { return std::to_string(w) + " x " + std::to_string(h); };
        const auto& next = nextWindow;
        webgpu::explain(imagesReason, next.fault.empty() ? next.grant.fault() : next.fault,
                        next.sized ? "a window of " + pixels(next.shape.width, next.shape.height) : "another view profile",
                        !next.sized         ? "The earlier one stays"
                        : earlier.refused() ? "It stays empty"
                                            : "It shows the scene at " + pixels(size.width, size.height));
    }

    // `history` also allocates the temporal history that the first window frame would otherwise request.
    void makeNext(bool history) {
        nextWindow.shape = wanted;
        nextWindow.sized = wanted.width != size.width || wanted.height != size.height;
        const wgpu::Extent3D extent{wanted.width, wanted.height, 1};
        const auto old = std::exchange(profile, wanted.views);
        const auto add = [&](const Camera& view, const ViewImages& images, ViewImages& out, wgpu::Extent3D pixels,
                             const TemporalBuffers& kept, const passes::view::Share& share) {
            out = images;
            out.reflect = {};
            out.temporal = kept;
            completeView(view, pixels, out, share);
        };
        try {
            // A failed history does not delay the other images. The window then requests it separately.
            if (const gpu::rhi::Extent pixels{wanted.width, wanted.height};
                history && (camera.window.temporal.bytes || (windowDrew && wanted.views != old && !historyWait.refused())) && reconstruction && !field &&
                (upscales.empty() || !upscales[0].policy.missesHistory()))
                nextWindow.window.temporal = makeHistory(extent, historyWait.fits(windowShare(extent, camera.samples).history, pixels));
            const auto kept = nextWindow.window.temporal;
            if (nextWindow.sized) {
                fillViewImages(camera, extent, kept, nextWindow.window, windowShare(extent, camera.samples));
                if (spareCamera && !lazyRaster)
                    fillViewImages(*spareCamera, extent, kept, nextWindow.spare, windowShare(extent, spareCamera->samples));
            } else {
                add(camera, camera.window, nextWindow.window, extent, kept, windowShare(extent, camera.samples));
                if (spareCamera && spareCamera->window.hdr.texture)
                    add(*spareCamera, spareCamera->window, nextWindow.spare, extent, kept, windowShare(extent, spareCamera->samples));
            }
            if (wanted.views != old) {
                std::vector<RenderTarget> shapes;
                for (const auto& item : display.items)
                    shapes.push_back(item.shape);
                const auto shares = shareViews(shapes, camera.samples);
                nextWindow.targets.reserve(shapes.size());
                for (std::size_t i = 0; i < shapes.size(); ++i) {
                    const wgpu::Extent3D pixels{shapes[i].width, shapes[i].height, 1};
                    add(camera, display.items[i].scene, nextWindow.targets.emplace_back(), pixels, makeHistory(pixels, shares[i].history), shares[i]);
                }
            }
        } catch (...) {
            profile = old;
            throw;
        }
        profile = old;
    }
    // Whether the new images still match the render targets and the scene sample count in use.
    bool current() const {
        const auto same = [](const ViewImages& a, const ViewImages& b) { return a.hdr.texture.Get() == b.hdr.texture.Get(); };
        if (nextWindow.shape.views != profile && !std::ranges::equal(nextWindow.targets, display.items, same, {}, &DisplayTarget::scene))
            return false;
        return nextWindow.sized ? nextWindow.window.hdr.texture.GetSampleCount() == camera.samples : same(nextWindow.window, camera.window);
    }
    void discardNext() {
        // In a set that is not `sized`, only the additions of the profile are new.
        const auto retire = [&](ViewImages& images, bool whole) {
            DisplayTarget holder;
            if (whole)
                holder.scene = std::move(images);
            else
                holder.scene.temporal = images.temporal, holder.scene.reflect = images.reflect;
            holder.retire(gpu, false);
        };
        nextWindow.spare.temporal = {}; // Shared with the window.
        retire(nextWindow.window, nextWindow.sized);
        retire(nextWindow.spare, nextWindow.sized);
        for (auto& images : nextWindow.targets)
            retire(images, false);
        dropUpscale(nextWindow.upscale);
        nextWindow = {};
    }
    std::uint64_t nextUpscaleBytes() const { return nextWindow.upscale ? nextWindow.upscale->status().bytes : 0; }
    std::uint64_t nextBytes() const {
        const auto count = [&](const ViewImages& images, bool whole) {
            ViewImages added;
            added.temporal = images.temporal, added.reflect = images.reflect;
            return rasterImageBytes(whole ? images : added);
        };
        auto bytes = earlier.bytes() + count(nextWindow.window, nextWindow.sized) + count(nextWindow.spare, nextWindow.sized) - nextWindow.spare.temporal.bytes;
        for (const auto& images : nextWindow.targets)
            bytes += count(images, false);
        return bytes + nextUpscaleBytes() + nextHistory.buffers.bytes;
    }

    void takeNext() {
        auto made = std::exchange(nextWindow, {});
        profile = made.shape.views;
        dropHistory(); // It was allocated for the previous size or profile.
        if (made.window.temporal.bytes)
            historyWait.granted();
        else
            historyWait = {};
        const auto replace = [](ViewImages& images, const ViewImages& other) {
            const auto reflections = std::exchange(images.reflect, other.reflect);
            images.temporal = other.temporal;
            if (reflections)
                reflections->destroy();
        };
        for (std::size_t i = 0; i < made.targets.size(); ++i) {
            auto& scene = display.items[i].scene;
            const auto detail = scene.temporal;
            replace(scene, made.targets[i]);
            detail.destroy();
        }
        if (!made.sized) {
            if (lazyRaster) retryRaster();
            const auto detail = camera.window.temporal;
            replace(camera.window, made.window);
            if (made.spare.hdr.texture)
                replace(spareCamera->window, made.spare);
            detail.destroy();
            return;
        }
        size = {made.shape.width, made.shape.height, 1};
        discardRasterCandidate();
        if (!upscales.empty()) {
            auto& view = upscales[0];
            discardStock(view);
            if (made.upscale) {
                dropUpscale(view.part);
                view.part = std::move(made.upscale);
            } else if (view.part) {
                view.part->release();
            }
        }
        camera.window.temporal.destroy();
        if (camera.window.reflect)
            camera.window.reflect->destroy();
        const auto old = std::exchange(camera.window, made.window);
        old.retire(gpu);
        gpu.retire(depth.texture);
        depth = camera.window.depth;
        if (spareCamera && !lazyRaster) {
            // Only one profile records at a time. Switching profiles always cuts history.
            const auto spare = std::exchange(spareCamera->window, made.spare);
            if (spare.reflect)
                spare.reflect->destroy();
            spare.retire(gpu);
            gpu.retire(spare.depth.texture);
        }
    }

    // Returns whether the shadow pages changed.
    bool replacePages(unsigned side) {
        if (!repeatable)
            return false; // settlePages requests and activates them.
        pageCheck.observe(gpu, [&] { askPages(side); });
        takePages();
        return true;
    }
    // Like settle, for the shadow page size that a view requests.
    bool settlePages(unsigned side) {
        using Late = decltype(latePages);
        while (pageImages.side) {
            const auto answer = !nextPages.grant.asked()    ? leaving ? Late::Answer::later : Late::Answer::none
                                : nextPages.grant.pending() ? Late::Answer::later
                                : nextPages.grant.refused() ? Late::Answer::no
                                                            : Late::Answer::yes;
            switch (latePages.next(pageImages.side, side, answer)) {
            case Late::Step::stay:
                return false;
            case Late::Step::ask:
                try {
                    nextPages.grant.ask(gpu, [&] { askPages(side); });
                } catch (const std::exception& error) {
                    nextPages.fault = error.what(); // Treated as a failed allocation.
                }
                return false;
            case Late::Step::take:
                leaving.begin(queue);
                if (nextPages.images.side != side) { // The requested size changed again in the meantime.
                    dropPages();
                    break;
                }
                takePages();
                latePages.done();
                return true;
            case Late::Step::drop:
                if (answer == Late::Answer::no)
                    refusePages();
                else
                    leaving.begin(queue);
                dropPages();
                break;
            }
        }
        return false;
    }
    void refusePages() {
        const auto pixels = [](unsigned side) { return std::to_string(side) + " x " + std::to_string(side); };
        webgpu::explain(pagesReason, nextPages.fault.empty() ? nextPages.grant.fault() : nextPages.fault,
                        "shadow pages of " + pixels(nextPages.images.side), "Those of " + pixels(pageImages.side) + " stay");
    }

    // Attachment for the scene while the canvas has another size. Null when it cannot be allocated.
    const Image* earlierPicture(bool hdr) {
        if (earlier.fit(gpu, size, hdr ? HDR : OUTPUT))
            return &earlier.picture();
        webgpu::explain(pictureReason, earlier.fault(),
                        "the scene of " + std::to_string(size.width) + " x " + std::to_string(size.height) + " in a window of another size",
                        "The window stays empty");
        return nullptr;
    }

    // Allocated bytes, including partially built candidates. Views may also contain scene colour copies and reflection
    // images at the same sample count.
    static std::uint64_t rasterImageBytes(const ViewImages& images) {
        std::uint64_t bytes = images.temporal.bytes;
        const auto texture = [&](const wgpu::Texture& image, unsigned pixelBytes) {
            if (image)
                for (unsigned mip = 0; mip < image.GetMipLevelCount(); ++mip)
                    bytes += std::uint64_t(std::max(1u, image.GetWidth() >> mip)) *
                             std::max(1u, image.GetHeight() >> mip) * image.GetSampleCount() * pixelBytes;
        };
        for (const auto& image : {images.hdr.texture, images.motion.texture,
                                 images.history[0].texture, images.history[1].texture}) texture(image, 8);
        texture(images.depth.texture, 4);
        for (const auto& frame : images.frames)
            if (frame) bytes += frame.GetSize();
        if (images.colour)
            bytes += decltype(sceneCopy)::bytes(images.colour->picture.size, bool(images.colour->picture.distance.texture));
        if (images.reflect) {
            const auto& r = *images.reflect;
            const auto& t = r.trace;
            for (const auto* image : {&t.result, &t.before.color, &t.before.bounds, &t.mirrored.color, &t.mirrored.bounds, &t.history[0], &t.history[1]})
                texture(image->texture, 8);
            texture(r.radiance.texture, 8), texture(r.motion.texture, 8), texture(r.depth.texture, 4);
            for (const auto* buffer : {&t.tiles, &t.counts})
                if (buffer->buffer) bytes += buffer->buffer.GetSize();
        }
        return bytes;
    }
    std::uint64_t rasterCandidateBytes() const {
        return rasterImageBytes(rasterCandidate.images) + targetBytes(rasterCandidate.targets, rasterCandidate.replaceTargets);
    }
    // Bytes of images that no frame uses yet.
    static std::uint64_t targetBytes(const DisplayTargets& set, bool pictures) {
        std::uint64_t bytes = 0;
        for (const auto& target : set.items) {
            bytes += rasterImageBytes(target.scene);
            if (pictures && target.texture)
                bytes += std::uint64_t(target.shape.width) * target.shape.height * 4;
        }
        return bytes;
    }
    void retireRasterImages(ViewImages& images) {
        retireUpscaleBytes(rasterImageBytes(images));
        DisplayTarget holder;
        holder.scene = std::move(images);
        holder.retire(gpu, false);
        images = {};
    }
    void discardRasterCandidate() {
        retireUpscaleBytes(rasterCandidateBytes());
        DisplayTarget window;
        window.scene = std::move(rasterCandidate.images);
        window.retire(gpu, false);
        for (const auto& target : rasterCandidate.targets.items)
            target.retire(gpu, rasterCandidate.replaceTargets);
        rasterCandidate = {};
    }
    void retryRaster() {
        discardRasterCandidate();
        farthest.retryPrograms(shared());
    }
    // Render targets change their sample count together with the window, so their edits count as well.
    void askRaster(const Pipeline& owner) {
        auto edits = owner.direct.upscale->edits;
        for (const auto& view : owner.views) edits += view->history.upscale->edits;
        if (sampleSwitch.ask({{owner.width, owner.height}, edits, owner.targetTries, owner.viewSet})) retryRaster();
    }
    bool prepareRasterPrograms(Camera& next) {
        bool ready = prepareRasterAuxiliary(next.samples);
        if (farthest.ready() && farthest.state(shared(), next.samples) == rhi::Compiled::refused) {
            sampleSwitch.refuse(UpscaleReason::evaluationFailed,
                                "The graphics driver refused the requested raster profile's depth kernel: " + farthest.fault(shared(), next.samples));
            return false;
        }
        for (const auto& program : next.deferred) {
            program.want();
            if (program.refused()) {
                sampleSwitch.refuse(UpscaleReason::evaluationFailed, "The graphics driver refused the requested raster profile");
                return false;
            }
            ready &= program.ready() || program.sleeping();
        }
        return ready;
    }
    void swapSun() {
        if (!spareSun)
            return;
        std::swap(sun, *spareSun);
        ++sceneGeneration;
    }
    bool switchRaster() {
        if (lazyRaster && spareCamera)
            return prepareRasterTargets(spareCamera->samples);
        // Without the option both image sets are retained and switched synchronously.
        swapSun();
        if (spareCamera) {
            std::swap(camera, *spareCamera);
            depth = camera.window.depth;
        }
        camera.window.write = 0;
        return true;
    }

    // Called once per scene edit.
    void bindLobes(bool images = true) {
        if (!lobeLayout)
            return;
        detail::LobePlan plan(scene);
        // Without new images or bindings the groups are kept. New plain materials share one.
        if (!images && plainLobes && plan.extends(lobePlan)) {
            for (auto m = lobePlan.rows.size(); m < plan.rows.size(); ++m)
                materials[m].lobes = plainLobes;
            lobePlan = std::move(plan);
            return;
        }
        const auto maps = render::boundLobeMaps(scene);
        for (size_t m = 0; m < maps.size(); ++m)
            for (size_t i = 0; scene.materials[m].lobes.active() && i < maps[m].size(); ++i)
                if (maps[m][i] >= sceneViews.size() || !sceneViews[maps[m][i]])
                    throw std::invalid_argument("Material '" + scene.materials[m].name + "': MaterialLobes::" +
                                                (i == 0 && scene.materials[m].lobes.scatterMap >= 0 ? "scatterMap"
                                                                                                    : render::MaterialLobes::mapNames[i]) +
                                                " needs a 2D texture");
        lobeImages = {plan, lobeImages, [&](unsigned map) { return LobeView{sceneViews.at(map)}; }, [&](std::span<const detail::LobePlan::Pair> pairs) {
            std::vector<wgpu::TextureView> made;
            for (const auto& pair : pairs)
                made.push_back(uploadMap(plan.together(scene, pair)));
            return made;
        }};
        const auto bound = [&](const detail::LobePlan::Row& row) {
            const auto at = [&](unsigned i) { return bind(i, row[i].pair < 0 ? sceneViews.at(row[i].map) : lobeImages.at(plan.pairs[size_t(row[i].pair)])); };
            return group(plan.packed ? lobeLayout : independentLayout, {at(0), at(1), at(2), at(3), at(4), at(5)});
        };
        // A host can enable lobes on a plain material between two edits. It is drawn from the next frame, with neutral
        // maps until the scene is edited.
        plainLobes = bound(plan.plain);
        for (size_t m = 0; m < materials.size(); ++m)
            materials[m].lobes = scene.materials[m].lobes.active() ? bound(plan.rows[m]) : plainLobes;
        lobePlan = std::move(plan);
    }

    // Creates the programs of passes/scene-programs.hpp in the order of that list. The first image waits for the ones
    // it needs, and the others compile after them. With a second sample count, its camera programs follow those of the
    // first.
    void makeScenePrograms(const Config& cfg, const Quality& quality) {
        onlyCounted = quality.fixedMaterials;
        repeatable = cfg.repeatable;
        // A discard in the camera program disables hidden surface removal on tile-based GPUs and early depth tests on
        // desktop GPUs. A depth prepass of these surfaces leaves only the front one to shade. Measured as faster on
        // Apple and NVIDIA GPUs. On other GPUs the second geometry pass may cost more than it saves.
        wgpu::AdapterInfo info;
        gpu.GetAdapterInfo(&info);
        const std::string_view vendor(info.vendor);
        tiled = vendor == "apple";
        measured = tiled || vendor == "nvidia";
        // Light points need the depth prepass on every GPU. So do the reflection pass, which draws only the reflective
        // surfaces behind it, clusters, which a later model can add, and occlusion culling.
        const bool ahead = quality.photometric && !quality.differentialMotion &&
                           (measured || quality.diffuseGrid || quality.ambientOcclusion || quality.contactShadows || quality.screenReflections || clusterStore || hiding.ready());
        wgpu::ShaderModule depthPixel, holesPixel;
        if (ahead) {
            // The inline WGSL uses a prefix of Constants. The biased version
            // also reads spare[0].x after the five vectors following cutaways.
            static_assert(offsetof(detail::Constants, eyeTime) == 256 && offsetof(detail::Constants, cutaways) == 768 &&
                          sizeof(detail::Constants::cutaways) == 128 && offsetof(detail::Constants, spare) == 976);
            depthPixel = shaderModule("depth-first", depthShaders::opaque);
            holesPixel = shaderModule("depth-first cut-outs", depthShaders::cutouts<false>.data());
            if (quality.upscale)
                upscaleDepthSource(holesPixel);
        }
        // Programs of the scene and its shadows for a camera sample count.
        const auto listed = [&](unsigned samples) {
            auto own = quality;
            own.sceneSamples = samples;
            return pr::list({.quality = own, .traits = webgpu::sceneTraits,
                                 .depth = ahead,
                                 .thin = widths != nullptr, .clusters = clusterStore.has_value(), .marks = quality.outlineSamples != 0},
                                [&](const std::string& name) { return std::filesystem::exists(shaderDirectory / (name.ends_with(".txt") ? name : name + ".wgsl")); });
        };
        // Each shader module and each layout is created once.
        std::map<std::string, wgpu::ShaderModule> modules;
        const auto module = [&](const std::string& name, bool invariant = false) {
            auto& made = modules[name];
            return made ? made : made = shader(shaderDirectory, name.c_str(), invariant);
        };
        struct Layouts {
            wgpu::PipelineLayout plain, gathers;
        };
        std::map<std::pair<WGPUBindGroupLayout, WGPUBindGroupLayout>, Layouts> layouts;
        const auto groups = [&](const wgpu::BindGroupLayout& first, const wgpu::BindGroupLayout& third) -> const Layouts& {
            auto& made = layouts[{first.Get(), third.Get()}];
            if (!made.plain) {
                made.plain = third ? pipelineLayout({first, materialLayout, third}) : pipelineLayout({first, materialLayout});
                if (clusterStore)
                    made.gathers = gatheringLayout(first, third);
            }
            return made;
        };
        // Sun map, shadow page and outline programs. They do not depend on the camera sample count.
        const auto casts = [](Look look) { return look == Look::sun || look == Look::page || look == Look::solidPage || look == Look::marks; };
        const auto described = [&](std::span<const pr::Program> all, const pr::Program& of) {
            const auto [shader, lobes] = of.surface;
            const bool sun = of.look == Look::sun, paged = !sun && casts(of.look),
                       alone = of.look == Look::depth || of.look == Look::cutDepth;
            // Bindings in addition to the material maps. Depth-only programs are stock, also for a host shader.
            const wgpu::BindGroupLayout none;
            const auto& third = lobes != pr::Lobes::none ? sun || paged ? none : lobes == pr::Lobes::packed ? lobeLayout : independentLayout
                                : shader < 0 || alone    ? none
                                : shader == terrainHost  ? paged ? none : terrainLayers.layout
                                                         : pictures.layout;
            const auto& layout = groups(sun ? lightLayout : paged ? pageBindings : sceneLayout, third);
            Program program{.layout = layout.plain};
            // All camera programs of a host shader that moves vertices must produce identical depth.
            program.vertex = module(of.vertex, !sun && !paged && of.vertex.contains("material-"));
            if (alone)
                program.fragment = of.look == Look::depth ? depthPixel : holesPixel;
            else if (!of.pixel.empty())
                program.fragment = module(of.pixel);
            webgpu::describe(program, of);
            // The depth prepass and the camera program must produce identical positions.
            if (const auto form = std::ranges::find_if(all, [&](const pr::Program& other) {
                    return other.look == of.look && other.surface == of.surface && other.version == pr::Version{.corners = pr::Corners::clusters}; });
                form != all.end())
                program.gathers = {layout.gathers, module(form->vertex, !paged), !third};
            return program;
        };
        // The draws of the scene determine which programs the first frame needs. The others compile afterwards. Stage
        // reserves draws for later models as degenerate triangles, which are ignored here. When a scene has no other
        // draws, every program is needed.
        const auto shows = [&](const render::Draw& draw) {
            const auto corner = [&](unsigned i) { return scene.vertices[scene.indices[draw.firstIndex + i]].position; };
            return draw.indexCount != 3 || corner(0) != corner(1) || corner(0) != corner(2);
        };
        const bool known = std::ranges::any_of(scene.draws, shows), pack = detail::LobePlan::packs(scene);
        const auto needed = [&](const pr::Program& of) {
            const auto [shader, lobes] = of.surface;
            const bool lobed = lobes != pr::Lobes::none, over = of.look == Look::blended || of.look == Look::emitter;
            const bool shaded = of.look == Look::behind || (of.look == Look::whole && quality.photometric);
            if ((lobed && shader < 0) || !(over || shaded))
                return Counted{true, true};
            if (lobed && (lobes == pr::Lobes::packed) != pack) // The first frame draws with the current maps of the scene.
                return Counted{};
            Counted both{!known, !known};
            // Reflections also draw blended surfaces with the opaque program. See `capture` in the frame.
            const bool captured = of.look == Look::whole && quality.screenReflections;
            // A host shader has separate programs for the materials with lobes.
            const bool apart = shader >= 0 && size_t(shader) < lobedHosts.size() && lobedHosts[size_t(shader)];
            for (const auto& draw : scene.draws)
                if (const auto& m = scene.materials[draw.material]; shows(draw) && std::max(m.shader, -1) == shader && (m.blend == over || captured) &&
                                                                    (!apart || m.lobes.active() == lobed))
                    both[m.doubleSided] = true;
            return both;
        };
        const auto make = [&](webgpu::ScenePrograms& into, std::span<const pr::Program> all, const pr::Program& of) {
            const auto program = described(all, of);
            const auto counted = needed(of);
            const bool lobed = of.surface.lobes != pr::Lobes::none, stock = of.surface == pr::Surface{};
            // A program with the same shaders waits for this one, so that the browser compiles them once.
            const auto after = [&](Look other) { return &into.find(other, of.surface)->whole[counted[0] ? 0 : 1]; };
            // The upscaling variants of the drawn surfaces are created in advance, the others when a frame needs them.
            setUpscalePrewarm(of.look != Look::joint && of.look != Look::cutSamples && (!lobed || (of.surface.lobes == pr::Lobes::packed) == pack));
            webgpu::LookPrograms made;
            if (of.look == Look::whole && quality.photometric && !lobed)
                made.whole = made.brief.emplace(versions(program, counted)).whole();
            else if (of.look == Look::behind && stock)
                made.whole = made.brief.emplace(versions(program, counted, after(Look::whole))).whole();
            else if (of.look == Look::behind) // Without a complete version. Until one is ready, the surface is drawn together with its depth.
                made.brief.emplace(versions(program));
            else if (!stock && (of.look == Look::depth || (of.look == Look::emitter && !onlyCounted)))
                made.whole = asleep(program); // Created on demand. Few scenes combine filterEmissiveSphere with a host shader.
            else
                made.whole = pipelines(program, counted, of.look == Look::emitter ? after(Look::blended) : nullptr);
            if (of.look == Look::skin)
                made.brief.emplace(versions(program));
            into.at(of) = std::move(made);
            setUpscalePrewarm(true);
        };
        common = webgpu::ScenePrograms(quality.shaders.size());
        for (auto* view : {&camera, spareCamera ? &*spareCamera : nullptr}) {
            if (!view)
                continue;
            view->programs = webgpu::ScenePrograms(quality.shaders.size());
            if (view != &camera && lazyRaster)
                deferRasterPrograms(&view->deferred);
            // The other versions of a program are created when a frame needs them. See `versions` and startCamera.
            for (const auto all = listed(view->samples); const auto& of : all)
                if (of.version == pr::Version{} && (!casts(of.look) || view == &camera))
                    make(casts(of.look) ? common : view->programs, all, of);
            deferRasterPrograms(nullptr);
        }
    }

    // Versions of `whole` without the parts that a frame does not use, compiled when a frame needs them. Without
    // `counted` there is no complete program as fallback. See Versions::ready.
    Versions versions(const Program& whole, std::optional<Counted> counted = {}, const Prepared* after = nullptr) const {
        return Versions([this, whole, counted, after](unsigned parts, Versions::Drawn drawn) {
            auto version = whole;
            if (parts != detail::PART_ALL)
                version.parts = parts;
            else if (counted) // Used only during construction, while `after` is alive.
                return pipelines(version, *counted, after);
            return spare(version, drawn);
        }, repeatable, counted.has_value());
    }

    // Reserves both paths, with six maps each. Together with the copy in group 0 and the shadow pages a stage uses 16
    // textures, the default limit of WebGPU, so a camera program has no room for another. See
    // tools/sky-bindings.test.mjs.
    void reserveLobes() {
        lobeLayout = layout({sampled(0), sampled(1), sampled(2), sampled(3), sampled(4), sampled(5)});
        independentLayout = layout({sampled(0), sampled(1), sampled(2), sampled(3), sampled(4), sampled(5)});
        const std::array groups{sceneLayout, materialLayout, independentLayout};
        unsigned textures = 0, buffers = 0;
        for (const auto& g : groups) {
            textures += sampledTextures(g);
            buffers += storageBuffers(g);
        }
        if (limits.maxSampledTexturesPerShaderStage < textures || limits.maxStorageBuffersPerShaderStage < buffers ||
            limits.maxBindGroups < groups.size())
            throw std::invalid_argument("Quality::lobes needs " + std::to_string(textures) + " sampled textures and " +
                                        std::to_string(buffers) + " storage buffers per shader stage and " +
                                        std::to_string(groups.size()) + " bind groups. This WebGPU device allows " +
                                        std::to_string(limits.maxSampledTexturesPerShaderStage) + ", " +
                                        std::to_string(limits.maxStorageBuffersPerShaderStage) + " and " +
                                        std::to_string(limits.maxBindGroups));
    }
    Image viewImage(const gpu::rhi::ImageDesc& wanted) const {
        return image({wanted.size.width, wanted.size.height, 1}, gpu::rhi::deep(wanted.format) ? DEPTH : HDR, ATTACH, wanted.label, wanted.levels, wanted.samples);
    }
    // Keep every completed allocation in the candidate so a later refusal or
    // exception can retire it and account for its bytes without losing handles.
    void fillViewImages(const Camera& view, wgpu::Extent3D extent, const TemporalBuffers& history, ViewImages& v,
                        const passes::view::Share& share) {
        using passes::view::Picture;
        const auto list = passes::view::pictures({extent.width, extent.height}, view.samples);
        v.temporal = history;
        v.depth = viewImage(list[Picture::depth]);
        v.hdr = viewImage(list[Picture::light]);
        v.motion = viewImage(list[Picture::motion]);
        // Only cross into JavaScript when building a replacement set.
        const auto shape = [](const Image& image) -> mx::Attachment {
            return {{image.texture.GetWidth(), image.texture.GetHeight()}, image.texture.GetSampleCount()};
        };
        mx::checkAttachments({extent.width, extent.height}, view.samples, shape(v.depth), shape(v.hdr), shape(v.motion));
        if (sceneCopy.ready()) {
            v.colour = std::make_shared<SceneColour>();
            v.colour->picture = sceneCopy.picture(*effectContext, {extent.width, extent.height}, !seeing.empty());
        }
        for (unsigned i = 0; i < v.history.size(); ++i)
            v.history[i] = viewImage(list[Picture::history + i]);
        for (auto& own : v.frames)
            own = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
        completeView(view, extent, v, share);
    }

    // Adds the images of the view profile.
    void completeView(const Camera& view, wgpu::Extent3D extent, ViewImages& v, const passes::view::Share& share) {
        if (reflect.ready() && profile.screenReflections) {
            auto& r = *(v.reflect = std::make_shared<webgpu::ReflectionImages>());
            r.trace = reflect.view(*effectContext, {extent.width, extent.height});
            if (share.mirror) {
                using passes::view::Reflected;
                const auto size = detail::mirrorExtent(extent.width, extent.height);
                gpu::rhi::Extent scaled{size.x, size.y};
                r.extraBytes = share.joined;
                if (r.extraBytes) {
                    r.frontRow = passes::view::frontRow(scaled);
                    scaled = {extent.width, extent.height + r.frontRow};
                }
                const auto list = passes::view::mirrored(scaled, view.samples);
                r.radiance = viewImage(list[Reflected::light]);
                r.motion = viewImage(list[Reflected::motion]);
                r.depth = viewImage(list[Reflected::depth]);
                reflect.addMirror(*effectContext, r.trace, {size.x, size.y});
            }
            // Prepare both camera draws with the resident scene. A larger fog or
            // occlusion field or an instance-buffer replacement invalidates the cache.
            const auto& result = r.trace.result.view;
            const auto velocity = view.samples == 1 ? r.motion.view : wgpu::TextureView{};
            r.samples[0][2] = {sceneGeneration, noOcclusion, result, shadingGroup(sun, noOcclusion, {}, result, {}, velocity)};
            if (v.colour) {
                r.samples[1][2] = {sceneGeneration, noOcclusion, result,
                                   shadingGroup(sun, noOcclusion, v.colour->picture.colour.view, result)};
                if (v.history[0].texture)
                    for (unsigned i = 0; i < 2; ++i)
                        v.colour->travel[i][2] = {sceneGeneration, noOcclusion, v.history[i].view,
                                                  shadingGroup(sun, noOcclusion, v.colour->picture.colour.view, v.history[i].view)};
            }
        }
    }

    // Bytes of a render target without its subsurface scattering images.
    std::uint64_t targetImages(std::size_t index, bool upscale = true) const {
        const auto& item = display.items[index];
        const auto mirror = item.scene.mirrored()
                                ? detail::mirrorBytes(item.shape.width, item.shape.height, camera.samples, temporalMirror) : 0;
        auto bytes = passes::temporal::targetBytes(item.shape, camera.samples, profile.screenReflections) + item.scene.temporal.bytes +
                     item.scene.mirrorExtra() + mirror;
        if (!upscales.empty() && !item.scene.history[0].texture)
            bytes -= std::uint64_t(item.shape.width) * item.shape.height * 16;
        if (upscale && index + 1 < upscales.size() && upscales[index + 1].part)
            bytes += upscales[index + 1].part->status().bytes;
        return bytes;
    }
    // The scattering images of a render target count toward the memory budget of all targets.
    bool scatterFits(unsigned slot, unsigned w, unsigned h) const {
        return passes::scatter::fits(slot, scatter.fits(slot, w, h), {w, h}, camera.samples,
                                     display.items.size(), passes::temporal::targetBudget, [&](unsigned i, bool replacing) {
                                         return targetImages(i) + (replacing ? 0 : scatter.bytes(1 + i));
                                     });
    }

    void requireFixedMaps() const {
        if (mapsEnabled)
            throw std::logic_error("Display targets require Quality::materialMaps = false");
    }

    // Build without replacing any live binding. A profile change borrows the output images, so a skipped target keeps
    // its previous image.
    wgpu::CommandBuffer buildTargets(std::span<const RenderTarget> list, const Camera& view,
                                    std::span<const passes::view::Share> shares, DisplayTargets& next,
                                    bool reusePictures, bool submitClear) {
        wgpu::CommandBuffer commands;
        if (list.empty()) return commands;
        const wgpu::TextureFormat decoded = wgpu::TextureFormat::BGRA8UnormSrgb;
        const auto encoder = reusePictures ? wgpu::CommandEncoder{} : gpu.CreateCommandEncoder();
        next.items.reserve(list.size());
        for (const auto& shape : list) {
            // Store each handle immediately so a later refusal keeps no orphaned allocation.
            auto& target = next.items.emplace_back();
            target.shape = shape;
            const wgpu::Extent3D extent{shape.width, shape.height, 1};
            if (reusePictures) {
                const auto& old = display.items[next.items.size() - 1];
                target.texture = old.texture;
                target.view = old.view;
                target.albedo = old.albedo;
            } else {
                const wgpu::TextureDescriptor desc{.label = "HDR display target", .usage = ATTACH,
                    .dimension = wgpu::TextureDimension::e2D, .size = extent, .format = OUTPUT,
                    .viewFormatCount = 1, .viewFormats = &decoded};
                target.texture = gpu.CreateTexture(&desc);
                target.view = target.texture.CreateView();
                const wgpu::TextureViewDescriptor albedo{.format = decoded};
                target.albedo = target.texture.CreateView(&albedo);
            }
            const auto& share = shares[next.items.size() - 1];
            auto& images = target.scene;
            fillViewImages(view, extent, makeHistory(extent, share.history), images, share);
            if (!reusePictures) {
                // The clear stays unsubmitted until the candidate's scope accepts it.
                auto color = attachment(target.view);
                color.clearValue = {0, 0, 0, 1};
                const wgpu::RenderPassDescriptor clear{.label = "HDR display target clear",
                    .colorAttachmentCount = 1, .colorAttachments = &color};
                beginPass(encoder, clear).End();
            }
        }
        if (encoder) {
            if (submitClear) ScenePass::submit(encoder);
            else commands = encoder.Finish();
        }
        next.rendered = reusePictures ? display.rendered : std::vector<uint8_t>(list.size(), 0);
        next.monitor = reusePictures ? display.monitor : monitorMaterials(next.items);
        return commands;
    }

    // Persistent state of the target views, apart from their images.
    void forgetTargets() {
        for (unsigned i = 1; i < po::viewSlots; ++i) {
            if (mapping.ready())
                mapping.forget(*effectContext, i);
            passes::releaseView(i, *this, openSky, falling, farthest, hiding, hideWaits, picks, camera.post);
            uncovered[i] = {};
            if (spareCamera)
                spareCamera->post.release(i);
        }
    }

    void acceptTargets(DisplayTargets& next, bool replacement) {
        forgetTargets();
        std::swap(display, next);
        hudPass.forget();
        // A new scene-image generation never inherits another generation's history.
        for (unsigned i = 1; i < upscales.size(); ++i) {
            discardStock(upscales[i]);
            if (upscales[i].part) retireUpscaleBytes(upscales[i].part->status().bytes);
        }
        if (!upscales.empty()) upscales.resize(1);
        for (const auto& old : next.items) {
            if (lazyRaster) {
                retireUpscaleBytes(rasterImageBytes(old.scene) +
                    (replacement ? std::uint64_t(old.shape.width) * old.shape.height * 4 : 0));
                old.retire(gpu, replacement);
            } else old.destroy();
        }
        // The browser frees them after the frames in flight. Another set or size is allocated after that.
        if (!lazyRaster && !repeatable && !next.items.empty())
            leaving.begin(queue);
    }

    void configureTargets(std::span<const RenderTarget> list) {
        requireFixedMaps();
        wgpu::Limits supported;
        if (gpu.GetLimits(&supported) != wgpu::Status::Success)
            throw std::runtime_error("WebGPU device limits unavailable");
        detail::validateTargets(list, materials.size(), supported.maxTextureDimension2D);
        for (const auto& target : list) fog.validate({target.width, target.height}, storageLimit, "WebGPU");
        const auto shares = shareViews(list, lazyRaster ? 1 : camera.samples);
        if (!list.empty() && bent)
            throw std::logic_error("Display targets require Quality::computeBend = false");
        if (!list.empty())
            ensureHud();
        if (lazyRaster) {
            // The shared caller commits its logical views after this returns.
            // Their requests select the sample count at the next frame gate.
            std::vector<RenderTarget> next(list.begin(), list.end());
            retryRaster();
            targetRequest = std::move(next);
            return;
        }
        const bool here = std::ranges::equal(list, display.items, {}, {}, &DisplayTarget::shape);
        if (here && !targetRequest) return;
        std::vector<RenderTarget> next(list.begin(), list.end());
        dropTargets();
        targetRequest.reset();
        targetReason.clear();
        targetWait = {};
        if (!here && (repeatable || list.empty())) {
            DisplayTargets made;
            (void)buildTargets(list, camera, shares, made, false, true);
            acceptTargets(made, true);
            return;
        }
        // The current images are reused by other views, each of which starts without a history.
        forgetTargets();
        std::ranges::fill(display.rendered, std::uint8_t(0));
        if (here) return;
        targetRequest = std::move(next);
    }
    void askTargets(bool finer = true) {
        nextTargets.views = profile;
        try {
            nextTargets.grant.ask(gpu, [&] {
                auto shares = shareViews(*targetRequest, camera.samples);
                if (!finer)
                    for (auto& share : shares)
                        share.history = 0;
                nextTargets.clear = buildTargets(*targetRequest, camera, shares, nextTargets.set, false, false);
            });
        } catch (const std::exception& error) {
            nextTargets.fault = error.what(); // Treated as a failed allocation.
        }
    }
    // Not used by any frame, so their memory is released immediately.
    void dropTargets() {
        for (const auto& target : nextTargets.set.items)
            target.destroy();
        nextTargets = {};
    }
    // Call once before each view that begins a frame. Returns whether the targets have new images, or nothing when no
    // result is available.
    std::optional<bool> settleTargets() {
        auto& next = nextTargets;
        if (!targetRequest || lazyRaster || next.grant.pending())
            return {};
        if (!next.grant.asked()) { // Window images and the release of old ones take precedence.
            if (!nextWindow.grant.asked() && !leaving && !targetWait.next())
                askTargets();
            return {};
        }
        if (next.views != profile) { // The view profile of the window changed in the meantime. The next view requests them again.
            dropTargets();
            return {};
        }
        if (next.grant.refused()) {
            const bool finer = std::ranges::any_of(next.set.items, [](const auto& target) { return target.scene.temporal.bytes != 0; });
            const auto fault = next.fault.empty() ? next.grant.fault() : next.fault;
            dropTargets();
            if (finer) { // Retry without the higher-resolution histories.
                askTargets(false);
                return {};
            }
            webgpu::explain(targetReason, fault, "these render targets", display.items.empty() ? "They stay black" : "The earlier ones stay");
            targetWait.refuse();
            return false;
        }
        queue.Submit(1, &next.clear);
        next.set.monitor = monitorMaterials(next.set.items); // An edit can have changed the materials since the request.
        auto made = std::exchange(next, {});
        targetRequest.reset();
        targetReason.clear();
        acceptTargets(made.set, true);
        return true;
    }

    bool prepareRasterTargets(unsigned samples) {
        const bool changingProfile = samples != camera.samples;
        if (!changingProfile && !targetRequest) return true;
        if (rasterCandidate.checked && rasterCandidate.samples != samples) retryRaster();
        if (sampleSwitch.rests()) return false;
        sampleSwitch.hold(UpscaleReason::notPrepared, "The browser is preparing the requested camera and render targets");
        if (changingProfile && (!spareCamera || spareCamera->samples != samples)) {
            sampleSwitch.hold(UpscaleReason::combinationUnsupported, "The requested camera sample count has no prepared raster profile");
            return false;
        }
        auto& nextCamera = changingProfile ? *spareCamera : camera;
        if (!prepareRasterPrograms(nextCamera)) return false;
        auto& candidate = rasterCandidate;
        if (!candidate.checked) {
            std::vector<RenderTarget> retained;
            if (!targetRequest)
                for (const auto& target : display.items) retained.push_back(target.shape);
            const auto& list = targetRequest ? *targetRequest : retained;
            std::vector<passes::view::Share> shares;
            try {
                shares = shareViews(list, samples);
            } catch (const std::length_error& error) {
                sampleSwitch.refuse(UpscaleReason::memoryBudget, error.what());
                return false;
            }
            candidate.samples = samples;
            candidate.replaceTargets = targetRequest.has_value();
            candidate.checked = std::make_shared<std::atomic<int>>(0);
            gpu.PushErrorScope(wgpu::ErrorFilter::OutOfMemory);
            try {
                if (changingProfile)
                    fillViewImages(nextCamera, size, {}, candidate.images, windowShare(size, samples));
                candidate.clear = buildTargets(list, nextCamera, shares, candidate.targets,
                                               !candidate.replaceTargets, false);
            } catch (const std::exception& error) {
                candidate.checked->store(-1);
                candidate.failure = UpscaleReason::evaluationFailed;
                candidate.fault = error.what();
            }
            gpu.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                [checked = candidate.checked](wgpu::PopErrorScopeStatus status, wgpu::ErrorType error, wgpu::StringView) {
                    if (status != wgpu::PopErrorScopeStatus::Success || error != wgpu::ErrorType::NoError)
                        checked->store(-1);
                    else { int waiting = 0; checked->compare_exchange_strong(waiting, 1); }
                });
            return false;
        }
        const int checked = candidate.checked->load();
        if (!checked) return false;
        if (checked < 0) {
            const auto failure = candidate.failure;
            auto fault = std::move(candidate.fault);
            discardRasterCandidate();
            sampleSwitch.refuse(failure, failure == UpscaleReason::memoryRefused
                ? "The graphics driver refused the requested camera and render-target images" : std::move(fault));
            return false;
        }
        // Clear only the newly accepted output pictures, before exposing their feeds.
        if (candidate.clear) queue.Submit(1, &candidate.clear);
        if (changingProfile) {
            nextCamera.window = std::move(candidate.images);
            nextCamera.deferred.clear();
            swapSun();
            std::swap(camera, *spareCamera);
            depth = camera.window.depth;
            retireRasterImages(spareCamera->window);
        }
        acceptTargets(candidate.targets, candidate.replaceTargets);
        candidate = {};
        targetRequest.reset();
        ++targetGeneration;
        sampleSwitch.done();
        return true;
    }

    // Count window frames once, regardless of how many targets were drawn for the HUD.
    void checkDisplay() {
        if (po::checkDisplay(request.hdr, true, checks)) {
            checks = 0;
            evaluate();
        }
    }

    void presentTargets(const Hud& overlay, glm::vec4 clear) {
        checkEdits();
        validateLighting({.clear = clear});
        requireFixedMaps();
        ensureHud();
        // A rejected HUD leaves the recorded views ready for another present. The caller has checked its targets.
        std::array<uint8_t, maxTargets> declared;
        declared.fill(1);
        detail::checkHud(overlay.quads(), formats(), std::span(declared).first(targetRequest ? targetRequest->size() : display.items.size()));
        checkDisplay();
        posing.presented();
        const auto output = acquire();
        if (!output) {
            display.recorded = 0;
            return;
        }
        webgpu::PassTimer::Submission timed(timing);
        auto encoder = gpu.CreateCommandEncoder();
        const auto view = output.CreateView();
        const po::Surface picture{reinterpret_cast<std::uintptr_t>(view.Get()), {canvas.width, canvas.height},
                                  std::uint32_t(hdrActive ? HDR : OUTPUT), hdrActive};
        clear = picture.clear(clear);
        effectContext->begin(hudTurn);
        effectContext->open();
        prepareHud(1, overlay);
        webgpu::EffectContext::Recorder recorder(encoder);
        hudPass.record(*effectContext, recorder, {.view = view, .keeps = false, .background = {clear.r, clear.g, clear.b, clear.a}});
        timed.seal(encoder);
        ScenePass::submit(encoder);
        passes::submitted(0, effectContext, hudPass);
        hudTurn ^= 1u;
        timed.sent();
        display.recorded = 0;
    }

    // The views share one pair of outline images. They have the size of the largest view, so that alternating views do
    // not reallocate them.
    glm::uvec2 largestView() const {
        glm::uvec2 out(size.width, size.height);
        for (const auto& target : display.items)
            out = glm::max(out, glm::uvec2(target.shape.width, target.shape.height));
        return out;
    }

    // Null selects the window. Throws before any queue write.
    DisplayTarget* select(const Packet& packet) {
        if (packet.target == UINT32_MAX)
            return nullptr;
        if (packet.target >= display.items.size())
            throw std::invalid_argument("Render target out of range");
        auto& target = display.items[packet.target];
        const auto expected = detail::targetViewport(packet.temporal.scale, target.shape.width, target.shape.height,
                                                     packet.upscalePrepared, packet.upscale);
        if (packet.view.screen.x != float(expected.width) || packet.view.screen.y != float(expected.height))
            throw std::invalid_argument("Prepare the view at its render target size");
        // A held window ends its frame without telling the adapter.
        if (std::exchange(display.frame, packet.windowFrame) != packet.windowFrame)
            display.recorded = 0;
        if (display.recorded >= 4 * maxTargets)
            throw std::logic_error("Present before recording more views");
        return &target;
    }

    // Each view is one submission. Queue writes to the shared frame, instance
    // and light buffers stay ordered with it, so views need no extra copies.
    std::set<int> layersMade;   // PictureLayer values whose programs were all ready in an earlier frame.
    bool record(const Packet& packet, const Lighting& lights, const Effects& effects, int wanted,
                FrameStats::Totals* stats) {
        checkEdits();
        watch.errors();
        if (const auto& stopped = watch.lost(adapterName()))
            throw DeviceLost(*stopped);
        layer = {};
        if (field) {
            field->confirm(shared());
            field->prepare(shared(), packet.field);
        }
        const auto resolvePlan = po::resolve(bool(field), effects.resolve.enabled);
        const bool useCustom = resolvePlan == po::Resolve::custom;
        auto* const target = select(packet);
        const auto poseView = posing.begin(packet.windowFrame, target != nullptr, packet.view.reset, skin);
        passes::pages::Batch pageWork;
        if (pageTable)
            pageWork = {packet.shadowWords, packet.changes, pageImages.side, pageImages.layers.size(), bool(pageImages.still.texture)};
        auto& images = target ? target->scene : camera.window;
        if (!target)
            checkDisplay();
        chosen = packet.ranges;
        const unsigned outputSlot = target ? 1 + packet.target : 0;
        if (effectContext)
            effectContext->begin(effectTurns[outputSlot]);
        const po::Mapping finishing(effects, outputSlot, hdrActive, falling && packet.weather.drops.count > 0,
                                    focus.ready());
        const po::Overlays overlays(outputSlot, packet.outline.active() && !outlinesComing(), packet.debug.active(),
                                    !hud.empty(), effects.lastPass != nullptr);
        const bool defocused = finishing.defocused, raining = finishing.rain;
        const bool linear = finishing.linear(mapping.ready());
        auto* const upscale = packet.upscalePrepared && outputSlot < upscales.size() ? &upscales[outputSlot] : nullptr;
        auto* const upPart = upscale ? upscale->part.get() : nullptr;
        const auto resolveRoute = passes::temporal::route(packet.upscale.active, upPart != nullptr, upscale && upscale->policy.stockOnly(),
                                                          [] { return false; }, // Vendor upscalers are not available in a browser.
                                                          [&] { return upPart->status().spatialReady; });
        const bool fsr = resolveRoute == mx::Resolve::upscale, spatial = resolveRoute == mx::Resolve::spatial;
        beginUpscaleCamera(fsr);
        struct UpscaleSubmission {
            webgpu::UpscalePart* part;
            webgpu::UpscalePart::Ticket ticket{};
            ~UpscaleSubmission() { if (ticket.value) part->discarded(ticket); }
        } upscaleSubmission{upPart};
        const unsigned viewWidth = target ? target->shape.width : size.width;
        const unsigned viewHeight = target ? target->shape.height : size.height;
        Lighting exposed = lights;
        if (mapping.ready()) // Called for every frame of the view, so the history scale stays current across paths.
            exposed.exposure = mapping.begin(*effectContext, outputSlot, lights.exposure, packet.hostCut, finishing.automatic);
        const bool opened = openSky && effects.openSky.enabled();
        const passes::view::History last{.drawn = !target || display.rendered[packet.target], .picture = target || !historyStarts};
        const detail::ViewState known{
            .shadowResolution = sun.resolution, .firstDraw = skin.firstDraw(), .samples = camera.samples,
            .output = {viewWidth, viewHeight}, .fsr = fsr, .defocused = defocused, .supersampled = images.temporal.supersampled,
            .history = last.color(), .photometric = localData() != nullptr,
            .environment = hasEnvironment || opened,
            .strands = localData() && lobeProgram >= 0 && detail::anyHair(scene, detail::LobeRoute{lobeProgram, lobedHosts}),
            .alternate = look(Look::coverage) != nullptr, .thin = widths != nullptr, .atmosphere = atmosphere.view != nullptr,
            .pages = pageTable != nullptr, .reversed = reverse};
        checkEdits();
        checkMaps();
        // Reject CPU tail revisions and unsupported packing before acquiring.
        skinMemory.check("Unconfirmed WebGPU skinning allocation. Recreate the pipeline");
        const auto skinning = skins.profile(effects.packedMotion, effects.firstPackedDraw);
        auto* const poseOwner = poseView.owns(skinning.count) ? &skins : nullptr;
        if (skinning.count || packet.bend.count)
            (void)skin.bindPose();
        late.begin();
        const li::Bounce bounceWork(packet.diffuseCells, packet.diffuseField, packet.diffuseWide, limits.maxComputeWorkgroupsPerDimension);
        // Decide quality at full capacity so later mesh edits cannot disable light points or shadows.
        const li::Room room{auxiliaryProbes ? packet.pointsBegin() : render::lights::MAX_BYTES, auxiliaryProbes ? diffuseEnd(diffuseDraws) : render::lights::MAX_BYTES,
                            std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize)};
        // The history already holds the displayed image unless a display effect, the sky, a host program or thin draws
        // change it.
        const bool thinOverlay = po::foreground(!thin.features.empty(), packet.temporal.scale != TemporalScale::off, fsr);
        const glm::uvec2 viewSize{packet.temporal.width, packet.temporal.height};
        bool kept = false;
        passes::weather::Recording weatherRecording(opened ? openSky.get() : nullptr, falling.get(), &air);
        using PreparedView = passes::view::Prepared<detail::Constants>;
        const auto prepared = passes::view::prepare(
            detail::viewConstants(packet, exposed, effects, known), packet, exposed, effects,
            {.scene = scene, .state = known, .surfaces = {lobeProgram, lobedHosts, seeing, scatter.ready() && lobePlan.packed},
             .lights = {.points = lightPoints.ready(camera.samples) && look(Look::depth),
                        .contacts = contacts.ready(camera.samples) && look(Look::depth), .occlusion = occlusion.ready()},
             .room = room, .bounce = bounceWork,
             .behind = {.opened = opened, .panorama = sky.isPanorama(), .atmosphere = sky.isAtmosphere(), .fsr = fsr},
             .falls = bool(falling),
             .froxels = fog.ready() ? fog.froxelBytes(viewSize) : 0},
            [&] { return scatterFits(outputSlot, viewWidth, viewHeight); },
            [&](const detail::SkyWork::Inputs& inputs) -> const auto& {
                openSky->plan(outputSlot, effects.openSky, packet.camera, inputs);
                return *openSky;
            },
            [&](PreparedView& view) {
                kept = !fsr && !spatial && linear && !raining && !defocused && !atmosphere.view && !field && !useCustom &&
                       !thinOverlay && detail::showsHistory(view.frame);
                if (linear)
                    mapping.prepare(*effectContext, outputSlot, finishing, view.frame, {viewWidth, viewHeight},
                                    finishing.hdr ? state.peak / state.paperWhite : 1.f, 1.f,
                                    kept ? std::optional(webgpu::EffectContext::Source{.view = images.history[images.write].view}) : std::nullopt);
                return linear;
            },
            [&](const detail::LobeRoute& route, const detail::Constants& frame) {
                return depthHolds(packet.opaque, {packet.instances, frame}, route, target != nullptr);
            },
            [](const PreparedView&) { return RayShadowState{}; }, // WebGPU has no ray tracing.
            [&](const PreparedView&, std::uint64_t bytes) {
                if (bytes)
                    reserveLight(bytes);
            },
            [&](const PreparedView& view) {
                auto word = view.frame.occlusion;
                if (occlusion.ready()) {
                    occlusionMemory.check("Failed to allocate ambient occlusion buffers. Recreate the pipeline");
                    const auto seen = passes::view::seen(packet, last);
                    const auto prepare = [&] {
                        word = occlusion.prepare(*effectContext, outputSlot, seen, view.lights.occlude, view.lights.occluder, view.lights.first);
                    };
                    occlusion.holds(outputSlot, seen.size, view.lights.occluder) ? prepare() : occlusionMemory.observe(gpu, prepare);
                }
                return word;
            },
            [&] { return reflect.ready() && profile.screenReflections ? &images.reflect->trace.past : nullptr; });
        Submission submission(*this); // After the checks that can reject the view, which then uploads no maps.
        const auto& uniforms = prepared.frame;
        const auto& [route, inspect, copies, scatterMode] = prepared.surfaces;
        const auto& [occlude, pointWork, occluder, touching, pointsBegin, contactBegin] = prepared.lights;
        const auto& airView = prepared.air;
        const auto& [airPlan, airs] = airView;
        const auto& contactPlan = prepared.contacts;
        const auto& trace = prepared.reflection;
        const bool sees = copies.distance, needColour = copies.first, blurs = scatterMode == ScatterMode::blur;
        const auto atPoints = pointWork.selected;
        const bool points = pointWork.bytes != 0, contact = prepared.contact;
        const bool reflections = trace.active, pictured = prepared.pictured;
        lastScatter = scatterMode;
        lastContact = contact;
        lastContactLamps = contactPlan.count - unsigned(contactPlan.sun);
        lastOutlined = overlays.outline;
        const auto* const linearImage = linear && !kept ? &mapping.picture(outputSlot) : nullptr;
        const auto linearTarget = linearImage ? linearImage->view : wgpu::TextureView{};
        const st::Frame streams(skin, packet.instances, draws.size(), vertices.GetSize(), instances.GetSize(),
                                skinning.count || packet.bend.count);
        for (const auto& range : streams.skin)
            queue.WriteBuffer(vertices, range.offset, range.bytes.data(), range.bytes.size());
        const auto imageId = [](const wgpu::Texture& t) { return reinterpret_cast<std::uintptr_t>(t.Get()); };
        const auto cameraInputs = [&] {
            return mx::Inputs{imageId(images.depth.texture), imageId(images.hdr.texture), imageId(images.motion.texture),
                              {imageId(images.history[1 - images.write].texture), imageId(images.history[images.write].texture)},
                              fsr ? imageId(upPart->resultTexture()) : 0};
        };
        // WebGPU texture metadata is immutable. Query it once, then compare
        // live handle identities without crossing into JavaScript again.
        const auto contactCapacity = contact ? lightBuffer.bytes() : 0;
        const auto depthExtent = contact ? rhi::Extent{images.depth.texture.GetWidth(), images.depth.texture.GetHeight()}
                                         : rhi::Extent{};
        const auto contactSamples = contact ? images.depth.texture.GetSampleCount() : 0;
        const auto contactBinding = [&]() -> mx::Binding {
            if (!contact) return {};
            return {imageId(images.depth.texture), reinterpret_cast<std::uintptr_t>(images.depth.view.Get()),
                    depthExtent, contactSamples, reinterpret_cast<std::uintptr_t>(localData().Get()), contactCapacity,
                    contactBegin, uniforms.contact};
        };
        const mx::Camera mixed(
            {.slot = outputSlot, .samples = camera.samples, .raster = {packet.temporal.width, packet.temporal.height},
             .output = {viewWidth, viewHeight}, .reverse = reverse, .points = points,
             .occlusion = occlusion.running(), .current = occlusion.current(),
             .upscale = fsr, .spatial = spatial, .linear = linear},
            cameraInputs(), contact ? &contactPlan : nullptr, contactCapacity);
        mx::Recording cameraWork(cameraOrder, mixed, contactBinding());
        if (reflections) {
            if (packet.mirror.index != UINT32_MAX) {
                const auto mirrored = prepared.mirrored(packet.mirror, images.reflect->trace.past);
                queue.WriteBuffer(mirrorFrame, 0, &mirrored, sizeof(mirrored));
            }
            const auto surface = prepared.front();
            queue.WriteBuffer(surfaceFrame, 0, &surface, sizeof(surface));
        }
        writeFrame(std::as_bytes(std::span(&uniforms, 1)), streams.instances);
        // The resolve reads its own copy, one for each history. The next frame can then write the shared constants
        // while this resolve is still running.
        for (unsigned i = 0; i < 2; ++i)
            if (i == images.write || (!fsr && !thin.features.empty())) // The foreground reads the other copy.
                queue.WriteBuffer(images.frames[i], 0, &uniforms, sizeof(uniforms));
        if (fsr && widths) {
            const auto foreground = passes::temporal::Feedback::foreground(
                uniforms, viewWidth, viewHeight, !thin.radialCoverage && !effects.continuousLighting);
            queue.WriteBuffer(images.frames[1 - images.write], 0, &foreground, sizeof(foreground));
        }
        const webgpu::EffectContext::Source resolveFrame{.buffer = images.frames[images.write]};
        const auto opaqueDraws = thin.partition(packet.opaque, inspect, scene);
        if (opened != skyLit) {
            skyLit = opened;
            bindScene();
        }
        const bool picking = packet.store && packet.picked.active();
        auto* const feed = picking ? packet.store : packet.feed;
        const auto hides = passes::visibility::look(shared(), farthest, hiding,
            {outputSlot, viewSize, reverse, packet.view.reset, picking, uniforms.vp, packet.hidden},
            [&] { return farthest.reserve(shared(), outputSlot, viewSize); },
            [&](bool) { // covers() reserves both and determines which one is out of memory.
                const bool fits = covers(outputSlot, viewSize, packet.hidden.boxes.size(), packet.hidden.words());
                if (!fits)
                    packet.hidden.refuse(uncovered[outputSlot].why); // Every object is drawn.
                return fits;
            });
        const bool culling = hides.culling;
        showing = {};
        if (culling) {
            const auto [listed, objects, commands] = hiding.drawn(shared(), outputSlot);
            showing = {&packet.hidden, listed.buffer, objects.buffer, commands.buffer};
        }
        collected.bins = picking ? unsigned(packet.picked.parts[clusters::PICTURE].bins.size()) : 0;
        if (picking) {
            const auto plain = packet.picked.plain(packet.ranges.empty() ? scene.draws : packet.ranges, packet.opaque);
            picks.begin(shared(), *packet.store, farthest, {outputSlot, packet.picked, uniforms.vp, viewSize, camera.samples, reverse, hides.seen, plain, hides.looks});
            bindCollected({picks.drawn.buffer().buffer, picks.pool.tree.buffer().buffer}, picks.pool.pages.buffer().buffer, picks.indices.buffer().buffer,
                          picks.args.buffer().buffer);
        } else if (feed) {
            picks.feed(shared(), *feed, outputSlot);
        }
        const passes::visibility::Recovery recovery{picking && picks.again(), culling};
        passes::visibility::Rounds rounds(collected.now, picking ? &packet.picked : nullptr, packet.hidden, scene.draws.size(), recovery);
        const webgpu::EffectContext::Lent tail{{.buffer = vertices, .offset = skin.offset(), .bytes = skinning.count * sizeof(render::Vertex)}};
        const bool posed = poseOwner && skins.prepare(shared(), outputSlot, {skinning, packet.pose, poseView.reset, target != nullptr,
                                                                             vertices.GetSize() - skin.offset()}, tail,
                                                      [&](auto&& make) { skinMemory.observe(gpu, make); });
        const bool bending = packet.bend.count;
        if (bending)
            bends.prepare(shared(), outputSlot, packet.bend, skin.offset(), vertices.GetSize());
        if (overlays.hud)
            prepareHud(0, hud);
        if (overlays.debug)
            debugShapes.prepare(shared(), outputSlot, packet.debug, finishing.hdr, 0);
        webgpu::PassTimer::Submission timed(timing);
        auto encoder = gpu.CreateCommandEncoder();
        if (effectContext)
            effectContext->open();
        if (terrainLayers)
            terrainLayers.record(shared(), EffectContext::Recorder(encoder));
        if (feed) {
            EffectContext::Recorder recorder(encoder);
            picks.record(shared(), recorder, *feed, {.buffer = instances});
        }
        // A waiting view displays nothing new, but its updates for later frames (sky light, clouds, precipitation
        // occlusion) are already recorded as done, so they are submitted.
        passes::volume::Pending gasWork;
        passes::fog::Pending fogWork;
        const auto submittedScene = [&] {
            effectTurns[outputSlot] ^= 1u; // A frame that is not submitted writes the same set again.
            passes::submitted(0, gasWork, fogWork, weatherRecording); // WebGPU has no submission numbers.
        };
        // A prefix can advance the atmosphere or gas even when there is no
        // new picture or field update. A later queue rejection invalidates
        // all dependent views. Do not retry using unconfirmed history.
        const bool media = opened || falling || fog.ready() || (packet.volumes && !packet.volumes->empty());
        const auto sendUnseen = [&] {
            cameraWork.seal(false);
            const auto prefix = [&] {
                const auto begun = encoder.Finish();
                queue.Submit(1, &begun);
            };
            if (media || occlusion.running())
                historySubmission.submit(gpu, prefix);
            else
                prefix();
            submittedScene();
            submission.submitted(); // The maps are uploaded, whether or not this view is displayed.
            return false;
        };
        if (fsr) upPart->beginMasks(encoder);
        wgpu::Buffer shade; // Cloud shadows on all surfaces.
        if (air.ready() && air.begin(shared(), airs, airPlan.fogged))
            bindScene(); // The volume was reallocated.
        if (blurs)
            scatter.reserve(shared(), outputSlot, {viewWidth, viewHeight});
        if (opened)
            openSky->prepare(shared());
        passes::view::smoke(smoke, packet, effects, uniforms, airView, camera.samples, "The browser has no graphics memory left for more cells",
                            [&] { return volumes.reserve(shared(), smoke, *packet.volumes, packet.lamps.size(), viewSize); });
        // A target with a material shows the original materials and never samples its own attachment.
        const bool ownFeed = target && target->shape.material == UINT32_MAX;
        const FeedScope feeds(materials, display.monitor, ownFeed);
        const bool custom = routes != 0;
        const auto drawSky = [&](auto& cmds, bool mirrored) {
            if (opened)
                openSky->draw(cmds, camera.samples, reverse, mirrored);
            else {
                webgpu::EffectContext::Scene behind{cmds};
                sky.draw(behind, reverse);
            }
        };
        // Recreate groups only when a fog buffer, a scene buffer, the sun map, an AO field or the reflection image
        // changes. These can be switched at run time.
        const auto* const shown = occlusion.ready() ? occlusion.field(outputSlot) : nullptr;
        const unsigned readIndex = shown ? occlusion.pending().step.cameraField() : 2;
        const auto& readField = shown ? shown->buffer : noOcclusion;
        const auto cachedGroup = [&](auto& cache, const wgpu::TextureView& copy, const wgpu::TextureView& reflected,
                                     const wgpu::TextureView& velocity = {}) {
            if (!cache.group || cache.generation != sceneGeneration || cache.field.Get() != readField.Get() ||
                cache.reflected.Get() != reflected.Get())
                cache = {sceneGeneration, readField, reflected, shadingGroup(sun, readField, copy, reflected, {}, velocity)};
            return cache.group;
        };
        // Most frames use few parts of the camera program. Reduced pipelines omit the others.
        const auto parts = detail::cameraParts(uniforms, pageTable ? &packet.shadowWords : nullptr,
                                               packet.shadeOffset > 0, packet.generalLamps, packet.coated,
                                               air.lit(), packet.diffuseField != 0, airPlan.work.ground || airPlan.work.misty, openSky || falling,
                                               opened && openSky->strike().base.w > 0);
        const auto soon = opened && openSky->mayFlash() ? unsigned(detail::PART_FLASH) : 0u;
        layer = {.parts = detail::layerParts(parts, wanted), .wait = repeatable, .hold = effects.finish.debug != wanted};
        const auto sidesOf = [&](std::span<const unsigned> ids) {
            Versions::Drawn drawn{};
            for (const auto id : ids)
                drawn[scene.materials[scene.draws[id].material].doubleSided] = true;
            return drawn;
        };
        const std::span<const render::Draw> triangleDraws = packet.ranges.empty() ? scene.draws : packet.ranges;
        // Only the front surfaces have light points. All others sample the probes themselves.
        const auto frontParts = atPoints.probes ? parts & ~detail::PART_PROBES : parts;
        // A version without the parts that this frame does not use. Null while it compiles.
        const auto brief = [&](webgpu::LookPrograms& of, unsigned held, std::span<const unsigned> ids) {
            return packet.upscalePrepared
                ? of.brief->ready(held, sidesOf(ids), soon, [this](const Prepared& p) { return versionReady(p, repeatable); })
                : of.brief->ready(held, sidesOf(ids), soon);
        };
        const detail::Holes cutOut(packet.instances, uniforms);
        const auto meshBinding = [&] {
            const auto buffer = [](const wgpu::Buffer& b) { return reinterpret_cast<std::uintptr_t>(b.Get()); };
            return mr::Binding{cameraInputs(), {buffer(vertices), buffer(indices), buffer(instances)}};
        };
        const mr::Surfaces materialPass(cameraWork, meshBinding().mesh, scene, routes, route, seeing);
        passes::scene::Solids solids{materialPass, meshBinding, cutOut, inspect, effects.jointFiltering, look(Look::cutSamples) != nullptr};
        // Always beneficial on a tile-based GPU. On other GPUs a view with many triangles is drawn once.
        using passes::scene::Ahead;
        const bool depths = look(Look::depth) != nullptr;
        const passes::scene::Early early{depths && (tiled || recovery.active()) ? Ahead::all : Ahead::none, depths && measured ? 2.f : 0, true};
        const auto& reflection = images.reflect;
        const bool mirrored = reflections && packet.mirror.index != UINT32_MAX, joined = mirrored && reflection->frontRow;
        wgpu::BindGroup shading = shown && !reflections ? cachedGroup(fieldGroups[outputSlot][readIndex], {}, {}) : sun.shading;
        wgpu::BindGroup bindings; // Replaces `shading` for draws in front of the opaque scene.
        auto* const opaqueStats = stats ? &stats->opaque : nullptr;
        auto drawnPoints = atPoints; // Without the probes where a longer program samples them itself.
        bool solidStep = false; // The camera shades its solid surfaces. A mirrored view before that uses the complete programs.
        using Loan = passes::scene::Image;
        const auto lend = [&](Loan image, bool) -> EffectContext::Lent {
            switch (image) {
            case Loan::depth: return {{.view = images.depth.view}};
            case Loan::colour: return {{.view = images.hdr.view}};
            case Loan::motion: return {{.view = images.motion.view}};
            case Loan::light: return {{.buffer = localData()}};
            case Loan::sunNormals: return {{.view = sun.normals.view}};
            case Loan::pages: return {{.view = pageTable ? pageImages.all : wgpu::TextureView{}}};
            case Loan::pageTable: return {{.buffer = pageTable}};
            case Loan::air: return {{.buffer = air.buffer().buffer}};
            case Loan::fogSamples: return {};
            case Loan::sky: return {{.buffer = opened ? openSky->shares() : wgpu::Buffer{}}};
            case Loan::clouds: return {{.buffer = shade}}; // The map is released some time after the clouds are disabled.
            case Loan::clearSky: return {{.buffer = noClouds}};
            case Loan::history: break;
            }
            const auto& past = images.history[1 - images.write];
            return {{fsr ? upPart->resultView() : past.texture ? past.view : noReflection.view}};
        };
        const EffectContext::Source cameraConstants{.buffer = frame};
        // Recorder for the steps of passes/*-steps.hpp.
        const auto gathered = gathering();
        SceneView sceneView({*this, encoder}, {chosen.empty() ? draws : chosen, instanceRuns, showing.plan, nullptr, &gathered, &drawOrder},
                            [&](const rhi::Opening& opening) -> ScenePlace {
                                using At = rhi::Place;
                                if (opening.place == At::sun)
                                    return {{{{sun.normals.view}, {sun.flux.view}}}, sun.depth.view, light};
                                if (opening.place == At::mirror)
                                    return {{{{reflection->radiance.view}, {reflection->motion.view}}}, reflection->depth.view, sun.mirror, mixed.clear,
                                            {packet.mirror.size.x, packet.mirror.size.y}};
                                ScenePlace made{{{{images.hdr.view}, {images.motion.view}}}, images.depth.view, bindings ? bindings : shading, mixed.clear};
                                if (opening.place != At::foreground && (packet.temporal.scale != TemporalScale::off || fsr || spatial))
                                    made.part = {packet.temporal.width, packet.temporal.height};
                                switch (opening.place) {
                                case At::capture:
                                    made.group = sun.surface;
                                    if (joined) // Below the mirrored view.
                                        made.part = {packet.temporal.width, packet.temporal.height}, made.top = reflection->frontRow;
                                    break;
                                case At::depth: // A cold traced field exists only after this depth has placed the points.
                                    if (mixed.ambient == mx::Occlusion::current)
                                        made.group = sun.shading;
                                    break;
                                case At::skin:
                                    made.colours[2] = {scatter.lit(outputSlot).view, true}, made.colours[3] = {scatter.pigment(outputSlot).view, true};
                                    break;
                                case At::masks: made.colours[2].view = upPart->maskView(); break;
                                case At::camera:
                                case At::foreground: break;
                                default: rhi::unanswered(opening.place);
                                }
                                return made;
                            },
                            [&](Look wanted, const mr::Program& program, std::span<const unsigned> run) -> Chosen {
                                auto* const of = look(wanted, program.shader);
                                if (!of && wanted != Look::record && wanted != Look::recordBehind)
                                    return {};
                                const auto with = beside(program.shader, program.lobed);
                                switch (wanted) {
                                case Look::depth:
                                case Look::cutDepth: // Those of a host shader are compiled when a frame first needs them.
                                    return {program.host < 0 || available(of->whole, sidesOf(run)) ? &of->whole : nullptr};
                                case Look::emitter: // Blended while it compiles or when the driver rejects it, with equal light but possible ghosting.
                                    return {available(of->whole, sidesOf(run)) ? &of->whole : nullptr, with};
                                case Look::whole: {
                                    // While the depth of a run and the program behind it are pending, compiling a
                                    // shorter version of this one would be wasted.
                                    const bool soonBehind = !bindings && program.shader >= 0 && solids.ahead == Ahead::all && look(Look::behind, program.shader) &&
                                                            std::ranges::none_of(run, cutOut);
                                    const auto* const shorter = solidStep && of->brief && !soonBehind ? brief(*of, parts, run) : nullptr;
                                    return {shorter ? shorter : &of->whole, with};
                                }
                                case Look::behind:
                                case Look::skin: {
                                    // Until the program that reads light points is compiled, a longer one samples the
                                    // probes at every pixel. Host shaders and lobes have it as Look::whole.
                                    const bool stock = wanted == Look::skin || program.shader < 0;
                                    const auto* const front = wanted == Look::behind || points ? brief(*of, frontParts, run) : nullptr;
                                    drawnPoints.probes &= front != nullptr;
                                    return {front ? front : stock ? &of->whole : nullptr, with};
                                }
                                case Look::record:
                                case Look::recordBehind: { // Camera programs without lighting, or the complete ones until they are ready.
                                    if (wanted == Look::record && program.lobed) // These skip the lighting only where their depth was drawn first.
                                        return {};
                                    auto* const from = look(wanted == Look::record ? Look::whole : Look::behind, program.shader);
                                    const auto held = detail::surfaceParts(parts);
                                    const auto* const shorter = !from || !from->brief ? nullptr
                                                                : program.shader < 0 ? &from->brief->pick(held, sidesOf(run))
                                                                                     : from->brief->ready(held, sidesOf(run));
                                    return {shorter ? shorter : sides(Look::whole, program.shader), with};
                                }
                                default: return {&of->whole, with};
                                }
                            },
                            passes::scene::Lends{shared(), mixed.view, cameraConstants, cameraInputs, contactBinding, lend});
        static_assert(passes::scene::JoinsPlaces<decltype(sceneView)> && passes::scene::RunsEffects<decltype(sceneView)>);
        const passes::scene::Shaders shaders{scene, custom, effects.disableLobes ? -1 : lobeProgram}, lobed{scene, custom, route};
        const auto strips = [&](bool on) {
            sceneView.triangles(on && splitIndices ? splitIndices : indices);
            if (on)
                sceneView.pass().SetVertexBuffer(bakedLight ? BAKED + 1 : BAKED, widths);
        };
        const detail::Holes casterHoles(packet.instances);
        PageView pageView({*this, encoder}, {chosen.empty() ? draws : chosen, instanceRuns, nullptr, nullptr, &gathered, &drawOrder}, {pageImages.depth, pageImages.still, pageImages.side},
                          [&](const rhi::Opening& opening) -> ScenePlace {
                              return {.depth = pageImages.layers.at(opening.layer), .group = pageGroups.at(opening.change), .empty = 0};
                          },
                          [&](rhi::Look look, const mr::Program& program, std::span<const unsigned>) -> Chosen {
                              return {sides(look, program.shader), painted(program.shader)};
                          },
                          [&](const mr::Program& program) { return program.shader < 0 ? &casterHoles : nullptr; },
                          [&](unsigned turn) {
                              webgpu::EffectContext::Recorder recorder(encoder);
                              picks.pick(shared(), recorder, turn);
                          });
        static_assert(passes::scene::DrawsPages<decltype(pageView)> && passes::scene::KnowsHoles<decltype(pageView)>);
        // Glass traces the opaque copy. Its motion is in the image that the next resolve writes.
        passes::scene::Travel<EffectContext> travel;
        if (reflections && sceneCopy.pairs() && images.colour) {
            const auto& next = fsr ? upPart->resultView() : images.history[images.write].view;
            travel = {EffectContext::Lent{{.view = next}}, {.view = next}, images.colour->picture.size};
        }
        const auto before = [&](fo::Step step) {
            if (step == fo::opaque) {
                solidStep = true;
                drawnPoints = atPoints;
                drawnPoints.probes &= solids.ahead == Ahead::all && !inspect;
            } else if (step == fo::front && needColour && !images.colour)
                throw std::logic_error("Missing scene copy for a background reader");
            return true;
        };
        const auto after = [&](fo::Step step) {
            switch (step) {
            case fo::sky:
                shade = openSky->shadow();
                return !fsr || upPart->take(openSky->cloudInputs());
            case fo::reflections:
                shading = cachedGroup(reflection->samples[0][readIndex], {}, reflection->trace.result.view,
                                      camera.samples == 1 ? reflection->motion.view : wgpu::TextureView{});
                return true;
            case fo::opaque: return !cameraPending(); // Keep the submitted image until its biased camera programs are ready.
            case fo::front: return !fsr || !cameraPending();
            default: return true;
            }
        };
        auto maskPlan = passes::bridge::masks(fsr, needColour, opened && pictured && openSky->marched(), smoke.any(), reflections);
        const bool canDepth = mr::separateDepth(depths, inspect, effects.jointFiltering);
        if (pageTable) // The table also changes when no page is drawn.
            writePages(packet, pageWork, uniforms.temporal.z, uniforms.eyeTime.w);
        fo::Body body{
            .content = fo::Content{
                .now = prepared, .packet = packet, .camera = mixed, .work = cameraWork, .shaders = shaders, .lobed = lobed, .solids = solids,
                .opaque = opaqueDraws, .thin = thin, .overlay = thinOverlay, .blended = packet.transparent, .seeing = seeing, .early = early,
                .capture = {.parts = canDepth, .always = tiled, .covers = canDepth, .points = points, .joined = joined},
                .blending = {.counted = inspect, .emitters = sides(Look::emitter) != nullptr, .halves = sides(Look::coverage) != nullptr},
                .late = late, .receivers = receivers, .rounds = rounds, .counts = stats},
            .effects = fo::Effects{
                .settings = effects, .parts = *this, .kept = *this,
                .has = {.lights = bool(localData()), .bounce = packet.diffuseOffset && !packet.diffuseReuse, .pages = !pageWork.empty(), .sun = true},
                .sky = opened ? openSky.get() : nullptr, .rain = falling.get(), .picks = picking ? &picks : nullptr,
                .trace = &reflect, .traced = reflections ? &reflection->trace : nullptr, .turn = images.write,
                .smoke = smoke, .gas = gasWork, .mist = fogWork, .bounce = bounceWork,
                .pose = fo::Pose{posed, bending, [&]() -> const EffectContext::Lent& { return tail; },
                                 [&] { return EffectContext::Lent{.source = {.buffer = vertices}}; }},
                .picture = {.view = images.hdr.view}},
            .hooks = fo::Hooks{
                .before = before, .after = after,
                .drawSky = [&](bool mirrored) { drawSky(sceneView.pass(), mirrored); },
                .strips = strips,
                .pages = [&] {
                    // Shadow pages outlive this view, so they always use the original materials.
                    const FeedScope original(materials, display.monitor, ownFeed);
                    passes::scene::shadowPages(pageView, shaders, pageWork, picking ? &packet.picked : nullptr, &rounds);
                },
                .above = [&](const EffectContext::Marks& marks, const EffectContext::Source& page, auto&& draw) {
                    marks.pass.SetBindGroup(0, depthGroup(page.buffer));
                    const auto from = sources();
                    SceneRecorder to(marks.pass, from);
                    draw(pageView, to);
                },
                .mirror = [&](webgpu::ReflectionPass::Loans& loans) {
                    const EffectContext::Source light{reflection->radiance.view}, motion{reflection->motion.view};
                    loans.mirror = {{light}, {motion}, {.buffer = mirrorFrame}, {}};
                    if (joined) // The front surfaces lie below the mirrored view, in the same images.
                        loans.mirror->crop = std::exchange(loans.surface, {light}).source, loans.position = {motion};
                },
                .clouds = [&] {
                    openSky->over(encoder, shading, images.hdr.view, images.motion.view, images.depth.view, viewSize, camera.samples, reverse);
                },
                .reads = [&](const passes::scene::Behind& behind) {
                    bindings = {};
                    if (!behind.light)
                        return;
                    auto& made = *images.colour;
                    auto& cache = behind.glass && behind.distance ? made.glassSeen[images.write][readIndex]
                                  : behind.glass && reflections   ? made.travel[images.write][readIndex]
                                  : behind.distance               ? made.seen[readIndex]
                                  : reflections                   ? reflection->samples[1][readIndex]
                                                                  : made.samples[readIndex];
                    // Glass binds the motion of the copy in place of the reflections.
                    const auto beside = !reflections    ? wgpu::TextureView{}
                                        : !behind.glass ? reflection->trace.result.view
                                        : fsr           ? upPart->resultView()
                                                        : images.history[images.write].view;
                    bindings = cachedGroup(cache, made.picture.colour.view, beside, behind.distance ? made.picture.distance.view : wgpu::TextureView{});
                },
                .copied = [&] {
                    const auto& picture = images.colour->picture;
                    return tx::Binding{outputSlot, imageId(images.hdr.texture), imageId(picture.colour.texture), imageId(picture.distance.texture)};
                },
                .copy = [&](bool distance) {
                    const auto& picture = images.colour->picture;
                    passes::scene::copy(sceneView, sceneCopy, picture, picture.size, travel, distance);
                },
                .snapshot = [&] {
                    maskPlan.begin(trace.usable, opened && pictured, [&] { upPart->reflections(encoder, resolveFrame); },
                                   [&] { upPart->clouds(encoder, packet.view.reset); }, [&] { upPart->snapshot(encoder, resolveFrame); });
                },
                .masks = [&] {
                    maskPlan.finish([&] { upPart->composite(encoder, resolveFrame); }, [&] { upPart->remember(encoder); },
                                    [&] { upPart->coverage(encoder, resolveFrame, smoke); });
                }},
            .own = fo::Own{.all = "Opaque and transparent"}};
        if (!fo::record<fo::webgpu>(sceneView, body))
            return sendUnseen();
        lastPoints = drawnPoints, lastDiffuseTail = std::max(pointWork.bytes, body.solved);
        // FSR can retire both stock histories. A subsequent spatial draw
        // samples the current HDR scene without restoring either one.
        const auto [feedback, feedbackTexture] = mx::feedback(
            mx::resolve(fsr, spatial),
            [&] { return std::pair{images.history[images.write].view, images.history[images.write].texture}; },
            [&] { return std::pair{images.hdr.view, images.hdr.texture}; },
            [&] { return std::pair{upPart->resultView(), upPart->resultTexture()}; });
        if (cameraPending() || (spatial && !upPart->status().spatialReady))
            return sendUnseen();
        wgpu::TextureView output, canvasView; // Equal while the scene has the size of the canvas.
        mx::Image outputImage;
        if (target) {
            outputImage = imageId(target->texture);
            output = target->view;
        } else {
            // A frame that acquires the canvas must draw to it, otherwise the browser shows it empty. Everything that
            // can fail comes first.
            const bool scaled = canvas.width != size.width || canvas.height != size.height;
            const auto* const picture = scaled ? earlierPicture(finishing.hdr) : nullptr;
            if (scaled && !picture) {
                display.recorded = 0;
                return sendUnseen();
            }
            const auto surfaceImage = acquire();
            if (!surfaceImage) {
                display.recorded = 0;
                return sendUnseen();
            }
            canvasView = surfaceImage.CreateView();
            outputImage = imageId(scaled ? picture->texture : surfaceImage);
            output = scaled ? picture->view : canvasView;
            if (!scaled && earlier.picture().texture)
                earlier.release(gpu);
        }
        const auto resolved = cameraInputs();
        const auto delivery = cameraWork.output(resolved, outputImage);
        const po::Composition composition(
            {outputImage, {viewWidth, viewHeight}, std::uint32_t(finishing.hdr ? HDR : OUTPUT), finishing.hdr},
            delivery.presents(), delivery.bind(imageId(feedbackTexture)),
            linearImage ? imageId(linearImage->texture) : 0,
            {thinOverlay, raining, defocused, delivery.linear, kept});
        // A camera or surface wait can submit a prefix and retry the same
        // simulation tick. Only the encoder that resolves this view may
        // change its persistent state or write the requested snapshot.
        if (field) {
            webgpu::EffectContext::Recorder recorder(encoder);
            field->record(shared(), recorder);
        }
        // The browser can still refuse the image of the previous size, which fails every command of the submission that
        // uses it. The commands whose results later views read therefore go into an earlier submission.
        wgpu::CommandEncoder ahead;
        if (!target && output.Get() != canvasView.Get() && earlier.pending())
            ahead = std::exchange(encoder, gpu.CreateCommandEncoder());
        const auto finished = linear ? linearTarget : output; // Target of the scene resolve.
        const auto constants = [&](unsigned turn) { return EffectContext::Source{.buffer = images.frames[turn]}; };
        const auto detail = [&](unsigned turn) { return EffectContext::Source{.buffer = (images.temporal.bytes ? images.temporal.fields : noDetail)[turn]}; };
        passes::temporal::Sample currentSample;
        if (defocused)
            focus.prepare(shared(), outputSlot, {viewWidth, viewHeight});
        if (overlays.outline)
            outlines.prepare(shared(), outputSlot, packet.outline, {viewWidth, viewHeight}, largestView(), finishing.hdr);
        // The HUD and panels are drawn at the size of the canvas.
        const auto reach = [&] {
            if (canvasView && output.Get() != canvasView.Get()) {
                earlier.show(encoder, canvasView);
                output = canvasView;
            }
        };
        po::picture(
            sceneView,
            po::Screen{
                .steps = composition,
                .way = {.turn = images.write, .size = {unsigned(viewWidth), unsigned(viewHeight)}, .resolve = delivery.resolve,
                        .into = kept ? passes::resolve::Into::history : linear ? passes::resolve::Into::linear : passes::resolve::Into::display,
                        .hosted = resolvePlan != po::Resolve::stock, .linear = linear, .detail = reconstruction},
                .parts = *this, .kept = *this, .stock = &camera.post, .rain = falling.get(), .drops = airPlan.work.drops, .lens = effects.finish,
                .resolved = EffectContext::Target{.view = finished, .keeps = false, .second = images.history[images.write].view},
                .over = EffectContext::Target{.view = finished},
                .mapped = EffectContext::Target{.view = output, .keeps = false},
                .linear = EffectContext::Lent{{.view = linearTarget}},
                .result = EffectContext::Lent{{.view = feedback}},
                .frame = constants(images.write), .foreground = constants(1 - images.write),
                .atmosphere = EffectContext::Source{atmosphere.view}, .prior = detail(1 - images.write),
                .next = EffectContext::Lent{detail(images.write)},
                .turn = [](po::Turn) {},
                .upscale = [&](const EffectContext::Source& exposure) {
                    if (delivery.resolve == mx::Resolve::spatial)
                        return void(upPart->spatial(encoder, packet.upscale.render, packet.upscale.output, finished, linear, resolveFrame, exposure));
                    const auto render = packet.upscale.render;
                    currentSample = passes::temporal::Sample::from(glm::vec2(packet.view.jitter), render.width, render.height,
                                                                  packet.view.eyeTime.w, uniforms.reserved[1].x);
                    const auto c = passes::temporal::camera(currentSample, upscale->sample, packet.clipPlanes,
                        packet.camera.halfExtent(), packet.upscalePhaseCount, reverse, packet.view.reset);
                    upscaleSubmission.ticket = upPart->encode(encoder, c, finished, linear, resolveFrame, exposure);
                },
                .thin = [&] {
                    // Recycle the now unused camera attachments at full output size.
                    bindings = shading;
                    if (fsr) {
                        beginUpscaleCamera(false); // The unjittered foreground uses its ordinary camera program.
                        auto& cached = upscale->foregroundShading[1 - images.write][readIndex];
                        if (!cached.group || cached.generation != sceneGeneration || cached.field.Get() != readField.Get())
                            cached = {sceneGeneration, readField, {}, shadingGroup(sun, readField, {}, {}, images.frames[1 - images.write])};
                        bindings = cached.group;
                    }
                    passes::scene::foreground(sceneView, thin, opaqueStats, strips);
                },
                .told = [&] {
                    return po::resolveFrame(uniforms, exposed.ambient, effects.resolve, packet.field, field ? field->program : FieldProgram{});
                },
                .shown = EffectContext::Target{.view = output},
                .overlays = overlays, .outline = packet.outline, .motion = {uniforms.temporal.z, uniforms.eyeTime.w}, .white = finishing.hdr ? 1.f : 0.f,
                .bind = [&](const auto& marks, const EffectContext::Source& page) {
                    marks.pass.SetBindGroup(0, depthGroup(page.buffer));
                },
                .emit = [&](const auto& marks, auto shapes) {
                    const auto from = sources();
                    SceneRecorder to(marks.pass, from);
                    passes::scene::shapes(pageView, to, shaders, shapes);
                },
                .window = [&] {
                    reach();
                    return EffectContext::Target{.view = output};
                },
                .host = [&] {
                    reach();
                    const auto color = attachment(output, true);
                    const wgpu::RenderPassDescriptor desc{.label = "Last pass", .colorAttachmentCount = 1, .colorAttachments = &color};
                    auto pass = beginPass(encoder, desc);
                    po::borrowedPass([&] {
                        auto shown = composition.target;
                        shown.extent = {canvas.width, canvas.height};
                        effects.lastPass->draw(shown.host(
                            LastPass::Frame{.device = gpu.Get(), .queue = queue.Get(), .pass = pass.Get()}));
                    }, [&] { pass.End(); });
                }});
        reach();
        if (culling)
            hiding.close(shared(), packet.hidden);
        showing = {}; // The shadow pages of the next frame draw every object.
        timed.seal(encoder);
        cameraWork.seal(true);
        const auto send = [&] {
            ScenePass::submit(encoder);
            submittedScene();
            passes::deform::submitted(posing, target != nullptr, skin, poseOwner);
            // Unseen prefixes do not advance the camera's motion or field history.
            if (occlusion.ready())
                occlusion.submitted(outputSlot, occluder);
        };
        if (ahead) {
            (field && field->lasting() ? fieldSubmission : historySubmission).submit(gpu, [&] { ScenePass::submit(ahead); });
            historySubmission.submit(gpu, send, earlier.excuse());
        } else if (field && field->lasting())
            fieldSubmission.submit(gpu, send);
        else
            // Every full submission publishes a new history, including
            // manual exposure and offscreen views without any effects.
            historySubmission.submit(gpu, send);
        passes::submitted(0, mapping, effectContext, terrainLayers, overlays.hud ? &hudPass : nullptr, field);
        if (upscaleSubmission.ticket.value) {
            upPart->submitted(upscaleSubmission.ticket);
            upscaleSubmission.ticket = {};
            upscale->sample = currentSample;
        }
        timed.sent();
        if (effectContext)
            lightBuffer.submitted(*effectContext);
        if (feed)
            picks.submitted(shared(), *feed);
        submission.submitted();
        drawn = true;
        if (reflect.ready() && profile.screenReflections)
            reflect.submitted(reflection->trace, trace);
        if (layer.parts && !layer.missing)
            layersMade.insert(wanted);
        layer = {};
        lastHistoryBytes = fsr ? upPart->status().bytes : images.temporal.bytes;
        lastSupersampled = images.temporal.supersampled;
        images.write = 1 - images.write;
        if (!delivery.presents()) {
            display.rendered[packet.target] = 1;
            ++display.recorded;
        } else {
            display.recorded = 0;
            windowDrew = true;
            historyStarts &= !images.temporal.bytes;
        }
        return true;
    }
    // Interface that pipeline-calls.hpp requires of every graphics API.
    static constexpr std::uint64_t MORE_COPIES = 0; // The WebGPU queue stores the data that a frame writes.
    decltype(auto) run(auto&& work) { return work(); } // Watch reports a lost device.
    void requireUsable() const { checkEdits(); }
    bool stopped() const noexcept { return watch.stopped(); }
    std::optional<LostDevice> lostDevice() { return watch.lost(adapterName()); }
    static void lose() { raysynapse_gpu_lose(); }
    render::MemoryReport memory() const { return watch.memory(); }
    double allocated() const { return watch.bytes(); }
    static std::optional<std::uint64_t> headroom() noexcept { return std::nullopt; } // WebGPU does not report free memory.
    OutputState outputState() const {
        auto now = state;
        const auto add = [&](const std::string& reason) {
            if (!reason.empty())
                now.imagesReason += (now.imagesReason.empty() ? "" : ". ") + reason;
        };
        if (lateImages.refused())
            add(imagesReason);
        if (earlier.refused())
            add(pictureReason);
        if (latePages.refused())
            add(pagesReason);
        add(targetReason);
        return now;
    }
    static bool traces() { return false; }
    static bool raysReady() { return false; }
    bool coatMapsLimited() const noexcept { return lobePlan.coatsLimited; }
    auto* clouds() const { return openSky.get(); }
    const detail::ThinDraws& thinDraws() const { return thin; }
    std::pair<std::uint64_t, bool> shownHistory() const { return {lastHistoryBytes, lastSupersampled}; }
    std::optional<ExposureReading> reading(unsigned slot) { return mapping.ready() ? mapping.latest(*effectContext, slot) : std::nullopt; }
    void replaceMaps(std::span<const MaterialMap> maps) { replace(maps); }
    void evaluate(const Output& next) {
        const auto before = std::exchange(request, next);
        try {
            evaluate();
        } catch (...) {
            request = before; // The canvas still shows the old output.
            throw;
        }
    }
    auto& terrain() { return terrainLayers; }
    auto& hostPictures() { return pictures; }
    auto& clusters() { return picks; }
    auto* fieldToRead() { return field.get(); }
    void openFieldRead() { field->confirm(shared()); }
};

Pipeline::Pipeline(render::Scene& scene, const Config& config, Quality quality)
    : upscaleRequestedSamples(quality.sceneSamples),
      upscalePreparedOffRaster(detail::startRaster(detail::prepareQuality(quality, scene.thin.empty()))), impl_([&] {
          passes::rays::browser(quality.tracing);
          detail::resolveShadowFallback(quality, false);
          if (config.trackMemory)
              webgpu::Watch::followMemory();
          return std::make_unique<Impl>(scene, config, quality);
      }()),
      renderer(scene), width(config.width),
      height(config.height), bendSize(quality.computeBend ? impl_->skin.bindPose().size() : 0),
      photometric(quality.photometric) {
    adopt(quality);
    if (quality.diffuseGrid)
        quality.diffuseDraws = impl_->diffuseDraws;
    initShadows(scene, quality);
    geometryReason = impl_->clusterReason;
    if (impl_->clusterStore) {
        clusterStore = &*impl_->clusterStore;
    }
    cullingAsked = impl_->hiding.ready();
    if (!cullingAsked)
        cullingReason = impl_->cullingReason;
    solidWidths = impl_->thin.solidFallback;
    radialWidths = impl_->thin.radialCoverage;
    stripWidths = impl_->thin.active;
    renderer.output().motion.configure(impl_->moving, scene.draws.size());
    lobedHosts = impl_->lobedHosts;
    initializeUpscale(quality, !impl_->seeing.empty());
}
upscaling::Choice Pipeline::prepareUpscale(unsigned target, upscaling::PlanInput input, upscaling::View& owner) {
    using Status = webgpu::UpscalePart::Status;
    auto& p = *impl_;
    const unsigned slot = target == UINT32_MAX ? 0 : target + 1;
    if (p.upscales.size() <= slot) p.upscales.resize(slot + 1);
    // From here the policy allocates the higher-resolution history. A request of windowDetail() is no longer needed.
    if (!slot && (p.camera.window.temporal.bytes || p.upscales[0].policy.missesHistory())) p.dropHistory();
    // Images, bindings and allocation results of one view. UpscalePolicy makes the decisions.
    struct Host final : passes::temporal::UpscaleHost {
        Pipeline& pipeline;
        Impl& p;
        Impl::UpscaleView& view;
        const unsigned slot;
        const upscaling::Extent size;
        ViewImages& images;
        Status status;
        bool cameraReady = false, cameraPending = false;

        Host(Pipeline& owner, unsigned index, upscaling::Extent output)
            : pipeline(owner), p(*owner.impl_), view(p.upscales[index]), slot(index), size(output),
              images(index ? p.display.items.at(index - 1).scene : p.camera.window) {}

        void edited(bool failed) override {
            p.retryUpscaleCamera();
            if (!view.part) return;
            const auto held = view.part->status();
            if (!failed && held.state != Status::State::failed) return;
            // A failed part cannot restart. Its replacement requests the missing resources again.
            p.retireUpscaleBytes(held.bytes);
            view.part.reset();
            view.inputColor = {};
            view.inputReflection = {};
            if (p.upscalePrograms && p.upscalePrograms->retire()) p.upscalePrograms.reset();
        }
        Offer open() override {
            p.createUpscale(view, pipeline.photometric);
            return {.tier = p.upscaleTier, .limits = p.upscaleLimits(), .linked = webgpu::makeUpscale != nullptr,
                    .temporal = p.reconstruction ? UpscaleReason::none : UpscaleReason::notPrepared,
                    .history = p.profile.temporalHistory, .restores = p.profile.temporalScale != TemporalScale::off,
                    .historyLimit = slot ? p.historyLimit() : std::min(p.historyLimit(), passes::temporal::windowBudget / 2)};
        }
        bool refresh(bool) override {
            const bool replaced = view.inputColor.Get() != images.hdr.texture.Get() || view.inputReflection.Get() != images.reflected().Get();
            if (replaced) {
                view.foregroundShading = {};
                p.discardStock(view);
                if (view.part && p.camera.samples == 1)
                    view.part->prepareSpatial(Impl::upscaleInputs(images));
                view.inputColor = images.hdr.texture;
                view.inputReflection = images.reflected();
            }
            if (view.part) status = view.part->status();
            return replaced;
        }
        // Released images are counted until the queue has finished with them. The stock images stay until the
        // replacement is complete, so only the part is released first.
        Memory memory() override {
            std::uint64_t total = Impl::stockBytes(p.camera.window) + p.rasterCandidateBytes();
            if (p.spareCamera) {
                total += Impl::stockBytes(p.spareCamera->window);
                if (p.spareCamera->window.temporal.fields[0].Get() == p.camera.window.temporal.fields[0].Get())
                    total -= p.spareCamera->window.temporal.bytes;
            }
            for (const auto& item : p.display.items) total += Impl::stockBytes(item.scene);
            if (p.upscaleRetiring) total += p.upscaleRetiring->load();
            for (auto& item : p.upscales) {
                total += item.stock.bytes;
                if (item.part) total += item.part->status().bytes;
            }
            const auto next = p.nextUpscaleBytes() + p.nextHistory.buffers.bytes;
            return {.live = total + next, .own = Impl::stockBytes(images) + view.stock.bytes + status.bytes + (slot ? 0 : next),
                    .released = status.bytes};
        }
        std::optional<detail::GpuMemory> card() override { return std::nullopt; } // WebGPU does not report its memory.

        // Advances the preparation by one step. The programs and images of the part and the camera programs complete in
        // later frames.
        Answer advance(std::uint64_t budget, bool progress) {
            if (progress) view.part->progress(budget);
            status = view.part->status();
            if (status.state == Status::State::failed) return {Answer::State::refused, status.reason, status.detail};
            cameraReady = !p.hasUpscaleCameras();
            if (!cameraReady && status.groupReady && !view.policy.refuses(2)) {
                auto camera = p.prepareUpscaleCamera();
                cameraPending = camera.state == Answer::State::preparing;
                cameraReady = camera.state == Answer::State::ready;
                if (camera.state == Answer::State::refused) return camera;
            }
            return {cameraReady ? Answer::State::ready : Answer::State::preparing};
        }
        void background(bool off, std::uint64_t available) override {
            if (!view.part) return;
            if (auto answer = advance(available, !off || p.drawn); answer.state == Answer::State::refused)
                view.policy.refuse(2, answer.reason, std::move(answer.detail));
        }
        Answer attempt(upscaling::Choice& choice, const upscaling::PlanInput& input) override {
            if (!view.part) return {Answer::State::refused, UpscaleReason::notBuilt, {}};
            view.asked = {input.request->mode, input.compositeSnapshot, input.availableBytes};
            view.part->prepare(choice.render, choice.output, input.compositeSnapshot);
            if (auto answer = advance(input.availableBytes, true); answer.state != Answer::State::ready) return answer;
            if (status.state != Status::State::ready || status.render != choice.render || status.output != choice.output)
                return {Answer::State::preparing};
            if (images.reflect && images.reflect->upscaleHistory.Get() != view.part->resultView().Get()) {
                images.reflect->history(view.part->resultView());
                if (images.colour) { images.colour->travel = {}; images.colour->glassSeen = {}; }
            }
            if (!slot) p.dropHistory();
            if (images.temporal.bytes) view.policy.gaveUp();
            p.discardStock(view);
            if (!slot && p.spareCamera && p.spareCamera->window.temporal.fields[0].Get() == images.temporal.fields[0].Get())
                p.spareCamera->window.temporal = {};
            p.releaseStock(images);
            if (!slot && p.spareCamera) p.releaseStock(p.spareCamera->window);
            return {};
        }

        Live live() override {
            const bool preparing = view.part && status.state == Status::State::preparing, single = p.camera.samples == 1;
            return {.pictures = bool(images.history[0].texture), .fields = images.temporal.bytes != 0,
                    .filter = status.spatialReady && single,
                    .upscaled = cameraReady && status.output == size ? status.render : upscaling::Extent{},
                    .partPending = preparing, .filterPending = preparing && single, .cameraPending = cameraPending,
                    .restoring = bool(view.stock.checked)};
        }
        std::uint64_t pictureBytes() override { return std::uint64_t(size.width) * size.height * 16; }
        Answer accept() override { return p.acceptStock(view, images); }
        Answer restore(const Wanted& wanted) override { return p.restoreStock(view, images, size, wanted); }
        void release() override {
            if (!view.part) return;
            view.part->release();
            status = view.part->status();
        }
        std::uint64_t bytes() override {
            return (view.part ? view.part->status().bytes : 0) + Impl::stockBytes(images) + view.stock.bytes +
                   p.rasterCandidateBytes() + (p.upscaleRetiring ? p.upscaleRetiring->load() : 0);
        }
    } host(*this, slot, input.output);
    return host.view.policy.prepare(std::move(input), owner, host);
}
bool Pipeline::prepareTargetFrame() {
    // Edits are forbidden inside a batch; its accepted profile cannot change
    // between renderTo calls and the draw/present that shows them.
    if (batch) return true;
    auto& p = *impl_;
    bool enabled = direct.upscale->requested.mode != UpscaleMode::off;
    for (const auto& view : views) enabled |= view->history.upscale->requested.mode != UpscaleMode::off;
    enabled &= photometric;
    p.askRaster(*this);
    // A caller may deliberately prepare two four-sample profiles. Keep their
    // complete stock fallback when neither profile can provide SR inputs.
    const bool single = p.camera.samples == 1 || (p.spareCamera && p.spareCamera->samples == 1);
    const unsigned samples = enabled ? single ? 1 : p.camera.samples : upscaleOffRaster.sceneSamples;
    const auto generation = p.targetGeneration;
    const unsigned previousSamples = p.camera.samples;
    if (!p.prepareRasterTargets(samples)) {
        auto bytes = Impl::stockBytes(p.camera.window) + p.rasterCandidateBytes() +
                     (p.upscaleRetiring ? p.upscaleRetiring->load() : 0);
        for (const auto& target : p.display.items) bytes += Impl::stockBytes(target.scene);
        for (const auto& view : p.upscales)
            bytes += view.stock.bytes + (view.part ? view.part->status().bytes : 0);
        const auto waiting = [&](upscaling::View& view) {
            p.sampleSwitch.wait(view);
            auto& state = view.state;
            state.sceneSamples = p.camera.samples;
            state.requestedSamples = upscaleRequestedSamples;
            state.gpuBytes = bytes;
        };
        waiting(*direct.upscale);
        for (const auto& view : views) waiting(*view->history.upscale);
        return false;
    }
    const bool newCamera = previousSamples != p.camera.samples;
    if (newCamera && spareRaster)
        std::swap(activeRaster, *spareRaster);
    if (generation != p.targetGeneration) {
        // A change of render targets alone keeps the window images, and the new targets have no history yet.
        if (newCamera)
            reset();
        const auto accepted = [](upscaling::View& view) {
            view.state.preparing = false;
            view.state.reason = UpscaleReason::none;
            view.state.detail.clear();
        };
        accepted(*direct.upscale);
        for (const auto& view : views) accepted(*view->history.upscale);
    }
    return true;
}
bool Pipeline::switchRaster(bool) { // setTargets defers the change to prepareTargetFrame.
    if (direct.upscale) impl_->askRaster(*this);
    const bool ready = impl_->switchRaster();
    if (!ready && direct.upscale) {
        auto& state = direct.upscale->state;
        impl_->sampleSwitch.report(state);
        state.gpuBytes = Impl::stockBytes(impl_->camera.window) + impl_->rasterCandidateBytes() +
                         (impl_->upscaleRetiring ? impl_->upscaleRetiring->load() : 0);
        if (!impl_->upscales.empty()) {
            const auto& view = impl_->upscales[0];
            state.gpuBytes += view.stock.bytes + (view.part ? view.part->status().bytes : 0);
        }
    }
    return ready;
}
const char* Pipeline::geometryWaits(unsigned slot, glm::uvec2 pixels, std::uint64_t detail, std::size_t objects, bool) {
    auto& my = *impl_;
    const auto* const compiles = my.wakeClusters();
    my.retryClusters();
    // Requests the memory while the programs compile.
    const auto fit = my.picks.reserve(my.shared(), my.farthest, slot, *my.clusterStore, pixels, detail, objects);
    geometryStale |= my.picks.widened();
    const char* const refused = webgpu::shortOfClusters(my.picks.missing(slot));
    geometryReason = refused ? refused : "";
    if (fit == rhi::Fit::later)
        geometryComing = unsigned(std::ranges::count_if(renderer.source().clusters.meshes, [](const auto& mesh) { return bool(mesh); }));
    return compiles ? compiles : fit == rhi::Fit::later ? clusters::COMING : fit == rhi::Fit::no ? refused : nullptr;
}
bool Pipeline::geometryBegun() const { return true; } // Its buffers are created together.
void Pipeline::returnMirror(unsigned) {} // The images of a view are granted together, and the budget of a mirror is fixed.
const char* Pipeline::cullingWaits(unsigned slot) { return impl_->cullingWaits(slot); }
bool Pipeline::selectResidentMaps(bool enabled) {
    return impl_->selectResident(enabled);
}
std::uint64_t Pipeline::layTerrain(unsigned material, unsigned slot, const detail::TerrainPack& pack) {
    return impl_->terrainLayers.place(impl_->shared(), material, slot, pack);
}
void Pipeline::configureTargets(std::span<const RenderTarget> list) {
    impl_->configureTargets(list);
}
bool Pipeline::resizePages(unsigned, unsigned side, bool optional) {
    if (optional)
        return false; // No local memory budget to size a larger array.
    return impl_->replacePages(side);
}
bool Pipeline::prepareDetail(unsigned target) {
    if (target == UINT32_MAX)
        return impl_->windowDetail();
    const auto& items = impl_->display.items;
    return target < items.size() && items[target].scene.temporal.bytes;
}
bool Pipeline::mirrorAvailable(unsigned target) const noexcept {
    if (target == UINT32_MAX)
        return impl_->camera.window.mirrored();
    const auto& items = impl_->display.items;
    return target < items.size() && items[target].scene.mirrored();
}

std::uint64_t Pipeline::targetStorage(unsigned index) const noexcept {
    const auto& items = impl_->display.items;
    if (index >= targets.size() || index >= items.size() || impl_->targetRequest) return 0;
    return impl_->targetImages(index) + impl_->scatter.bytes(1 + index);
}
void Pipeline::chargeViewStorage(RasterStorage& storage) const noexcept {
    storage.histories += impl_->camera.window.temporal.bytes;
    storage.pages += impl_->nextPages.images.bytes();
    storage.window += impl_->camera.window.mirrorExtra() + impl_->scatter.bytes(0) +
                      impl_->outlines.bytes() + impl_->debugShapes.bytes() + impl_->nextBytes();
    unsigned slot = 0;
    for (const auto& item : impl_->display.items)
        storage.targets += item.scene.temporal.bytes + item.scene.mirrorExtra() + impl_->scatter.bytes(++slot);
    if (impl_->targetRequest && !impl_->lazyRaster) { // The shared list describes images that do not exist yet.
        storage.targets = Impl::targetBytes(impl_->nextTargets.set, true);
        for (unsigned i = 0; i < impl_->display.items.size(); ++i)
            storage.targets += impl_->targetImages(i) + impl_->scatter.bytes(1 + i);
    }
    if (!impl_->upscales.empty()) {
        const auto candidateWindow = Impl::rasterImageBytes(impl_->rasterCandidate.images);
        storage.window += candidateWindow;
        // The shared list already describes the requested generation. Until
        // acceptance, charge the actual retained set and its complete candidate.
        storage.targets = impl_->rasterCandidateBytes() - candidateWindow;
        for (unsigned i = 0; i < impl_->display.items.size(); ++i)
            storage.targets += impl_->targetImages(i, false) + impl_->scatter.bytes(1 + i);
        const auto windowHistory = std::uint64_t(width) * height * 16;
        if (!impl_->camera.window.history[0].texture) storage.histories -= windowHistory;
        for (const auto& view : impl_->upscales) {
            storage.histories += view.stock.bytes;
            if (view.part) storage.histories += view.part->status().bytes;
        }
        if (impl_->upscaleRetiring) storage.histories += impl_->upscaleRetiring->load();
    }
}
void Pipeline::resize(unsigned w, unsigned h) {
    if (impl_->resize(w, h))
        acceptWindow();
    else
        settleWindow(false);
}
void Pipeline::acceptWindow() {
    const auto drawn = impl_->shape();
    if (drawn.views != activeViews)
        acceptViews(drawn.views);
    if (drawn.width == width && drawn.height == height)
        return;
    width = drawn.width;
    height = drawn.height;
    reset();
    if (impl_->request.hdr == Hdr::available)
        impl_->evaluate(); // A resize often follows a move to another display.
}
void Pipeline::settleWindow(bool view) {
    // The views of one frame keep their images. A call that requests others is valid at any time.
    if (batch || preparing)
        return;
    if (impl_->earlier.lostPictures())
        reset(); // The failed submissions should have written the histories.
    if (impl_->settle(view))
        acceptWindow();
    if (view && impl_->settlePages(askedPageSize))
        acceptPages(pageCount, askedPageSize);
    if (const auto images = view ? impl_->settleTargets() : std::nullopt) {
        batch.answered(*images);
        if (*images) {
            ++targetSet;
            for (auto& target : views) {
                target->renderer.reset();
                target->history.exposureFresh = true;
            }
        }
    }
}
bool Pipeline::prepareTarget(unsigned target, render::ViewInput& input, glm::uvec2& size) {
    if (!impl_->targetRequest)
        return true;
    const auto& items = impl_->display.items;
    if (target >= items.size()) {
        batch.missed(target, impl_->targetReason.empty());
        return false;
    }
    if (input.width == size.x && input.height == size.y) { // The view rejects any other size.
        size = {items[target].shape.width, items[target].shape.height};
        input.width = size.x;
        input.height = size.y;
    }
    return true;
}
void Pipeline::prepareWindow(render::ViewInput& input) {
    settleWindow();
    const auto& canvas = impl_->wanted;
    if (input.width == canvas.width && input.height == canvas.height) {
        input.width = width;
        input.height = height;
    } else if (width != canvas.width || height != canvas.height) {
        input.width = 0; // The view must be drawn at the requested size. A width of zero makes it reject this one.
    }
}
passes::Submission Pipeline::encodeView(const Packet& packet, const Lighting& light, const Effects& effects,
                                        unsigned, FrameStats::Totals* stats) {
    using Pending = passes::Submission::Pending;
    const int wanted = effects.finish.debug;
    const auto shown = passes::Submission::selectLayer(wanted, impl_->repeatable || impl_->layersMade.contains(wanted));
    auto selected = effects;
    selected.finish.debug = int(shown);
    if (!impl_->record(packet, light, selected, wanted, stats)) {
        if (packet.upscalePrepared && impl_->cameraPending())
            return Pending{Pending::Source::camera, UpscaleReason::none,
                           "The browser is compiling the camera programs for this view"};
        return Pending{};
    }
    const auto& sky = impl_->openSky;
    return passes::Submission::Picture{
        .diffuseBytes = impl_->lastDiffuseTail,
        .points = impl_->lastPoints,
        .contact = impl_->lastContact,
        .lamps = impl_->lastContactLamps,
        .outlined = impl_->lastOutlined,
        .rays = passes::rays::shadows(effects.rayShadows.enabled, passes::rays::noBrowser, false, 0),
        .scatter = impl_->lastScatter,
        .layer = shown,
        .volumeScale = impl_->smoke.drawnScale(),
        .volumeBytes = impl_->volumes.ready() ? impl_->volumes.bytes() : 0,
        .weatherBytes = impl_->falling ? impl_->falling->memory() : 0,
        .sky = {sky ? sky->memory() : 0, sky ? float(sky->age()) : 0.f,
                sky && sky->waits(), sky && sky->cloudy(), sky && sky->waits() ? sky->fault() : std::string{}}};
}
} // namespace raysynapse::gpu
#include "../pipeline-calls.hpp"
