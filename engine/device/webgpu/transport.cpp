#include "../passes/reflection.hpp"
#include "../passes/submission.hpp"
#include "../transport.hpp"
#include "../passes/weather.hpp"
#include "../passes/rays.hpp"
#include "../passes/field.hpp"
#include "../passes/stream.hpp"
#include "../passes/deform.hpp"
#include "../passes/pages.hpp"
#include "../passes/light-points.hpp"
#include "../passes/material.hpp"
#include "../passes/temporal.hpp"
#include "../passes/view-constants.hpp"
#include "../passes/view-plan.hpp"
#include "../passes/sky.hpp"
#include "../passes/upscale-bridge.hpp"
#include "../passes/output.hpp"
#include "../passes/frame-imports.hpp"
#include "../passes/frame-order.hpp"
#include "../lobe-packing.hpp"
#include <map>
#include <set>
#include "hidden.hpp"
#include "../passes/visibility.hpp"
#include "../passes/cluster-walk.hpp"
#include "map-scene.hpp"
#include "../../materials/sky.hpp"
#include "../../render/atmosphere.hpp"
#include "bend.hpp"
#include "clusters.hpp"
#include "depth-pyramid.hpp"
#include "depth-shaders.hpp"
#include "field-copies.hpp"
#include "submission-check.hpp"
#include "skinning.hpp"
#include "overlay.hpp"
#include "focus.hpp"
#include "outline.hpp"
#include "debug-draw.hpp"
#include "output.hpp"
#include "fog.hpp"
#include "volumes.hpp"
#include "sky.hpp"
#include "air.hpp"
#include "parts.hpp"
#include "upscale-part.hpp"
#include "targets.hpp"
#include "ambient-occlusion.hpp"
#include "contact-shadows.hpp"
#include "scatter.hpp"
#include "reflections.hpp"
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

namespace engine::gpu {
void passes::warn(const char* message) {
    // Browser players treat stderr as a failed frame.
    emscripten_log(EM_LOG_CONSOLE | EM_LOG_WARN, "%s", message);
}

using namespace engine::webgpu;
namespace fp = passes::field;
namespace st = passes::stream;
namespace mx = passes::mixed;
namespace fo = passes::frame;
namespace li = passes::lighting;
namespace tx = passes::transparency;
namespace mr = passes::material;
namespace po = passes::output;

struct Pipeline::Impl final : MapScene {
    using MapScene::cameraPending;
    using MapScene::replace;
    using MapScene::selectResident;
    detail::SkinUpload skin;
    webgpu::BendPass bends;
    webgpu::SkinPass skins;
    Image environment, atmosphere;
    wgpu::Buffer localData, pageTable, pageMatrices;
    struct DiffuseKernel {
        wgpu::ComputePipeline program;
        wgpu::BindGroup bindings;
    };
    std::array<DiffuseKernel, li::count> diffuseKernels;
    // What clouds leave of the sun, for the hits of rays. Null where the staged programs do not know clouds.
    wgpu::Buffer noClouds, cloudsOnBounce;
    void prepareDiffusePrograms() {
        for (unsigned index = 0; index < diffuseKernels.size(); ++index) {
            auto& kernel = diffuseKernels[index];
            const auto& program = li::programs[index];
            const auto module = shader(shaderDirectory, program.name);
            const wgpu::ComputePipelineDescriptor desc{.compute = {.module = module, .entryPoint = program.entry}};
            kernel.program = gpu.CreateComputePipeline(&desc);
        }
        if (names(shaderDirectory, "diffuse-field", "@binding(2)")) // The map of cloud shadow. The npm package shortens its name.
            cloudsOnBounce = noClouds = buffer(wgpu::BufferUsage::Storage, 16, nullptr, "No clouds");
        bindDiffuse();
    }
    void bindDiffuse() {
        for (unsigned index = 0; index < diffuseKernels.size(); ++index) {
            auto& kernel = diffuseKernels[index];
            const auto layout = kernel.program.GetBindGroupLayout(0);
            const bool lit = cloudsOnBounce && li::programs[index].clouds; // These let rays hit something.
            kernel.bindings = lit ? group(layout, {bind(0, frame), bind(1, localData), bind(2, cloudsOnBounce)})
                                  : group(layout, {bind(0, frame), bind(1, localData)});
        }
    }
    // Quality::virtualGeometry: the meshes and the passes that pick from them.
    std::optional<clusters::Store> clusterStore;
    std::string clusterReason;
    webgpu::ClusterPass picks;
    std::unique_ptr<clusters::Constants> clusterFrame;
    // The depth that both of them test against, and Quality::occlusionCulling.
    webgpu::DepthPyramid farthest;
    webgpu::HiddenPass hiding;
    passes::visibility::Writer visibilityWriter;
    static constexpr passes::selection::Walk<wgpu::ComputePipeline> clusterWalk{};
    std::string cullingReason;
    std::array<bool, 2> depthSamples{}; // One sample and four.
    bool auxiliaryProbes = false, auxiliaryOcclusion = false, auxiliaryContacts = false;
    bool clustersAwake = false, clustersReady = false;
    void createFarthest(bool later) {
        if (!farthest.ready())
            farthest.create(gpu, [&](const char* name) { return shader(shaderDirectory, name); }, depthSamples[0], depthSamples[1], later);
    }
    // Called before activating another prepared raster profile. The optional
    // path starts with programs for the active sample count alone; an off edit
    // asks for the other kernels here, while its last picture remains visible.
    bool prepareRasterAuxiliary(unsigned samples) {
        const auto load = [&](const char* name) { return shader(shaderDirectory, name); };
        depthSamples[samples == 4] = true;
        const bool depthReady = !farthest.ready() || farthest.add(load, samples, !repeatable);
        if ((auxiliaryProbes || auxiliaryOcclusion) && !lightPoints.ready(samples))
            lightPoints.add(shared(), webgpu::OutputPass::SLOTS, samples, auxiliaryProbes, auxiliaryOcclusion);
        if (auxiliaryContacts && !contacts.ready(samples))
            contacts.add(gpu, load, samples);
        return depthReady;
    }
    void createPicks(bool later) {
        createFarthest(later);
        picks.create(gpu, [&](const char* name) { return shader(shaderDirectory, name); }, later);
    }
    // When to ask the browser again for what it has refused. It answers later, so each buffer remembers a no until then.
    passes::visibility::MemoryWait pickWait, hideWait;
    // What a view tested when culling had no memory for it, why, and whether the browser said no.
    struct Uncovered {
        const char* why = nullptr;
        glm::uvec2 pixels{0};
        std::size_t tested = 0;
        unsigned words = 0;
        bool refused = false;
    };
    std::array<Uncovered, webgpu::HiddenPass::SLOTS> uncovered; // The window, then each render target.
    std::array<bool, webgpu::HiddenPass::SLOTS> flat{};         // Views without a depth pyramid for clusters, after a no.
    void askCulling() {
        farthest.retry(), hiding.retry(), hideWait.retry();
        for (auto& view : uncovered)
            view.refused = false;
    }
    void askClusters() {
        picks.retry(), farthest.retry(), pickWait.retry();
        flat = {};
    }
    // Why Quality::occlusionCulling cannot draw a view yet, or null.
    const char* cullingWaits(unsigned slot) {
        if (!farthest.arrived() || !hiding.arrived())
            return "The browser is still compiling its shaders";
        if (hideWait.again(std::ranges::any_of(uncovered, &Uncovered::refused)))
            askCulling();
        const auto& view = uncovered[slot];
        if (view.why)
            (void)covers(slot, view.pixels, view.tested, view.words);
        return view.why;
    }
    // Whether culling has the memory for a view that tests so many objects. Until then every object draws.
    bool covers(unsigned slot, glm::uvec2 pixels, std::size_t tested, unsigned words) {
        const auto depth = farthest.reserve(slot, pixels), lists = hiding.reserve(tested, words), fit = std::max(depth, lists);
        uncovered[slot] = {fit == webgpu::Fit::yes ? nullptr
                : fit == webgpu::Fit::later ? "The memory for occlusion culling is on its way"
                                            : webgpu::shortOfCulling(depth == webgpu::Fit::no ? webgpu::Refused::depth : hiding.refused()),
                pixels, tested, words, fit == webgpu::Fit::no};
        return fit == webgpu::Fit::yes;
    }
    // Models came or went. Clear a refusal before the store tries to grow, or before the lists if it does not.
    void retryClusters() {
        if (picks.changed(*clusterStore))
            askClusters();
    }
    // The first requests for clusters, as large as a view of the whole scene needs them. The first frame would ask for the same,
    // but behind the programs, and no answer comes while the browser compiles those.
    void askEarly(glm::uvec2 window, TemporalScale scale) {
        clusterStore->follow(scene.clusters);
        if (clusterStore->bodiesAlone()) // These wait for a view that gains from clusters.
            return;
        const auto all = clusters::crowd(scene, *clusterStore);
        const auto view = detail::temporalViewport(scale, window.x, window.y);
        picks.open(gpu), farthest.open(gpu);
        retryClusters();
        const auto depth = farthest.reserve(0, {view.width, view.height});
        (void)picks.reserve(*clusterStore, all.detail, all.objects, {view.width, view.height}, depth);
    }
    // Start the programs when a view first draws from clusters. The browser compiles them in the
    // background, and detail levels draw until it is done. Returns why they cannot draw yet, or null.
    const char* wakeClusters() {
        if (clustersReady)
            return nullptr;
        if (!clustersAwake) {
            createPicks(!repeatable);
            wakeCollected();
            clustersAwake = true;
        }
        clustersReady = repeatable || (farthest.arrived() && picks.arrived() && collectedReady());
        return clustersReady ? nullptr : "The browser is still compiling its shaders";
    }
    passes::lighting::PointPass<webgpu::EffectContext> lightPoints;
    webgpu::ContactPass contacts; // Quality::contactShadows.
    mx::Sequence cameraOrder;
    unsigned diffuseDraws = 0; // Quality::diffuseDraws, or fewer where a buffer cannot hold them.
    // Room for what the largest view so far keeps there.
    void reserveLight(uint64_t bytes) {
        if (bytes > std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize))
            throw std::length_error("Diffuse grid exceeds this device's storage buffer limit");
        if (bytes <= localData.GetSize())
            return;
        const auto grown = buffer(wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc, bytes, nullptr, "Scene draws");
        const auto encoder = gpu.CreateCommandEncoder();
        encoder.CopyBufferToBuffer(localData, 0, grown, 0, localData.GetSize()); // The probes stay.
        ScenePass::submit(encoder);
        gpu.replace(localData, grown);
        bindScene();
        if (diffuseKernels[0].program)
            bindDiffuse();
    }
    // Whether these programs can draw such surfaces now. Starts the compiler for one that was not asked for.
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
        const bool split = std::ranges::find(thin.enabled, 1) != thin.enabled.end();
        return depthCoverage.complete(offscreen, split, draws, scene, route, seeing, holes,
                                      [&](const render::Material& material, bool cut) {
            if (material.shader < 0)
                return cut && (!camera.holes || masked) ? Status::missing : Status::ready;
            const auto& host = camera.surfaces[size_t(material.shader)];
            if (cut || !host.depth)
                return Status::missing;
            return available(*host.depth, {!material.doubleSided, material.doubleSided}) ? Status::ready : Status::pending;
        });
    }
    uint64_t solveDiffuse(const wgpu::CommandEncoder& encoder, const li::Bounce& work, bool reuse) {
        return work.record(diffuseKernels, reuse, [&](const DiffuseKernel& kernel, unsigned groups, bool) {
            auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Bounce light"});
            pass.SetPipeline(kernel.program);
            pass.SetBindGroup(0, kernel.bindings);
            pass.DispatchWorkgroups(groups);
            pass.End();
        });
    }
    std::vector<wgpu::TextureView> pageLayers;
    std::vector<wgpu::BindGroup> pageGroups;
    std::vector<detail::PageFrame> transforms;
    Sides casters;
    Sides solidCasters; // Depth alone, for casters without an alpha cutoff.
    bool tiled = false;    // A tile-based GPU.
    bool measured = false; // A GPU on which drawing the depth first was measured.
    bool hasEnvironment = false, reverse = false;
    glm::vec3 fogSky{0}; // The environment's mean radiance, which fog scatters as its ambient.
    wgpu::BindGroup light;
    wgpu::BindGroupLayout lightLayout, sceneLayout, pageBindings;
    // Quality::ambientOcclusion. Photometric scene groups bind a field at 13; the stock group
    // binds the pass's empty buffer. sceneGeneration counts remakes of the stock group.
    webgpu::OcclusionPass occlusion;
    wgpu::Buffer noOcclusion;
    bool occlusionLayout = false; // The scene layout declares the field.
    unsigned sceneGeneration = 0;
    wgpu::Sampler clamp, pageCompare, pageNearest;
    bool lit = false;
    Sides lightStates;
    std::optional<Sides> masked, integrated, alternate, layers, maskedLayers;
    // Keep the sun map and camera independent. A profile that changes only
    // one dimension reuses the other set, including its shader states.
    struct Sun {
        unsigned resolution;
        Image depth, normals, flux;
        wgpu::BindGroup shading, surface, mirror; // The camera, and the reflection passes when reserved.
    };
    Sun sun;
    std::optional<Sun> spareSun;
    // Both host lists follow Quality::shaders order. With Quality::lobes the program of lobed stock materials
    // comes next, and then one for the lobed materials of each host shader. See detail::LobeRoute.
    struct Host {
        Sides light, caster, outlined;
        std::optional<Sides> layers;
    };
    std::vector<Host> hosts;
    // Quality::lobes: the program index of lobed stock materials and the scene-colour copy.
    int lobeProgram = -1;
    wgpu::BindGroupLayout mipLayout, lobeLayout, independentLayout;
    Prepared mipState;
    Image noColourImage;
    std::vector<uint8_t> seeing; // Host shaders that call behind, by Quality::shaders index, or empty.
    std::vector<uint8_t> lobedHosts; // Those staged with LOBES, or empty.
    std::vector<wgpu::ShaderModule> hostVertices; // The vertex program of each host shader.
    struct PackedPair {
        wgpu::TextureView rgb, alpha, map;
    };
    std::map<std::pair<int, int>, PackedPair> packedPairs, coatPairs;
    using LobeMapIds = std::array<int, render::MaterialLobes::mapCount>;
    std::vector<std::optional<LobeMapIds>> boundLobes; // The maps of each lobed material. See bindLobes.
    wgpu::BindGroup plainLobes;
    bool packedLobes = true;
    bool coatMapsLimited = false; // Pipeline::coatMapsLimited.
    std::vector<std::optional<Sides>> otherLobeLayers;
    detail::ThinDraws thin;
    wgpu::Buffer widths, splitIndices;
    tx::Lists late;
    detail::ReceiverDraws receivers; // Of the reflection pass.
    PictureSet pictures; // Quality::hostPictures, group 2 of every other host shader.
    void bindPictures(const wgpu::RenderPassEncoder& cmds, int shader) const {
        if (pictures && shader >= 0 && shader != terrainHost && (lobeProgram < 0 || shader < lobeProgram))
            cmds.SetBindGroup(2, pictures.group);
    }
    // The terrain_layers host shader binds each material's layers as group 2.
    TerrainLayerSet terrainLayers;
    int terrainHost = -1;
    template <class Emit> void layered(const wgpu::RenderPassEncoder& cmds, std::span<const unsigned> ids, int shader,
                                       Emit&& emit) const {
        if (shader < 0 || shader != terrainHost) {
            bindPictures(cmds, shader);
            emit(ids);
            return;
        }
        size_t first = 0;
        for (size_t i = 1; i <= ids.size(); ++i)
            if (i == ids.size() || scene.draws[ids[i]].material != scene.draws[ids[first]].material) {
                cmds.SetBindGroup(2, terrainLayers.group(scene.draws[ids[first]].material));
                emit(ids.subspan(first, i - first));
                first = i;
            }
    }
    struct Camera {
        unsigned samples;
        std::vector<Prepared> deferred; // Owned recipes of an optional inactive profile.
        ViewImages window; // Direct path. Active depth is shared with ScenePass.
        wgpu::BindGroupLayout postLayout;
        Prepared post, postLinear, postKept; // The last two feed the output pass. postKept writes the history alone.
        Sides solids, blends, support;
        std::optional<Sides> depth;                // Depth alone of solids without an alpha cutoff.
        std::optional<Sides> holes;                // The same for cut-outs, through their alpha test.
        std::optional<Versions> front;             // Shades them after that.
        std::optional<Versions> lean;              // solids without what a frame does not use.
        std::optional<Sides> emitters; // Blended draws that drop the history of what is behind them.
        Prepared composite, compositeLinear;
        // The copy of the solid scene and how far it lies. See createCopy.
        wgpu::BindGroupLayout copyLayout, distanceLayout;
        Prepared copy, pair, distance;
        struct Surface {
            Sides opaque, blended;
            std::optional<Versions> lean; // opaque without what a frame does not use.
            // For a host surface shader that never discards: depth alone, and the shading after it.
            // Draws with an alpha cutoff do not use them.
            std::optional<Sides> depth;
            std::optional<Versions> front;
        };
        std::vector<Surface> surfaces;
    };
    Camera camera;
    bool lazyRaster = false;
    struct Overlay;
    struct RasterCandidate {
        ViewImages images;
        DisplayTargets targets;
        std::unique_ptr<Overlay> overlay;
        wgpu::CommandBuffer clear;
        std::shared_ptr<std::atomic<int>> checked;
        unsigned samples = 0;
        bool replaceTargets = false, ownsOverlay = false;
        UpscaleReason failure = UpscaleReason::memoryRefused;
        std::string fault;
    } rasterCandidate;
    std::optional<std::vector<RenderTarget>> targetRequest;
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
            std::array<wgpu::BindGroup, 2> resolve;
            std::shared_ptr<std::atomic<int>> checked;
            bool missingHistory = false;
            std::uint64_t bytes = 0, requestedBytes = 0;
        } stock;
        passes::temporal::Sample sample;
        wgpu::Texture inputColor, inputReflection;
        wgpu::TextureView foregroundResult;
        std::array<wgpu::BindGroup, 2> foregroundResolve;
        std::array<std::array<SceneColour::Binding, 3>, 2> foregroundShading;
    };
    std::vector<UpscaleView> upscales;
    webgpu::UpscalePart::SharedPrograms upscalePrograms;
    UpscaleFormatTier upscaleTier = UpscaleFormatTier::none;
    std::shared_ptr<std::atomic<std::uint64_t>> upscaleRetiring;
    bool drawn = false; // A picture has been sent. Until then the browser works on nothing that Off can do without.
    bool repeatable = false;     // Config::repeatable. Compile on the spot where a frame would otherwise draw another way.
    ViewProfile profile;
    // A view without a history binds these to the reconstruction layout. The stock path reads neither.
    std::array<wgpu::Buffer, 2> noDetail;
    std::uint64_t lastHistoryBytes = 0;
    bool lastSupersampled = false;
    LightPointState lastPoints;
    bool lastContact = false;
    unsigned lastContactLamps = 0;
    webgpu::ScatterPass scatter; // Quality::scatterBlur.
    Sides scattering;            // Lobed surfaces that keep their light apart. For packed maps only.
    std::optional<Versions> scatteringFront; // The same without what a frame does not use.
    ScatterMode lastScatter = ScatterMode::none;
    uint64_t lastDiffuseTail = 0;
    std::vector<Camera::Surface> otherLobes; // The same programs for the other way to bind the maps, from lobeProgram on.
    std::optional<Camera> spareCamera;
    const render::Scene& scene;

    // Optional post-resolve HUD, created by the first nonempty setHud,
    // render target set or present. The window's draw keeps its quads here. A present brings its own.
    struct Overlay {
        HudPass pass;
        std::vector<HudQuad> quads;
        std::shared_ptr<const render::GlyphSheet> sheet;
    };
    std::unique_ptr<Overlay> overlay;
    std::filesystem::path shaderDirectory;
    // Only the camera fragment program reads the diffuse grid. Keep the
    // original programs for vertex, light, shadow and supplied-panel passes.
    // Baked light also has its own camera vertex programs.
    wgpu::ShaderModule scenePixel(const Quality& quality, std::string name) const {
        if (quality.bakedLight)
            name.insert(0, "baked-");
        else if (quality.diffuseGrid && quality.photometric && !quality.indirectSurfaces)
            name.insert(0, "grid-");
        return shader(shaderDirectory, name.c_str());
    }

    std::vector<wgpu::TextureView> sceneViews;
    std::vector<uint8_t> modes;
    std::vector<render::Format> formats;
    std::vector<MaterialMaps> bound;
    DisplayTargets display;
    passes::deform::Frame posing;
    bool mapsEnabled = false, bent = false;
    std::vector<uint8_t> moving; // Host shaders with materialVertex, by Quality::shaders index.
    // Quality::outputPass: automatic exposure and the extended-range canvas.
    std::optional<webgpu::EffectContext> effectContext; // For what is written once for every graphics API.
    webgpu::EffectContext& shared() {
        return effectContext ? *effectContext
                             : effectContext.emplace(gpu, [this](const char* file) { return shader(shaderDirectory, file); });
    }
    webgpu::OutputPass mapping;
    webgpu::FocusPass focus; // Quality::focusBlur.
    webgpu::OutlinePass outlines;
    webgpu::PassTimer timing{gpu};
    webgpu::Watch watch;
    webgpu::DebugPass debugShapes;
    Sides outlined; // Stock draws with an outline.
    detail::OutputTrack track{webgpu::OutputPass::SLOTS};
    // Quality::fogTile: volumetric fog. Every photometric scene program without atmosphere reads
    // binding 12: what the fog and the open sky put there, or a header that says off.
    webgpu::AirVolume air;
    webgpu::FogPass fog;
    webgpu::VolumePass volumes; // Quality::volumes.
    detail::VolumeFrame smoke;  // What it does for the view being recorded.
    webgpu::SkyPass sky, atmosphereSky; // Quality::sky and optional FSR atmosphere sky.
    std::unique_ptr<webgpu::OpenSkyPart> openSky; // Quality::openSky.
    std::unique_ptr<webgpu::WeatherPart> falling; // Quality::weather.
    std::array<glm::vec3, 4> skyAround{}; // Light from all around in Quality::environment, for drops.
    bool skyLit = false;         // The scene groups read its atlas and not that of Quality::environment.
    // Surface pass and scene draw share instances but use different frame constants.
    webgpu::ReflectionPass reflect;
    Image noReflection;
    wgpu::Buffer surfaceFrame, mirrorFrame;
    bool temporalMirror = false;
    Output request;
    OutputState state{.format = "bgra8unorm sRGB"};
    bool hdrActive = false;
    unsigned checks = 0;

    struct CustomStage {
        wgpu::Buffer uniforms;
        wgpu::BindGroupLayout layout;
        Prepared post;
        std::vector<wgpu::BindGroupEntry> resources;
        std::array<wgpu::BindGroup, 2> groups;
    } extension;

    struct FieldStage {
        // A queue write precedes the whole submission. Each dispatch needs
        // its own aligned view of its constants, even in one compute pass.
        struct Step {
            detail::FieldDispatch dispatch;
            std::byte padding[256 - sizeof(detail::FieldDispatch)];
        };
        static_assert(sizeof(Step) == 256);
        FieldProgram program{};
        wgpu::Buffer inputs, parameters, uniforms;
        std::array<wgpu::Buffer, 2> states;
        std::array<wgpu::BindGroup, 2> updates;
        struct Resolve {
            wgpu::BindGroup group;
            fp::Resolve buffers;
        };
        std::array<std::array<Resolve, 2>, 2> resolve;
        wgpu::ComputePipeline compute;
        std::vector<Step> steps;
        FieldCopies copies;
        SubmissionCheck submission;
        void checkSubmission() {
            submission.check("Unconfirmed WebGPU field update. Recreate the pipeline and restore the field");
            copies.checkSubmission();
        }
        fp::Schedule schedule;
        wgpu::BindGroupLayout schema;
        fp::Kernel shaderBindings;
        std::unique_ptr<fp::Compute> commands;

        [[nodiscard]] fp::Bindings bindings() const {
            const auto id = [](const wgpu::Buffer& buffer) { return reinterpret_cast<std::uintptr_t>(buffer.Get()); };
            return {id(inputs), {id(states[0]), id(states[1])}};
        }
        unsigned buffers() const { return program.graph ? 1u : 2u; }
    } field;

    void makeField(const Config& cfg, FieldProgram program) {
        constexpr auto stage = wgpu::ShaderStage::Compute;
        if (!limits.minUniformBufferOffsetAlignment ||
            sizeof(FieldStage::Step) % limits.minUniformBufferOffsetAlignment ||
            !limits.maxDynamicUniformBuffersPerPipelineLayout ||
            limits.maxStorageBuffersPerShaderStage < (program.graph ? 2u : 3u) ||
            program.states > limits.maxStorageBufferBindingSize / sizeof(glm::vec4) ||
            limits.maxComputeWorkgroupSizeX < 64 || limits.maxComputeInvocationsPerWorkgroup < 64 ||
            (program.states + 63) / 64 > limits.maxComputeWorkgroupsPerDimension)
            throw std::invalid_argument("WebGPU field exceeds compute or binding limits");
        field.program = program;
        field.inputs = buffer(wgpu::BufferUsage::Storage, sizeof(glm::vec4) * program.inputs, nullptr, "Host field");
        for (unsigned i = 0; i < field.buffers(); ++i)
            field.states[i] = buffer(wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc,
                                     sizeof(glm::vec4) * program.states, nullptr, "Host field");
        field.uniforms = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
        field.steps.resize(FieldFrame::maxSteps);
        field.parameters = buffer(wgpu::BufferUsage::Uniform, sizeof(FieldStage::Step) * field.steps.size(), nullptr, "Host field");
        auto step = uniform(0, stage);
        step.buffer.hasDynamicOffset = true;
        auto output = storage(program.graph ? 2 : 3, stage);
        output.buffer.type = wgpu::BufferBindingType::Storage;
        auto& schema = field.schema;
        schema = program.graph ? layout({step, storage(1, stage), output})
                               : layout({step, storage(1, stage), storage(2, stage), output});
        const wgpu::ComputePipelineDescriptor desc{
            .layout = pipelineLayout({schema}),
            .compute = {.module = shader(cfg.shaderDirectory, program.graph ? "field-graph" : "field-step"),
                        .entryPoint = "csField"}};
        field.compute = gpu.CreateComputePipeline(&desc);
        auto range = bind(0, field.parameters);
        range.size = program.graph ? sizeof(detail::FieldDispatch) : sizeof(detail::FieldDispatch::words);
        if (program.graph)
            field.updates[0] = group(schema, {range, bind(1, field.inputs), bind(2, field.states[0])});
        else
            for (unsigned i = 0; i < 2; ++i)
                field.updates[i] = group(schema, {range, bind(1, field.inputs), bind(2, field.states[i]),
                                                  bind(3, field.states[1 - i])});
        const auto id = [](const auto& native) { return reinterpret_cast<std::uintptr_t>(native.Get()); };
        field.shaderBindings = {id(field.compute), id(schema), {id(field.updates[0]), id(field.updates[1])},
                                field.bindings(), id(field.parameters), limits.maxComputeWorkgroupsPerDimension,
                                field.inputs.GetSize(), {field.states[0].GetSize(),
                                field.states[1] ? field.states[1].GetSize() : 0}};
        field.commands = std::make_unique<fp::Compute>();
    }

    void encodeField(const wgpu::CommandEncoder& encoder, std::span<const glm::vec4> inputs, const fp::Plan& plan,
                     FieldCopies::Slot* snapshot, fp::Resolve resolve, fp::Lease& lease) {
        const auto memory = [](const wgpu::Buffer& buffer) {
            return fp::Memory{reinterpret_cast<std::uintptr_t>(buffer.Get()), buffer.GetSize()};
        };
        if (snapshot)
            snapshot->prepare(gpu, field.states[plan.result]);
        const fp::Transfer pages{.parameters = memory(field.parameters),
                                 .snapshot = snapshot ? memory(snapshot->staging) : fp::Memory{},
                                 .resolve = resolve, .copySlot = field.copies.index(snapshot)};
        field.commands->prepare(field.schedule, plan, field.bindings(), field.shaderBindings, pages, lease);
        if (!plan.upload)
            return;
        queue.WriteBuffer(field.inputs, 0, inputs.data(), inputs.size_bytes());
        // WebGPU zero-initializes new buffers. Encode subsequent resets on
        // this submission so an abandoned recording cannot erase the field.
        if (plan.clearStates)
            for (unsigned i = 0; i < plan.buffers; ++i)
                encoder.ClearBuffer(field.states[i]);
        if (plan.steps.empty())
            return;
        const auto count = plan.steps.size();
        for (unsigned i = 0; i < count; ++i)
            field.steps[i].dispatch = plan.steps[i].dispatch;
        queue.WriteBuffer(field.parameters, 0, field.steps.data(), count * sizeof(FieldStage::Step));
        auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Field"});
        pass.SetPipeline(field.compute);
        // Each dispatch is a separate usage scope. Graph passes share one
        // atomic arena, while ordinary steps alternate their state buffers.
        field.commands->record(field.schedule, plan, field.bindings(), [&](const fp::Step&, const rhi::Dispatch& command) {
            const auto offset = fp::Compute::dynamicOffset(command);
            pass.SetBindGroup(0, field.updates[command.table.handle.id.slot], 1, &offset);
            pass.DispatchWorkgroups(command.groups.x, command.groups.y, command.groups.z);
        });
        pass.End();
    }

    // The textures outlive the caller's CPU bake.
    template <class T> Image uploadAtlas(unsigned width, unsigned height, std::span<const T> pixels) {
        const wgpu::Extent3D extent{width, height, 1};
        const auto format = sizeof(T) == 1 ? wgpu::TextureFormat::RGBA8Unorm : HDR;
        auto texture =
            image(extent, format, wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst, "Sky tables");
        if (!pixels.empty()) {
            const wgpu::TexelCopyTextureInfo out{.texture = texture.texture};
            const wgpu::TexelCopyBufferLayout rows{.bytesPerRow = extent.width * 4 * unsigned(sizeof(T)),
                                                   .rowsPerImage = extent.height};
            queue.WriteTexture(&out, pixels.data(), pixels.size_bytes(), &rows, &extent);
        }
        return texture;
    }
    template <class Atlas> Image uploadAtlas(const Atlas* data) {
        return data ? uploadAtlas<uint16_t>(data->width, data->height, data->rgba16f)
                    : uploadAtlas<uint16_t>(1, 1, {});
    }

    wgpu::TextureView resolveTexture(const ResolveTexture& src) {
        if (!src.layers.empty())
            return uploadLayers(src.layers);
        return src.rgba16f.empty() ? uploadAtlas(src.width, src.height, src.rgba8).view
                                   : uploadAtlas(src.width, src.height, src.rgba16f).view;
    }

    wgpu::Sampler resolveSampler(ResolveSampler mode) const {
        if (mode == ResolveSampler::anisotropicRepeat)
            return wrap;
        wgpu::SamplerDescriptor desc{};
        if (mode != ResolveSampler::nearestClamp) {
            desc.minFilter = desc.magFilter = wgpu::FilterMode::Linear;
            desc.mipmapFilter = wgpu::MipmapFilterMode::Linear;
        }
        if (mode == ResolveSampler::linearRepeat)
            desc.addressModeU = desc.addressModeV = desc.addressModeW = wgpu::AddressMode::Repeat;
        return gpu.CreateSampler(&desc);
    }

    void makeCustom(const ResolveProgram& program, std::vector<wgpu::BindGroupLayoutEntry> entries) {
        constexpr unsigned firstTexture = 5, firstSampler = 20;
        static_assert(firstTexture + ResolveProgram::maxTextures <= firstSampler);
        if (3 + program.textures.size() > limits.maxSampledTexturesPerShaderStage ||
            1 + program.samplers.size() > limits.maxSamplersPerShaderStage)
            throw std::invalid_argument("Resolve textures or samplers exceed WebGPU device limits");
        extension.uniforms = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
        // Only the three frame textures change on resize. Keep the application
        // resources alive through their views, without retaining its spans.
        auto& resources = extension.resources;
        resources.resize(firstTexture);
        resources[0] = bind(0, extension.uniforms);
        resources[4] = bind(4, clamp);
        for (unsigned i = 0; i < program.textures.size(); ++i) {
            const auto& src = program.textures[i];
            entries.push_back(sampled(firstTexture + i, false, src.layers.size() > 1));
            resources.push_back(bind(firstTexture + i, resolveTexture(src)));
        }
        for (unsigned i = 0; i < program.samplers.size(); ++i) {
            const auto mode = program.samplers[i];
            auto entry = sampler(firstSampler + i);
            if (mode == ResolveSampler::nearestClamp)
                entry.sampler.type = wgpu::SamplerBindingType::NonFiltering;
            entries.push_back(entry);
            resources.push_back(bind(firstSampler + i, resolveSampler(mode)));
        }
        extension.layout = layout(entries);
    }

    // Only the sky profiles declare the extra binding. Keep the existing
    // layouts and resource counts for every other shader family.
    template <class... E> wgpu::BindGroupLayout skyLayout(unsigned slot, const E&... entries) const {
        return atmosphere.view ? layout({entries..., sampled(slot)}) : layout({entries...});
    }
    // The second reflection input reuses the mirror's velocity attachment.
    // Use independent placeholders during both captures, including the packed pass.
    template <class... E> wgpu::BindGroupLayout sceneSchema(const E&... entries) const {
        if (atmosphere.view)
            return occlusionLayout ? layout({entries..., sampled(11), storage(13, FRAGMENT)})
                                   : layout({entries..., sampled(11)});
        const auto schema = [&](const auto&... extra) {
            return occlusionLayout
                       ? layout({entries..., storage(12, FRAGMENT), storage(13, FRAGMENT), sampled(14), sampled(19), extra...})
                       : layout({entries..., storage(12, FRAGMENT), sampled(14), sampled(19), extra...});
        };
        return noColourImage.view ? schema(sampled(18)) : schema();
    }
    template <class... E>
    wgpu::BindGroup sceneGroup(const wgpu::BindGroupLayout& schema, const wgpu::Buffer& field,
                               const wgpu::TextureView& copy, const wgpu::TextureView& reflected,
                               const wgpu::TextureView& velocity, const E&... entries) const {
        if (atmosphere.view)
            return field ? group(schema, {entries..., bind(11, atmosphere.view), bind(13, field)})
                         : group(schema, {entries..., bind(11, atmosphere.view)});
        const auto& volume = air.buffer();
        const auto result = bind(14, reflected ? reflected : noReflection.view);
        const auto motion = bind(19, velocity ? velocity : noReflection.view);
        const auto make = [&](const auto&... extra) {
            return field ? group(schema, {entries..., bind(12, volume), bind(13, field), result, motion, extra...})
                         : group(schema, {entries..., bind(12, volume), result, motion, extra...});
        };
        return noColourImage.view ? make(bind(18, copy ? copy : noColourImage.view)) : make();
    }
    template <class... E>
    wgpu::BindGroup skyGroup(const wgpu::BindGroupLayout& schema, unsigned slot, const E&... entries) const {
        return atmosphere.view ? group(schema, {entries..., bind(slot, atmosphere.view)})
                               : group(schema, {entries...});
    }

    Sun makeSun(unsigned resolution) const {
        const wgpu::Extent3D extent{resolution, resolution, 1};
        return {resolution, image(extent, DEPTH, ATTACH, "Sun map depth"), image(extent, HDR, ATTACH, "Sun map"),
                image(extent, HDR, ATTACH, "Sun map"), {}};
    }

    Impl(render::Scene& scene, const Config& cfg, Quality& quality)
        : MapScene(scene, cfg.canvas, sizeof(detail::Constants), quality.materialMaps, cfg.forceUncompressedTextures),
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
        moving = detail::movingShaders(cfg.shaderDirectory, quality);
        seeing = detail::seeingShaders(cfg.shaderDirectory, quality);
        lobedHosts = detail::lobedShaders(cfg.shaderDirectory, quality);
        detail::checkPicturesRead(cfg.shaderDirectory, quality);
        detail::checkBaked(scene, quality.bakedLight);
        bakedLight = quality.bakedLight; // Before uploadScene.
        shaderDirectory = cfg.shaderDirectory;
        for (const unsigned samples : {1u, 4u})
            depthSamples[samples == 4] = quality.sceneSamples == samples ||
                                         (!quality.upscale && quality.alternateRaster && quality.alternateRaster->sceneSamples == samples);
        if (quality.virtualGeometry) { // Before the first program.
            const auto* obstacle = detail::geometryObstacle(quality, scene, cfg.shaderDirectory);
            if (!obstacle)
                obstacle = picks.fit(limits);
            if (obstacle) {
                clusterReason = obstacle;
            } else {
                clusterStore.emplace((std::min)(std::uint64_t(quality.virtualGeometry) << 20, picks.most()), clusters::ENTRIES);
                clusterStore->fits = [this](std::uint64_t treeBytes, std::uint64_t poolBytes) {
                    retryClusters();
                    return picks.stock(queue, treeBytes, poolBytes);
                };
                clusterFrame = std::make_unique<clusters::Constants>();
                // A scene that draws none yet does not wait for the programs. See wakeClusters.
                clustersAwake = clusters::stands(scene.clusters);
                if (clustersAwake) {
                    askEarly({cfg.width, cfg.height}, quality.temporalScale);
                    createPicks(false);
                }
                enableCollected(cfg.shaderDirectory, clustersAwake);
            }
        }
        // Every object in view draws until the browser has compiled these.
        const auto* hides = detail::cullingObstacle(quality, scene, cfg.shaderDirectory);
        if (!hides)
            hides = webgpu::HiddenPass::fit(limits);
        if (hides) {
            cullingReason = hides;
        } else {
            createFarthest(!cfg.repeatable);
            hiding.create(gpu, [&](const char* name) { return shader(shaderDirectory, name); }, !cfg.repeatable);
        }
        if (thin.prepare(scene, quality)) {
            std::vector<render::ThinFeature> packed;
            const auto stream = thin.upload(scene, quality, packed);
            widths = buffer(wgpu::BufferUsage::Vertex, stream.size_bytes(), stream.data(), "Thin edges");
            const auto split = thin.splitIndices(scene);
            if (!split.empty())
                splitIndices = buffer(wgpu::BufferUsage::Index, split.size() * sizeof(std::uint32_t), split.data(), "Thin edges");
        }
        const auto maps = render::bindMaterials(scene);
        if (quality.lobes)
            (void)render::bindLobeMaps(scene); // Appends the direction fallback before the upload.
        const auto directPose = detail::fitsSkinOutput(quality.skinning, limits.minStorageBufferOffsetAlignment,
                                                       limits.maxStorageBufferBindingSize);
        const auto views = uploadScene(scene, maps, {}, directPose ? quality.skinning->vertices() * sizeof(render::Vertex) : 0);
        if (quality.materialMaps)
            enableMaps(maps, views);
        // HUD sources are the initial scene textures, unaffected by map overlays.
        shaderDirectory = cfg.shaderDirectory;
        sceneViews = views;
        bound = maps;
        mapsEnabled = quality.materialMaps;
        bent = quality.computeBend;
        modes.reserve(scene.textures.size());
        formats.reserve(scene.textures.size());
        for (size_t i = 0; i < scene.textures.size(); ++i) {
            const auto fmt = uploadedFormat(i);
            formats.push_back(fmt);
            modes.push_back(detail::hudMode(fmt));
        }
        if (quality.computeBend) {
            const auto pose = skin.bindPose();
            bends.create(gpu, queue, shader(cfg.shaderDirectory, "bend"), pose, pose.size(), 1);
        }
        if (quality.skinning) {
            if (quality.skinning->vertices()) // A setup that takes actors later may start empty.
                (void)skin.bindPose();
            const auto stride = quality.skinning->weightStride();
            const auto* kernel = stride == 32 ? "skin-four" : stride == 48 ? "skin-pairs" : "skin";
            skins.create(gpu, queue, shader(cfg.shaderDirectory, kernel), *quality.skinning, scene,
                         (quality.temporalScale != TemporalScale::off || (quality.photometric && quality.upscale.has_value())),
                         directPose ? vertices : wgpu::Buffer{});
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
        lightLayout = skyLayout(11, uniform(0, BOTH), storage(1, BOTH), sampler(2));
        lit = quality.photometric;
        wholeAir = detail::wholeAir(quality.openSky, quality.weather);
        if (quality.photometric && !atmosphere.view)
            noReflection = image({1, 1, 1}, HDR, wgpu::TextureUsage::TextureBinding, "Empty image");
        if (quality.screenReflections) {
            if (!quality.reflectionPlanes.empty() && quality.reflectionTechnique == ReflectionTechnique::automatic)
                mirrorFrame = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
            surfaceFrame = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
            temporalMirror = mirrorFrame && (quality.temporalScale != TemporalScale::off || (quality.photometric && quality.upscale.has_value()));
            const auto* four = temporalMirror ? "reflect-trace-4-history" : "reflect-trace-4";
            const auto* resolve = camera.samples == 4 ? "reflect-history-4" : "reflect-history";
            const auto* class4 = temporalMirror ? "reflect-classify-4-history" : "reflect-classify-4";
            reflect.create(gpu, shader(cfg.shaderDirectory, "reflect-first"), shader(cfg.shaderDirectory, "reflect-reduce"),
                           shader(cfg.shaderDirectory, ((quality.weather ? "weather-" : "") + std::string(camera.samples == 4 ? four : "reflect-trace")).c_str()),
                           shader(cfg.shaderDirectory, camera.samples == 4 ? class4 : "reflect-classify"),
                           shader(cfg.shaderDirectory, "reflect-reset"),
                           camera.samples, temporalMirror ? shader(cfg.shaderDirectory, resolve) : wgpu::ShaderModule{},
                           mirrorFrame);
        }
        if (quality.photometric) {
            // The light points of a view follow the probes in this buffer.
            diffuseDraws = quality.diffuseDraws;
            const auto viewBytes = detail::pointLayout(cfg.width, cfg.height).bytes();
            const auto scratch = quality.diffuseGrid ? detail::probeSnapshotBytes(fieldCount * fieldLevels) : 0;
            if (diffuseEnd(diffuseDraws) + std::max(viewBytes, scratch) >
                std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize))
                diffuseDraws = std::min(diffuseDraws, Quality{}.diffuseDraws);
            localData = buffer(wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc,
                               quality.diffuseGrid ? triangleBegin + detail::DiffuseReservation{}.bytes() : render::lights::MAX_BYTES,
                               nullptr, "Lights and bounce light");
            if (quality.diffuseGrid)
                prepareDiffusePrograms();
            auxiliaryProbes = quality.diffuseGrid;
            auxiliaryOcclusion = quality.ambientOcclusion;
            auxiliaryContacts = quality.contactShadows;
            if (quality.diffuseGrid || quality.ambientOcclusion)
                for (const auto samples : {camera.samples, !quality.upscale && spareCamera ? spareCamera->samples : camera.samples})
                    if (!lightPoints.ready(samples))
                        lightPoints.add(shared(), webgpu::OutputPass::SLOTS, samples, quality.diffuseGrid, quality.ambientOcclusion);
            if (quality.contactShadows)
                for (const auto samples : {camera.samples, !quality.upscale && spareCamera ? spareCamera->samples : camera.samples})
                    if (!contacts.ready(samples))
                        contacts.add(gpu, [&](const char* name) { return shader(cfg.shaderDirectory, name); }, samples);
            if (quality.ambientOcclusion || quality.lobes) { // The lobed programs always declare the field.
                noOcclusion = buffer(wgpu::BufferUsage::Storage, 16, nullptr, "No occlusion");
                occlusionLayout = true;
            }
            if (quality.ambientOcclusion) {
                const std::string four = quality.sceneSamples == 4 ? "4" : "";
                const auto part = [&](const std::string& name) {
                    return shader(cfg.shaderDirectory, ("ambient-occlusion-" + name).c_str());
                };
                wgpu::ShaderModule traced;
                std::array<wgpu::ShaderModule, 3> rays; // From light points.
                if (quality.diffuseGrid) {
                    traced = part("traced" + four);
                    rays = {part("point-rays" + four), part("point-smooth"), part("point-filter" + four)};
                }
                occlusion.create(gpu, part("horizon" + four), part("filter" + four), traced, rays, quality.sceneSamples, bool(cloudsOnBounce));
            }
            hasEnvironment = quality.environment != nullptr;
            if (quality.environment && (quality.fogTile || quality.volumes))
                fogSky = detail::environmentMean(*quality.environment);
            std::vector<uint16_t> stacked;
            const auto atlas = detail::environmentUpload(quality, stacked);
            environment = uploadAtlas(atlas.width, atlas.height, atlas.pixels);
            if (quality.outlineSamples)
                makeOutlines(cfg, quality.outlineSamples);
            if (quality.debugDraw)
                makeDebugShapes(cfg);
            if (quality.shadowPages) {
                makePages(cfg, quality);
                const wgpu::SamplerDescriptor depthFilter{.magFilter = wgpu::FilterMode::Linear,
                                                          .minFilter = wgpu::FilterMode::Linear,
                                                          .compare = wgpu::CompareFunction::GreaterEqual};
                pageCompare = gpu.CreateSampler(&depthFilter);
                const wgpu::SamplerDescriptor point{};
                pageNearest = gpu.CreateSampler(&point);
                auto gather = sampler(10);
                gather.sampler.type = wgpu::SamplerBindingType::NonFiltering;
                sceneLayout = sceneSchema(uniform(0, BOTH), storage(1, BOTH), sampler(2), sampled(3),
                                          sampled(4), storage(5, FRAGMENT), sampled(6), storage(7, FRAGMENT),
                                          sampled(8, true, true), sampler(9, true), gather);
            } else {
                sceneLayout = sceneSchema(uniform(0, BOTH), storage(1, BOTH), sampler(2), sampled(3),
                                          sampled(4), storage(5, FRAGMENT), sampled(6));
            }
            if (!atmosphere.view)
                air.create(gpu);
            if (quality.fogTile)
                fog.create(gpu,
                           {shader(cfg.shaderDirectory, quality.shadowPages ? "fog-pages-inject" : "fog-inject"),
                            shader(cfg.shaderDirectory, "fog-temporal"), shader(cfg.shaderDirectory, "fog-integrate"),
                            shader(cfg.shaderDirectory, "fog-sky-vs"),
                            shader(cfg.shaderDirectory, "fog-sky-ps")},
                           sceneLayout, quality.shadowPages != 0, quality.sceneSamples, quality.fogTile,
                           quality.fogSlices);
            if (quality.volumes)
                volumes.create(gpu, [&](const char* name) { return shader(cfg.shaderDirectory, name); }, quality.shadowPages != 0,
                               quality.sceneSamples, quality.volumes);
            if (quality.openSky) {
                const auto* local = quality.probeEnvironment;
                openSky = webgpu::part(webgpu::makeOpenSky, "Quality::openSky", "engine_stage_open_sky");
                openSky->create(gpu, [this, directory = cfg.shaderDirectory](const char* name) { return shader(directory, name); }, sceneLayout,
                               spareCamera ? std::initializer_list<unsigned>{camera.samples, spareCamera->samples} : std::initializer_list<unsigned>{camera.samples},
                               local ? materials::ibl::tileSize(local->width, local->height) : detail::skyTile,
                               local ? std::span<const std::uint16_t>(local->rgba16f) : std::span<const std::uint16_t>{}, quality.reversedDepth);
            }
            if (quality.weather) {
                if (!quality.shadowPages)
                    makeCasters(cfg);
                if (quality.environment)
                    skyAround = detail::environmentLobes(*quality.environment);
                falling = webgpu::part(webgpu::makeWeather, "Quality::weather", "engine_stage_weather");
                falling->create(gpu, [&](const char* name) { return shader(cfg.shaderDirectory, name); }, quality.shadowPages != 0, sceneLayout, quality.sceneSamples);
            }
            if (quality.sky)
                sky.create(gpu, shader(cfg.shaderDirectory, "sky-vs"), shader(cfg.shaderDirectory, "sky-ps"), sceneLayout,
                           quality.sceneSamples, *quality.sky);
        } else {
            sceneLayout = layout({uniform(0, BOTH), storage(1, BOTH), sampler(2), sampled(3), sampled(4)});
        }
        bindScene();
        const wgpu::SamplerDescriptor sampling{.magFilter = wgpu::FilterMode::Linear,
                                               .minFilter = wgpu::FilterMode::Linear};
        clamp = gpu.CreateSampler(&sampling);
        const auto load = [&](std::string name, bool cameraPixel = false) {
            if (quality.photometric && name.ends_with("-ps"))
                name.insert(0, quality.atmosphere ? "atmosphere-" : "physical-");
            return cameraPixel ? scenePixel(quality, std::move(name)) : shader(shaderDirectory, name.c_str());
        };
        constexpr std::array outputs{HDR, HDR};
        lightStates = pipelines({pipelineLayout({lightLayout, materialLayout}), load("light-vs"),
                                 load("light-ps"), outputs, "vsLight", "psLight"});
        const auto shaders = pipelineLayout({sceneLayout, materialLayout});
        // Ambient occlusion has its own camera programs. The stock ones stay as they are.
        const std::string scenePass = std::string(quality.indirectSurfaces ? "indirect-" : "") +
                                  (quality.ambientOcclusion ? "occlusion-" : "") +
                                      (quality.shadowPages ? std::string(detail::pageProgram(quality)) + "-ps"
                                                           : "scene-ps");
        // load adds the physical prefix only for fragment programs.
        const auto vertex = bakedLight                      ? "baked-scene-vs"
                            : quality.differentialMotion    ? "physical-motion-scene-vs"
                            : quality.directionalRefinement ? "pages-scene-vs"
                                                            : "scene-vs";
        const auto vs = load(vertex);
        const auto ps = load(quality.differentialMotion ? "motion-scene-ps" : scenePass, true);
        Program program{shaders, vs, ps, outputs, "vsScene", "psScene"};
        program.bakedLight = bakedLight;
        program.samples = camera.samples;
        reverse = quality.reversedDepth;
        onlyCounted = quality.fixedMaterials;
        program.reversed = reverse;
        // The program borrows its parts, so each version keeps its own.
        // The draws of the scene say which programs the first frame can need. The others compile afterwards.
        // A triangle with its corners in one point shows nothing. A stage holds such draws for later
        // models. A scene with no other draws says nothing about what will come, so every program counts.
        const auto shows = [&](const render::Draw& draw) {
            const auto corner = [&](unsigned i) { return scene.vertices[scene.indices[draw.firstIndex + i]].position; };
            return draw.indexCount != 3 || corner(0) != corner(1) || corner(0) != corner(2);
        };
        const bool known = std::ranges::any_of(scene.draws, shows);
        // Reflections also draw blended surfaces with the opaque program. See `capture` in the frame.
        // A host shader has a program of its own for the materials that keep their lobes.
        const auto used = [&](int shader, bool blend, bool captured = false, bool lobed = false) {
            Counted sides{!known, !known};
            const bool apart = shader >= 0 && size_t(shader) < lobedHosts.size() && lobedHosts[size_t(shader)];
            for (const auto& draw : scene.draws)
                if (const auto& m = scene.materials[draw.material]; shows(draw) && std::max(m.shader, -1) == shader && (m.blend == blend || captured) &&
                                                                    (!apart || m.lobes.active() == lobed))
                    sides[m.doubleSided] = true;
            return sides;
        };
        // A program with the same shaders waits for this one, so that the browser compiles them once.
        const auto lead = [](const Sides& sides, Counted counted) { return &sides[counted[0] ? 0 : 1]; };
        // Without `counted` there is no whole program. See Versions::ready.
        const auto versions = [&](const Program& of, std::optional<Counted> counted, const Prepared* after = nullptr) {
            return Versions([this, counted, after, layout = of.layout, vertex = of.vertex, pixel = of.fragment, samples = of.samples,
                             reversed = of.reversed, afterDepth = of.afterDepth, baked = of.bakedLight](unsigned parts, Versions::Drawn drawn) {
                static constexpr std::array colours{HDR, HDR};
                Program version{layout, vertex, pixel, colours, "vsScene", "psScene"};
                version.samples = samples;
                version.reversed = reversed;
                version.afterDepth = afterDepth;
                version.bakedLight = baked;
                if (parts != detail::PART_ALL)
                    version.parts = parts;
                else if (counted) // Asked for by the constructor alone, so `after` is alive.
                    return pipelines(version, false, *counted, after);
                return spare(version, drawn);
            }, cfg.repeatable, counted.has_value());
        };
        const auto prepare = [&](auto create) {
            create(camera);
            if (spareCamera) {
                if (lazyRaster) deferRasterPrograms(&spareCamera->deferred);
                create(*spareCamera);
                deferRasterPrograms(nullptr);
            }
        };
        prepare([&](Camera& view) {
            auto opaque = program;
            opaque.samples = view.samples;
            if (quality.photometric)
                view.solids = view.lean.emplace(versions(opaque, used(-1, false, quality.screenReflections))).whole();
            else
                view.solids = pipelines(opaque);
        });
        // A discard anywhere in the camera program makes a tile-based GPU shade hidden surfaces too.
        // It also keeps a desktop GPU from testing depth before the program. The depth of these surfaces
        // goes first, so that only the front one is shaded. Measured on Apple and NVIDIA GPUs.
        // Elsewhere the second pass over the triangles may cost more than it saves.
        wgpu::AdapterInfo info;
        gpu.GetAdapterInfo(&info);
        const std::string_view vendor(info.vendor);
        tiled = vendor == "apple";
        measured = tiled || vendor == "nvidia";
        repeatable = cfg.repeatable;
        wgpu::ShaderModule depthPixel;
        // Light points need the depth first on every GPU. So does the reflection pass, which draws only
        // the surfaces that can reflect behind it. So do clusters, which may come with a later model, and
        // the test for hidden objects.
        if (quality.photometric && !quality.differentialMotion &&
            (measured || quality.diffuseGrid || quality.ambientOcclusion || quality.contactShadows || quality.screenReflections || clusterStore || hiding.ready())) {
            // The inline WGSL uses a prefix of Constants. The biased version
            // also reads spare[0].x after the five vectors following cutaways.
            static_assert(offsetof(detail::Constants, eyeTime) == 256 && offsetof(detail::Constants, cutaways) == 768 &&
                          sizeof(detail::Constants::cutaways) == 128 && offsetof(detail::Constants, spare) == 976);
            depthPixel = shaderModule("depth-first", depthShaders::opaque);
            const auto holesPixel = shaderModule("depth-first cut-outs", depthShaders::cutouts<false>.data());
            if (quality.upscale)
                upscaleDepthSource(holesPixel);
            prepare([&](Camera& view) {
                Program first{shaders, vs, depthPixel, outputs, "vsScene", "psDepth"};
                first.bakedLight = bakedLight;
                first.samples = view.samples;
                first.reversed = reverse;
                first.depthFirst = true;
                view.depth = pipelines(first);
                Program holed{shaders, vs, holesPixel, outputs, "vsScene", "psDepth"};
                holed.bakedLight = first.bakedLight;
                holed.samples = first.samples;
                holed.reversed = first.reversed;
                holed.depthFirst = true;
                // With 4x samples the tint at an edge depends on coverage. Those draw once.
                if (view.samples == 1)
                    view.holes = pipelines(holed);
                auto after = program;
                after.samples = view.samples;
                after.afterDepth = true;
                const auto counted = used(-1, false);
                view.front.emplace(versions(after, counted, lead(view.solids, counted)));
            });
        }
        if (widths) {
            const auto shaderModule = load(bakedLight                   ? "baked-physical-thin-vs"
                                          : quality.differentialMotion ? "physical-thin-motion-vs"
                                          : quality.directionalRefinement ? "physical-thin-pages-vs"
                                                                          : "physical-thin-vs");
            Program features{shaders, shaderModule, ps, outputs, "vsScene", "psScene"};
            features.thin = true;
            features.bakedLight = bakedLight;
            features.reversed = reverse;
            prepare([&](Camera& view) {
                features.samples = view.samples;
                features.splitCoverage = view.samples == 1 && (quality.temporalScale != TemporalScale::off || quality.upscale.has_value());
                view.support = pipelines(features);
            });
        }
        if (quality.layerInspection) {
            auto count = program;
            count.countLayers = true;
            layers = pipelines(count);
        }
        if (quality.jointFiltering) {
            setUpscalePrewarm(false);
            const auto shaderModule = load("joint-ps", true);
            Program joint{shaders, vs, shaderModule, outputs, "vsScene", "psScene"};
            joint.samples = camera.samples;
            joint.reversed = reverse;
            integrated = pipelines(joint);
            setUpscalePrewarm(true);
        }
        if (quality.sampleCutouts) {
            setUpscalePrewarm(false);
            const auto coverage = load("coverage-" + scenePass, true);
            Program cutouts{shaders, vs, coverage, outputs, "vsScene", "psScene"};
            cutouts.samples = camera.samples;
            cutouts.reversed = reverse;
            masked = pipelines(cutouts);
            if (quality.layerInspection) {
                cutouts.countLayers = true;
                maskedLayers = pipelines(cutouts);
            }
            setUpscalePrewarm(true);
        }
        program.emitterPass = quality.photometric;
        if (quality.separateCoverage) {
            program.invalidateMotion = true;
            program.mask = 0xau;
            alternate = pipelines(program, true);
            program.mask = 0x5u;
        }
        prepare([&](Camera& view) {
            auto transparent = program;
            transparent.samples = view.samples;
            const auto counted = used(-1, true);
            view.blends = pipelines(transparent, true, counted);
            if (quality.photometric && !quality.separateCoverage) {
                transparent.invalidateMotion = true;
                view.emitters = pipelines(transparent, true, counted, lead(view.blends, counted));
            }
        });
        if (!quality.hostPictures.empty())
            pictures.create(gpu, queue, quality.hostPictures);
        for (const auto& name : quality.shaders) {
            const auto host = [&](const std::string& pass) {
                return shader(cfg.shaderDirectory, detail::materialProgram(name, pass.c_str()).c_str());
            };
            auto& set = hosts.emplace_back();
            // A host shader staged with VERTEX moves vertices in every pass that draws it.
            const bool moves = detail::movesVertices(cfg.shaderDirectory, name);
            const bool terrain = name == terrainLayersShader;
            if (terrain) {
                terrainLayers.create(gpu, queue, compressionSupport());
                terrainHost = int(hosts.size() - 1);
            }
            const auto layered = [&](const wgpu::BindGroupLayout& first) {
                return terrain    ? pipelineLayout({first, materialLayout, terrainLayers.layout})
                       : pictures ? pipelineLayout({first, materialLayout, pictures.layout})
                                  : pipelineLayout({first, materialLayout});
            };
            const auto moved = [&](const char* pass, const char* stock) {
                return moves ? shader(cfg.shaderDirectory, detail::materialVertexProgram(name, pass).c_str())
                             : shader(cfg.shaderDirectory, stock);
            };
            set.light = pipelines({layered(lightLayout), moved("light", "light-vs"),
                                   host("light"), outputs, "vsLight", "psLight"});
            // The terrain layer program has no occlusion variant: layered ground is drawn
            // without darkening, and still occludes through its depth.
            const auto pass = std::string(quality.ambientOcclusion && !terrain ? "occlusion-" : "") +
                              (quality.shadowPages ? detail::pageProgram(quality) : "scene");
            const auto surface = scenePixel(quality, detail::materialProgram(name, pass.c_str()));
            const auto movedScene = [&] {
                const auto program = (bakedLight ? "baked-" : "") + detail::materialVertexProgram(name, "scene");
                return shader(cfg.shaderDirectory, program.c_str(), true);
            };
            Program colour{terrain || pictures ? layered(sceneLayout) : shaders, moves ? movedScene() : vs, surface, outputs,
                           "vsScene", "psScene"};
            colour.bakedLight = bakedLight;
            colour.reversed = reverse;
            hostVertices.push_back(colour.vertex);
            prepare([&](Camera& view) {
                auto& states = view.surfaces.emplace_back();
                auto material = colour;
                material.samples = view.samples;
                const int index = int(view.surfaces.size()) - 1;
                states.opaque = states.lean.emplace(versions(material, used(index, false, quality.screenReflections))).whole();
                if (depthPixel && !terrain && detail::neverDiscards(cfg.shaderDirectory, name)) {
                    // The same vertex program as the shading, with an invariant position, so that both reach
                    // the same depth.
                    Program first{shaders, colour.vertex, depthPixel, outputs, "vsScene", "psDepth"};
                    first.bakedLight = bakedLight;
                    first.samples = view.samples;
                    first.reversed = reverse;
                    first.depthFirst = true;
                    states.depth = asleep(first);
                    auto after = material;
                    after.afterDepth = true;
                    states.front.emplace(versions(after, std::nullopt));
                }
                material.emitterPass = true; // Host shaders are always photometric.
                states.blended = pipelines(material, true, used(index, true));
            });
            if (quality.layerInspection) {
                auto count = colour;
                count.samples = camera.samples;
                count.countLayers = true;
                set.layers = pipelines(count);
            }
            if (quality.shadowPages || quality.weather) {
                const auto pageVs = moved("page", "page-vs");
                const auto pagePs = host("page");
                const auto bound = pictures && !terrain ? layered(pageBindings) : pageLayout;
                Program depth{bound, pageVs, pagePs, {}, "vsPage", "psPage"};
                depth.reversed = true;
                set.caster = pipelines(depth);
            }
            if (quality.outlineSamples) {
                const auto pageVs = moved("page", "page-vs"), pagePs = host("page");
                const auto bound = pictures && !terrain ? layered(pageBindings) : pageLayout;
                set.outlined = pipelines(outlineProgram(bound, pageVs, pagePs, quality.outlineSamples));
            }
        }
        if (quality.lobes)
            createLobes(quality, vs, outputs, used);
        if (quality.lobes || !seeing.empty())
            prepare([&](Camera& view) { createCopy(view, quality.lobes && quality.screenReflections); });
        if (quality.outputPass) // Before the resolve pipelines, which take its state layout.
            mapping.create(gpu, shader(cfg.shaderDirectory, "output-meter"), shader(cfg.shaderDirectory, "output-adapt"),
                           shader(cfg.shaderDirectory, "output-vs"), shader(cfg.shaderDirectory, quality.openSky ? "open-sky-output-ps" : "output-ps"));
        if (quality.bloomPyramid)
            mapping.createBloom(shared());
        if (quality.focusBlur)
            focus.create(gpu, [&](const char* name) { return shader(cfg.shaderDirectory, name); }, webgpu::OutputPass::SLOTS);
        constexpr std::array targets{OUTPUT, HDR};
        const auto resolve = load("resolve-vs");
        profile = {quality.temporalScale, quality.temporalHistory, quality.screenReflections};
        reconstruction = quality.temporalScale != TemporalScale::off || (quality.photometric && quality.upscale.has_value());
        if (reconstruction)
            for (auto& field : noDetail)
                field = buffer(wgpu::BufferUsage::Storage, 16, nullptr, "Temporal history");
        prepare([&](Camera& view) {
            const auto colorInput = [&](unsigned binding) {
                auto entry = sampled(binding);
                if (view.samples > 1) {
                    entry.texture.multisampled = true;
                    entry.texture.sampleType = wgpu::TextureSampleType::UnfilterableFloat;
                }
                return entry;
            };
            // Both programmable paths use the direct window and the primary raster profile.
            // Register their render pipelines with the normal background compiler.
            if (quality.field.enabled()) {
                makeField(cfg, quality.field);
                view.postLayout = layout({uniform(0, FRAGMENT), colorInput(1), colorInput(2), sampled(3),
                                          sampler(4), storage(5, FRAGMENT), storage(6, FRAGMENT)});
                const auto pixel =
                    shader(shaderDirectory, view.samples == 4 ? "field-resolve4-ps" : "field-resolve-ps");
                view.post = pipeline({pipelineLayout({view.postLayout}), resolve, pixel, targets, "vsResolve",
                                      "psResolve", true});
                return;
            }
            if (quality.resolve) {
                makeCustom(*quality.resolve,
                           {uniform(0, FRAGMENT), colorInput(1), colorInput(2), sampled(3), sampler(4)});
                const auto pixel =
                    shader(shaderDirectory, view.samples == 4 ? "custom-resolve4-ps" : "custom-resolve-ps");
                extension.post = pipeline({pipelineLayout({extension.layout}), resolve, pixel, targets,
                                           "vsResolve", "psResolve", true});
            }
            if (reconstruction) {
                auto next = storage(7, FRAGMENT);
                next.buffer.type = wgpu::BufferBindingType::Storage;
                view.postLayout = skyLayout(5, uniform(0, FRAGMENT), colorInput(1), colorInput(2), sampled(3),
                                            sampler(4), storage(6, FRAGMENT), next);
            } else {
                view.postLayout = skyLayout(5, uniform(0, FRAGMENT), colorInput(1), colorInput(2), sampled(3),
                                            sampler(4));
            }
            if (widths && reconstruction) {
                const auto foreground = [&](bool linear) {
                    const auto name = std::string(linear ? "thin-linear-" : "thin-") + std::to_string(view.samples);
                    const std::array color{linear ? HDR : OUTPUT};
                    return pipeline({pipelineLayout({view.postLayout}), resolve, load(name), color,
                                     "vsResolve", "psThin", true});
                };
                view.composite = foreground(false);
                if (quality.outputPass)
                    view.compositeLinear = foreground(true);
            }
            const auto post = [&](bool linear) {
                std::string name = reconstruction ? "temporal-" : "";
                if (linear)
                    name += "linear-";
                name += view.samples == 4 ? "resolve4-ps" : "resolve-ps";
                return quality.openSky && (reconstruction || !linear) ? shader(shaderDirectory, ("open-sky-" + name).c_str()) : load(name);
            };
            view.post = pipeline({pipelineLayout({view.postLayout}), resolve, post(false), targets,
                                  "vsResolve", "psResolve", true});
            if (quality.outputPass) {
                static constexpr std::array linearTargets{HDR, HDR};
                view.postLinear = pipeline({pipelineLayout({view.postLayout, mapping.viewStateLayout()}), resolve,
                                            post(true), linearTargets, "vsResolve", "psResolve", true});
                static constexpr std::array keptTargets{wgpu::TextureFormat::Undefined, HDR};
                if (!atmosphere.view && !field.program.enabled())
                    view.postKept = pipeline({pipelineLayout({view.postLayout, mapping.viewStateLayout()}), resolve,
                                              post(true), keptTargets, "vsResolve", "psResolve", true});
            }
        });
        resize(cfg.width, cfg.height);
    }

    // Decide SDR or HDR for the canvas. The browser's dynamic-range query guards it.
    void evaluate() {
        const bool high = request.hdr != Hdr::off && EM_ASM_INT({
            return typeof matchMedia == 'function' && matchMedia('(dynamic-range: high)').matches ? 1 : 0;
        });
        auto next = po::state(request, {.hdr = high, .reason = "The browser reports a standard dynamic range display"},
                              state, mapping.ready(),
                              {"rgba16float extended sRGB (1 = system SDR white)", "bgra8unorm sRGB"});
        if (next.hdr != hdrSurface) {
            if (next.hdr) {
                mapping.enableHdr();
                if (overlay)
                    overlay->pass.enableHdr();
            }
            encodeSurface(next.hdr);
        }
        hdrActive = next.hdr;
        state = std::move(next);
    }

    // Every group that reads the frame and instance buffers. Made again when an edit
    // replaces the instance buffer.
    // A photometric scene group. With ambient occlusion it also reads one field.
    wgpu::BindGroup shadingGroup(const Sun& map, const wgpu::Buffer& field,
                                  const wgpu::TextureView& copy = {}, const wgpu::TextureView& reflected = {},
                                  const wgpu::Buffer& constants = {}, const wgpu::TextureView& velocity = {}) const {
        const auto& cameraFrame = constants ? constants : frame;
        if (pageTable) {
            const wgpu::TextureViewDescriptor array{.dimension = wgpu::TextureViewDimension::e2DArray};
            return sceneGroup(sceneLayout, field, copy, reflected, velocity, bind(0, cameraFrame), bind(1, instances),
                              bind(2, wrap), bind(3, map.normals.view), bind(4, map.flux.view), bind(5, localData),
                              bind(6, skyLit ? openSky->atlas() : environment.view), bind(7, pageTable),
                              bind(8, pageDepth.texture.CreateView(&array)), bind(9, pageCompare),
                              bind(10, pageNearest));
        }
        return sceneGroup(sceneLayout, field, copy, reflected, velocity, bind(0, cameraFrame), bind(1, instances),
                          bind(2, wrap), bind(3, map.normals.view), bind(4, map.flux.view), bind(5, localData),
                          bind(6, skyLit ? openSky->atlas() : environment.view));
    }
    void bindScene() {
        ++sceneGeneration;
        light = skyGroup(lightLayout, 11, bind(0, frame), bind(1, instances), bind(2, wrap));
        if (!lit) {
            sun.shading = group(sceneLayout, {bind(0, frame), bind(1, instances), bind(2, wrap),
                                              bind(3, sun.normals.view), bind(4, sun.flux.view)});
        } else {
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
        }
        pageGroups.clear();
        for (unsigned i = 0; i < pageLayers.size(); ++i) {
            auto range = bind(0, pageMatrices);
            range.offset = sizeof(detail::PageFrame) * i;
            range.size = sizeof(detail::PageFrame);
            pageGroups.push_back(group(pageBindings, {range, bind(1, instances), bind(2, wrap)}));
        }
    }

    // Scene materials with the feeds of `items` shown on theirs. Empty without feeds.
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
    std::uint64_t importSerial = 0;
    bool incompleteEdit = false;

    void checkEdits() const {
        historySubmission.check("WebGPU rejected a view update. Recreate the pipeline and restore the scene");
        field.submission.check("Unconfirmed WebGPU field update. Recreate the pipeline and restore the field");
        if (incompleteEdit)
            throw std::runtime_error("Incomplete WebGPU scene bindings. Recreate the pipeline before drawing");
        editSubmission.check("WebGPU rejected a scene update. Recreate the pipeline from the current scene");
    }

    SceneStorage edit(const render::SceneEdit& change) {
        checkEdits();
        checkMaps();
        if (mapsEnabled || bent)
            throw std::logic_error("Scene edits need Quality::computeBend = false and Quality::materialMaps = false");
        (void)detail::SkinUpload{scene};
        skins.follows(scene);
        const auto maps = render::boundMaterials(scene);
        if (lobeLayout)
            (void)render::boundLobeMaps(scene); // Refuse a wrong map before anything changes.
        if (lazyRaster && rasterCandidate.checked) retryRaster();
        SceneStorage outcome{};
        editSubmission.observe(gpu, [&] { outcome = replaceScene(change, maps); });
        return outcome;
    }

    SceneStorage replaceScene(const render::SceneEdit& change, const std::vector<render::MaterialMaps>& maps) {
        // Reserve host tables before replacing any native allocation. A synchronous
        // refusal in ScenePass still leaves the last published set available.
        bound.reserve(maps.size());
        modes.reserve(scene.textures.size());
        formats.reserve(scene.textures.size());
        const auto result = ScenePass::edit(scene, change, bound, maps, sceneViews);
        incompleteEdit = true;
        if (!change.levelsOnly) {
            skin.rebind();
            skins.edited();
        }
        if (clusterStore)
            askClusters();
        askCulling();
        bound = maps;
        modes.resize(scene.textures.size());
        formats.resize(scene.textures.size());
        for (const auto id : change.textures) {
            const auto fmt = uploadedFormat(id);
            formats[id] = fmt;
            modes[id] = detail::hudMode(fmt);
        }
        if (result.instances)
            bindScene();
        if (overlay && !change.textures.empty())
            overlay->pass.forget();
        bindLobes(!change.textures.empty());
        if (!display.monitor.empty())
            display.monitor = monitorMaterials(display.items);
        incompleteEdit = false;
        return {result.uploaded, reserved(), result.retiring, skins.reserved(), result.grew};
    }

    void createOverlay() {
        auto next = std::make_unique<Overlay>();
        next->pass.create(gpu, queue, shader(shaderDirectory, "hud-vs"), shader(shaderDirectory, "hud-ps"));
        overlay = std::move(next);
    }

    unsigned pageSide = 0;
    Image pageDepth, pageStill; // pageStill holds the depth of what stands still, with Quality::movingShadows.
    void allocatePages(unsigned count, unsigned side, bool keepStill) {
        const auto usage = keepStill ? ATTACH | wgpu::TextureUsage::CopySrc | wgpu::TextureUsage::CopyDst : ATTACH;
        pageDepth = image({side, side, count}, DEPTH, usage, "Shadow pages");
        pageSide = side;
        if (keepStill)
            pageStill = image({side, side, count}, DEPTH, usage, "Shadow pages that stand still");
        pageLayers.clear();
        for (unsigned i = 0; i < count; ++i) {
            const wgpu::TextureViewDescriptor layer{
                .dimension = wgpu::TextureViewDimension::e2D, .baseArrayLayer = i, .arrayLayerCount = 1};
            pageLayers.push_back(pageDepth.texture.CreateView(&layer));
        }
    }
    void resizePages(unsigned side) {
        const auto old = pageDepth, oldStill = pageStill;
        allocatePages(unsigned(pageLayers.size()), side, oldStill.texture != nullptr);
        bindScene();
        old.texture.Destroy(); // After every frame already submitted.
        if (oldStill.texture)
            oldStill.texture.Destroy();
    }
    wgpu::PipelineLayout pageLayout;
    void bindPages() {
        if (pageLayout)
            return;
        pageBindings = layout({uniform(0, BOTH), storage(1, BOTH), sampler(2)});
        pageLayout = pipelineLayout({pageBindings, materialLayout});
    }
    // The programs that draw a shape as a shadow page sees it, into the image of the outlines.
    Program outlineProgram(const wgpu::PipelineLayout& layout, const wgpu::ShaderModule& vs, const wgpu::ShaderModule& ps,
                           unsigned samples) const {
        Program program{layout, vs, ps, {}, "vsPage", "psPage"};
        program.reversed = program.marks = true;
        program.samples = samples;
        return program;
    }
    void makeOutlines(const Config& cfg, unsigned samples) {
        bindPages();
        outlines.create(gpu, samples);
        const auto vs = shader(cfg.shaderDirectory, "page-vs"), ps = shader(cfg.shaderDirectory, "page-ps");
        outlined = pipelines(outlineProgram(pageLayout, vs, ps, samples));
        const auto cover = shader(cfg.shaderDirectory, "outline-vs");
        const auto screen = [&](const char* name, const char* entry, const wgpu::BindGroupLayout& inputs,
                                wgpu::TextureFormat format, bool blend, bool begin = true) {
            return pipeline({pipelineLayout({inputs}), cover, shader(cfg.shaderDirectory, name), {&format, 1}, "vsOutline",
                             entry, true}, blend, false, false, begin, nullptr, begin);
        };
        using Pass = webgpu::OutlinePass;
        outlines.programs = {
            screen(samples == 4 ? "outline-find4-ps" : "outline-find-ps", "psFind", outlines.findLayout, Pass::SHAPES, false),
            screen("outline-spread-ps", "psSpread", outlines.spreadLayout, Pass::DISTANCES, false),
            screen("outline-show-ps", "psShow", outlines.showLayout, OUTPUT, true),
            screen("outline-show-ps", "psShow", outlines.showLayout, HDR, true, false)};
    }
    void makeDebugShapes(const Config& cfg) {
        debugShapes.create(gpu);
        const auto vs = shader(cfg.shaderDirectory, "debug-draw-vs"), ps = shader(cfg.shaderDirectory, "debug-draw-ps");
        const auto program = [&](wgpu::TextureFormat format, bool begin) {
            return pipeline({pipelineLayout({debugShapes.layout}), vs, ps, {&format, 1}, "vsDebug", "psDebug", true}, true, true,
                            false, begin, nullptr, begin);
        };
        debugShapes.programs = {program(OUTPUT, true), program(HDR, false)};
    }
    void makePages(const Config& cfg, const Quality& quality) {
        const auto count = quality.shadowPages;
        const auto side = quality.pageSize;
        allocatePages(count, side, quality.movingShadows);
        pageTable = buffer(wgpu::BufferUsage::Storage, render::shadows::MAX_BYTES, nullptr, "Shadow page table");
        pageMatrices = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::PageFrame) * count, nullptr, "Shadow page table");
        transforms.resize(count);
        makeCasters(cfg);
    }
    // The programs that draw the depth of what casts, for shadow pages and for the map of what keeps rain away.
    void makeCasters(const Config& cfg) {
        bindPages();
        const auto vs = shader(cfg.shaderDirectory, "page-vs"), ps = shader(cfg.shaderDirectory, "page-ps");
        Program program{pageLayout, vs, ps, {}, "vsPage", "psPage"};
        program.reversed = true;
        casters = pipelines(program);
        const wgpu::ShaderModule none;
        Program whole{pageLayout, vs, none, {}, "vsPage"};
        whole.reversed = true;
        solidCasters = pipelines(whole);
    }

    // The depth of `ids` with the triangles of `ranges`, seen through the constants of a shadow page.
    void drawDepth(const wgpu::RenderPassEncoder& pass, const Packet& packet, std::span<const unsigned> ids, int lobes, std::span<const render::Draw> ranges) {
        detail::splitShaders(ids, scene, !hosts.empty(), lobes, [&](auto run, int shader) {
            bindPictures(pass, shader);
            if (shader >= 0)
                draw(pass, run, hosts[size_t(shader)].caster, nullptr, nullptr, false, ranges);
            else
                detail::drawOpaque(
                    run, packet.instances, casters, std::optional<Sides>{},
                    [&](auto some, const Sides& states) { draw(pass, some, states, nullptr, nullptr, false, ranges); }, nullptr, &solidCasters);
        });
    }

    void updatePages(const wgpu::CommandEncoder& encoder, const Packet& packet, const passes::pages::Batch& pages,
                     float packed, float time, int lobes, unsigned view) {
        queue.WriteBuffer(pageTable, 0, packet.shadowWords.data(), packet.shadowWords.size_bytes());
        if (pages.empty())
            return;
        // Submit all page constants together. Only the changed slices are cleared.
        pages.constants<detail::PageFrame>(packed, time, [&](size_t i, unsigned, const detail::PageFrame& frameData) {
            transforms[i] = frameData;
        });
        queue.WriteBuffer(pageMatrices, 0, transforms.data(), packet.changes.size() * sizeof(detail::PageFrame));
        const auto extent = pageSide;
        const bool picking = packet.store && packet.picked.active();
        const auto render = [&](size_t change, const render::shadows::Update& page,
                                std::span<const unsigned> casting, bool clear) {
            if (picking)
                collected.now.enter(packet.picked, clusters::Lists::page(change, !clear), scene.draws.size(), clusters::Current::Rounds::first);
            const wgpu::RenderPassDepthStencilAttachment z{.view = pageLayers.at(page.slot),
                                                           .depthLoadOp = clear ? wgpu::LoadOp::Clear : wgpu::LoadOp::Load,
                                                           .depthStoreOp = wgpu::StoreOp::Store,
                                                           .depthClearValue = 0};
            const wgpu::RenderPassDescriptor desc{.label = "Shadow page", .depthStencilAttachment = &z};
            auto pass = beginPass(encoder, desc);
            const auto side = float(extent);
            pass.SetViewport(0, 0, side, side, 0, 1);
            pass.SetBindGroup(0, pageGroups[change]);
            drawDepth(pass, packet, casting, lobes, page.ranges);
            pass.End();
        };
        const auto copy = [&](const auto& batch) {
            batch.copies([&](unsigned slot, bool save) {
                const auto layer = [&](const Image& image) {
                    return wgpu::TexelCopyTextureInfo{.texture = image.texture, .origin = {0, 0, slot}};
                };
                const auto from = layer(save ? pageDepth : pageStill), to = layer(save ? pageStill : pageDepth);
                const wgpu::Extent3D size{extent, extent, 1};
                encoder.CopyTextureToTexture(&from, &to, &size);
            });
        };
        pages.turns(picking ? &packet.picked : nullptr, [&](unsigned turn) { picks.pick(encoder, view, turn, clusterWalk); },
                    [&](const auto& batch) { batch.record(render, copy); });
        collected.now.leave();
    }

    DeviceLimits largest() const noexcept {
        return {limits.maxBufferSize, std::min(limits.maxBufferSize, limits.maxStorageBufferBindingSize), limits.maxTextureDimension2D};
    }

    // 128 MiB, as on Direct3D 12, also where the page asked for larger buffers.
    std::uint64_t historyLimit() const {
        return std::min({limits.maxStorageBufferBindingSize, limits.maxBufferSize, std::uint64_t(1) << 27});
    }

    TemporalBuffers makeHistory(wgpu::Extent3D extent, std::uint64_t bytesPerBuffer) const {
        TemporalBuffers result;
        if (bytesPerBuffer) {
            for (auto& field : result.fields)
                field = buffer(wgpu::BufferUsage::Storage, std::size_t(bytesPerBuffer), nullptr, "Temporal history");
            result.bytes = 2 * bytesPerBuffer;
            result.supersampled = bytesPerBuffer > std::uint64_t(extent.width) * extent.height * 8;
        }
        return result;
    }

    // Bytes of one buffer of the pair. Zero when the profile keeps none or none fits.
    std::uint64_t detailBytes(unsigned w, unsigned h, std::uint64_t available) const {
        return profile.temporalScale == TemporalScale::off
                   ? 0
                   : detail::temporalBytes(profile.temporalHistory, w, h, historyLimit(), available);
    }

    // The window makes its history on its first draw. A game that shows only render targets has none.
    bool windowDetail() {
        auto& window = camera.window;
        if (!reconstruction || field.program.enabled() || window.temporal.bytes)
            return window.temporal.bytes != 0;
        if (!upscales.empty() && upscales[0].policy.missesHistory())
            return false; // The policy of this view asks for it, within the budgets of upscaling.
        const auto history = detailBytes(size.width, size.height, passes::temporal::windowBudget);
        if (!history)
            return false;
        window.temporal = makeHistory(size, history);
        bindResolve(camera, window);
        if (spareCamera && !lazyRaster) {
            spareCamera->window.temporal = window.temporal;
            bindResolve(*spareCamera, spareCamera->window);
        }
        return true;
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

    // A new history is not accepted just because Create returned handles. The old picture stays usable until the
    // answer to the scope of restoreStock arrives.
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
            if (images.reflect.result) {
                reflect.history(images.reflect, images.history[0].view, images.history[1].view, false);
                if (images.colour) { images.colour->travel = {}; images.colour->glassSeen = {}; }
            }
        }
        if (pending.temporal.bytes)
            images.temporal = std::move(pending.temporal);
        images.resolve = std::move(pending.resolve);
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
            auto candidate = images;
            if (pending.missingHistory)
                candidate.history = pending.history;
            if (pending.temporal.bytes)
                candidate.temporal = pending.temporal;
            bindResolve(camera, candidate);
            pending.resolve = std::move(candidate.resolve);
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
        images.resolve = {};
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
            view.part = webgpu::makeUpscale();
            view.part->create(gpu, [this](const char* name) { return shader(shaderDirectory / "upscaling", name); },
                              upscaleTier, OUTPUT, photometric, shaderDirectory / "upscaling", upscalePrograms);
            upscalePrograms = view.part->sharedPrograms();
        }
    }

    using ScenePass::hasUpscaleCameras;

    passes::temporal::UpscaleHost::Answer prepareUpscaleCamera() {
        using Answer = passes::temporal::UpscaleHost::Answer;
        std::string error;
        const auto status = prepareUpscaleCameras(shaderDirectory / "upscaling", error);
        if (status == UpscaleCameraStatus::pending) return {Answer::State::preparing};
        if (status == UpscaleCameraStatus::failed) return {Answer::State::refused, UpscaleReason::evaluationFailed, std::move(error)};
        if (atmosphere.view && !sky.ready() && !atmosphereSky.ready()) {
            try {
                const auto dir = shaderDirectory / "upscaling";
                atmosphereSky.createAtmosphere(gpu, shader(dir, "upscale-camera-atmosphere-sky-vs"),
                                               shader(dir, "upscale-camera-atmosphere-sky-ps"), sceneLayout);
            } catch (const std::exception& e) {
                return {Answer::State::refused, UpscaleReason::programMissing, e.what()};
            }
        }
        return {};
    }
    void retryUpscaleCamera() { retryUpscaleCameras(); }

    // Replace what `next` keeps differently. The images and pictures of every view stay.
    void configureViews(const ViewProfile& next) {
        checkEdits();
        checkMaps();
        if (lazyRaster) retryRaster();
        std::vector<RenderTarget> shapes;
        for (const auto& item : display.items)
            shapes.push_back(item.shape);
        const auto old = std::exchange(profile, next);
        std::vector<ViewBudget> budgets;
        try {
            budgets = shareBudget(shapes);
        } catch (...) {
            profile = old;
            throw;
        }
        const auto replace = [&](Camera& view, ViewImages& images, wgpu::Extent3D extent, const TemporalBuffers& history,
                                 bool mirror, std::uint64_t extra) {
            const auto reflections = std::exchange(images.reflect, {});
            images.temporal = history;
            completeView(view, extent, images, mirror, extra);
            reflections.destroy();
        };
        const auto window = camera.window.temporal;
        replace(camera, camera.window, size, {}, true, UINT64_MAX);
        if (spareCamera && spareCamera->window.hdr.texture)
            replace(*spareCamera, spareCamera->window, size, {}, true, UINT64_MAX);
        window.destroy();
        for (std::size_t i = 0; i < display.items.size(); ++i) {
            auto& item = display.items[i];
            const wgpu::Extent3D extent{item.shape.width, item.shape.height, 1};
            const auto detail = item.scene.temporal;
            replace(camera, item.scene, extent, makeHistory(extent, budgets[i].history), budgets[i].mirror, budgets[i].extra);
            detail.destroy();
        }
    }

    void resize(unsigned w, unsigned h) {
        checkEdits();
        checkMaps();
        if (!w || !h)
            throw std::invalid_argument("Invalid pipeline extent");
        fog.validateExtent(w, h);
        // Render targets keep their own size, images and history.
        if (!configure(w, h, camera.samples))
            return;
        discardRasterCandidate();
        if (!upscales.empty()) {
            discardStock(upscales[0]);
            if (upscales[0].part) upscales[0].part->release();
        }
        camera.window.temporal.destroy();
        camera.window.reflect.destroy();
        const auto old = std::exchange(camera.window, {});
        camera.window = viewImages(camera, size, depth, {});
        old.retire(gpu);
        const auto& images = camera.window;
        for (unsigned i = 0; i < 2; ++i) {
            if (field.program.enabled()) {
                // Frame history and simulation steps have independent parity. Resize never resets state.
                for (unsigned j = 0; j < field.buffers(); ++j) {
                    const auto input = bind(5, field.inputs), state = bind(6, field.states[j]);
                    auto& target = field.resolve[i][j];
                    target.group = group(camera.postLayout, {bind(0, field.uniforms), bind(1, images.hdr.view),
                                         bind(2, images.motion.view), bind(3, images.history[1 - i].view),
                                         bind(4, clamp), input, state});
                    target.buffers = {reinterpret_cast<std::uintptr_t>(input.buffer.Get()),
                                      reinterpret_cast<std::uintptr_t>(state.buffer.Get())};
                }
            } else if (extension.uniforms) {
                auto& entries = extension.resources;
                entries[1] = bind(1, images.hdr.view);
                entries[2] = bind(2, images.motion.view);
                entries[3] = bind(3, images.history[1 - i].view);
                const wgpu::BindGroupDescriptor desc{
                    .layout = extension.layout, .entryCount = entries.size(), .entries = entries.data()};
                extension.groups[i] = gpu.CreateBindGroup(&desc);
            }
        }
        if (spareCamera && !lazyRaster) {
            // Only one profile records at a time. Switching profiles always cuts history.
            const auto spare = std::exchange(spareCamera->window, {});
            spareCamera->window = viewImages(*spareCamera, size,
                                             image(size, DEPTH, ATTACH, "Camera depth", 1, spareCamera->samples),
                                             camera.window.temporal);
            spare.retire(gpu);
            gpu.retire(spare.depth.texture);
        }
    }

    // Actual held payload, including partially built candidates. Views may also
    // contain scene-colour copies and reflection images at the same sample count.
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
        if (images.colour) {
            bytes += images.colour->bytes();
            for (const auto& limit : images.colour->limits) if (limit) bytes += limit.GetSize();
        }
        const auto& r = images.reflect;
        for (const auto& image : {r.pyramid, r.depthRange, r.result, r.radiance.texture,
                                 r.motion.texture, r.mirror.pyramid, r.mirror.depthRange,
                                 r.history[0], r.history[1]}) texture(image, 8);
        texture(r.depth.texture, 4);
        for (const auto& buffer : {r.tiles, r.args}) if (buffer) bytes += buffer.GetSize();
        return bytes;
    }
    std::uint64_t rasterCandidateBytes() const {
        auto bytes = rasterImageBytes(rasterCandidate.images);
        for (const auto& target : rasterCandidate.targets.items) {
            bytes += rasterImageBytes(target.scene);
            if (rasterCandidate.replaceTargets && target.texture)
                bytes += std::uint64_t(target.shape.width) * target.shape.height * 4;
        }
        if (rasterCandidate.ownsOverlay && rasterCandidate.overlay) bytes += rasterCandidate.overlay->pass.bytes();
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
        if (rasterCandidate.ownsOverlay && rasterCandidate.overlay) rasterCandidate.overlay->pass.retire();
        rasterCandidate = {};
    }
    void retryRaster() {
        discardRasterCandidate();
        farthest.retryAddition();
    }
    // Render targets change their samples together with the window here, so their requests count as well.
    void askRaster(const Pipeline& owner) {
        auto edits = owner.direct.upscale->edits;
        for (const auto& view : owner.views) edits += view->history.upscale->edits;
        if (sampleSwitch.ask({{owner.width, owner.height}, edits, owner.targetTries, owner.viewSet})) retryRaster();
    }
    bool prepareRasterPrograms(Camera& next) {
        bool ready = prepareRasterAuxiliary(next.samples);
        if (const auto error = farthest.additionFault(); !error.empty()) {
            sampleSwitch.refuse(UpscaleReason::evaluationFailed, "The graphics driver refused the requested raster profile's depth kernel: " + error);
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
    bool switchRaster() {
        if (lazyRaster && spareCamera)
            return prepareRasterTargets(spareCamera->samples);
        // The absent-option path retains both image sets and switches synchronously.
        if (spareSun)
            std::swap(sun, *spareSun);
        if (spareCamera) {
            std::swap(camera, *spareCamera);
            depth = camera.window.depth;
        }
        camera.window.write = 0;
        return true;
    }

    // Whether each pair of lobe maps in the scene fits one texture.
    bool lobesPack() const {
        const auto source = [&](int id) { return id < 0 ? nullptr : &scene.textures.at(size_t(id)); };
        return std::ranges::all_of(scene.materials, [&](const auto& m) {
            const auto& l = m.lobes;
            return !l.active() || (detail::packable(source(l.sheenColourMap), source(l.sheenRoughnessMap)) &&
                                   detail::packable(source(l.specularColourMap), source(l.specularMap)));
        });
    }
    // Select once per scene edit. Never resample a colour or alpha channel to save a binding.
    void bindLobes(bool images = true) {
        if (!lobeLayout)
            return;
        const auto maps = render::boundLobeMaps(scene);
        std::vector<std::optional<LobeMapIds>> wanted(maps.size());
        for (size_t m = 0; m < maps.size(); ++m)
            if (const auto& l = scene.materials[m].lobes; l.active())
                wanted[m] = l.maps();
        // Without another image or another binding the groups stay. New plain materials share one.
        if (!images && boundLobes.size() <= wanted.size() &&
            std::equal(boundLobes.begin(), boundLobes.end(), wanted.begin()) &&
            std::none_of(wanted.begin() + std::ptrdiff_t(boundLobes.size()), wanted.end(), [](const auto& w) { return w.has_value(); })) {
            for (auto m = boundLobes.size(); m < wanted.size(); ++m)
                materials[m].lobes = plainLobes;
            boundLobes = std::move(wanted);
            return;
        }
        const auto source = [&](int id) { return id < 0 ? nullptr : &scene.textures.at(size_t(id)); };
        // Only the packed programs have room for the coat maps. A scene that needs the independent
        // ones, or a material whose two coat maps cannot share a texture, draws the coat evenly.
        const auto coatMapped = [](const render::MaterialLobes& l) {
            return l.coatMap >= 0 || l.coatRoughnessMap >= 0 || l.coatNormalMap >= 0;
        };
        coatMapsLimited = false;
        const bool pack = lobesPack();
        if (pack != packedLobes) {
            for (size_t i = 0; i < otherLobes.size(); ++i) {
                std::swap(camera.surfaces[size_t(lobeProgram) + i], otherLobes[i]);
                std::swap(hosts[size_t(lobeProgram) + i].layers, otherLobeLayers[i]);
            }
            packedLobes = pack;
        }
        // Reuse a packed upload while both input views survive. An edit that replaces a
        // source view refreshes only the pairs reading it. Drop pairs no material uses.
        std::map<std::pair<int, int>, PackedPair> next, nextCoats;
        const auto pair = [&](int colour, int scalar, unsigned white) -> wgpu::TextureView {
            if (colour < 0 && scalar < 0)
                return sceneViews.at(white);
            const auto key = std::pair{colour, scalar};
            auto [entry, added] = next.try_emplace(key);
            if (added) {
                const auto rgb = colour < 0 ? wgpu::TextureView{} : sceneViews.at(size_t(colour));
                const auto alpha = scalar < 0 ? wgpu::TextureView{} : sceneViews.at(size_t(scalar));
                auto old = packedPairs.find(key);
                if (old != packedPairs.end() && old->second.rgb.Get() == rgb.Get() && old->second.alpha.Get() == alpha.Get())
                    entry->second = old->second;
                else
                    entry->second = {rgb, alpha, uploadMap(detail::packLobePair(source(colour), source(scalar)))};
            }
            return entry->second.map;
        };
        // Null when a material's two maps cannot share a texture.
        const auto coatPair = [&](const render::MaterialLobes& l) -> wgpu::TextureView {
            const int strength = l.coatMap, roughness = l.coatRoughnessMap;
            if (strength < 0 || roughness < 0 || strength == roughness)
                return sceneViews.at(size_t(strength < 0 ? roughness : strength));
            if (!detail::coatPackable(source(strength), source(roughness)))
                return {};
            const auto a = sceneViews.at(size_t(strength)), b = sceneViews.at(size_t(roughness));
            auto [entry, added] = nextCoats.try_emplace({strength, roughness});
            if (added) {
                const auto old = coatPairs.find({strength, roughness});
                if (old != coatPairs.end() && old->second.rgb.Get() == a.Get() && old->second.alpha.Get() == b.Get())
                    entry->second = old->second;
                else
                    entry->second = {a, b, uploadMap(detail::packCoatPair(*source(strength), *source(roughness)))};
            }
            return entry->second.map;
        };
        // A host may give a plain material its first lobe between two edits. It draws from the next
        // frame, with neutral maps until the scene is edited.
        const auto none = render::plainLobeMaps(scene);
        const auto neutral = [&](size_t i) { return sceneViews.at(none[i]); };
        plainLobes = pack ? group(lobeLayout, {bind(0, neutral(0)), bind(1, neutral(1)), bind(2, neutral(3)),
                                               bind(3, neutral(5)), bind(4, neutral(6)), bind(5, neutral(8))})
                          : group(independentLayout, {bind(0, neutral(0)), bind(1, neutral(1)), bind(2, neutral(2)),
                                                      bind(3, neutral(3)), bind(4, neutral(4)), bind(5, neutral(5))});
        for (size_t m = 0; m < materials.size(); ++m) {
            materials[m].lobes = plainLobes;
            const auto& l = scene.materials[m].lobes;
            if (!l.active())
                continue;
            const auto& ids = maps[m];
            for (size_t i = 0; i < ids.size(); ++i)
                if (ids[i] >= sceneViews.size() || !sceneViews[ids[i]])
                    throw std::invalid_argument("Material '" + scene.materials[m].name + "': MaterialLobes::" +
                                                (i == 0 && l.scatterMap >= 0 ? "scatterMap"
                                                                             : render::MaterialLobes::mapNames[i]) +
                                                " needs a 2D texture");
            if (pack) {
                const auto sheen = pair(l.sheenColourMap, l.sheenRoughnessMap, ids[1]);
                const auto specular = pair(l.specularColourMap, l.specularMap, ids[5]);
                const auto coat = l.coatMap < 0 && l.coatRoughnessMap < 0 ? neutral(6) : coatPair(l);
                coatMapsLimited = coatMapsLimited || !coat;
                materials[m].lobes = group(lobeLayout, {bind(0, sceneViews[ids[0]]), bind(1, sheen),
                                                        bind(2, sceneViews[ids[3]]), bind(3, specular),
                                                        bind(4, coat ? coat : neutral(6)),
                                                        bind(5, coat ? sceneViews[ids[8]] : neutral(8))});
            } else {
                coatMapsLimited = coatMapsLimited || coatMapped(l);
                materials[m].lobes =
                    group(independentLayout, {bind(0, sceneViews[ids[0]]), bind(1, sceneViews[ids[1]]),
                                              bind(2, sceneViews[ids[2]]), bind(3, sceneViews[ids[3]]),
                                              bind(4, sceneViews[ids[4]]), bind(5, sceneViews[ids[5]])});
            }
        }
        packedPairs = std::move(next);
        coatPairs = std::move(nextCoats);
        boundLobes = std::move(wanted);
    }

    template <class Used>
    void createLobes(const Quality& quality, const wgpu::ShaderModule& vs, std::span<const wgpu::TextureFormat> outputs, Used&& used) {
        // Reserve both paths up front. Both bind six maps. Count the copy in group 0 too: with shadow pages these are 16, all
        // that a browser gives a stage. So a camera program has no room for another texture. tools/sky-bindings.test.mjs counts.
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
        const std::string pass = quality.shadowPages ? detail::pageProgram(quality) : "scene";
        // A program without the parts that a frame does not use, for surfaces whose depth went first. The
        // browser compiles it when a frame asks for it. The whole program draws until then.
        const auto behindDepth = [&](const Program& of, bool shades) {
            return Versions([this, shades, layout = of.layout, vertex = of.vertex, pixel = of.fragment,
                             samples = of.samples, reversed = of.reversed, baked = of.bakedLight](unsigned parts, Versions::Drawn drawn) {
                static constexpr std::array two{HDR, HDR};
                const std::span<const wgpu::TextureFormat> colours =
                    shades ? std::span<const wgpu::TextureFormat>(two) : webgpu::ScatterPass::TARGETS;
                Program version{layout, vertex, pixel, colours, "vsScene", "psScene"};
                version.samples = samples;
                version.reversed = reversed;
                version.bakedLight = baked;
                version.afterDepth = shades;
                if (parts != detail::PART_ALL)
                    version.parts = parts;
                return spare(version, drawn);
            }, repeatable, false);
        };
        // Its sun map and shadow page programs thin out the shadow of a transmissive surface.
        lobeProgram = int(hosts.size());
        auto& set = hosts.emplace_back();
        set.light = pipelines({pipelineLayout({lightLayout, materialLayout}), shader(shaderDirectory, "light-vs"),
                               shader(shaderDirectory, "lobes-light-ps"), outputs, "vsLight", "psLight"});
        if (quality.shadowPages || quality.weather) {
            Program depth{pageLayout, shader(shaderDirectory, "page-vs"), shader(shaderDirectory, "lobes-page-ps"), {},
                          "vsPage", "psPage"};
            depth.reversed = true;
            set.caster = pipelines(depth);
        }
        const auto make = [&](const wgpu::BindGroupLayout& maps, const std::string& prefix, const wgpu::ShaderModule& vertex,
                              Camera::Surface& states, std::optional<Sides>& inspection, Counted solid = {true, true}, Counted blended = {true, true}) {
            const auto shaders = pipelineLayout({sceneLayout, materialLayout, maps});
            const auto surface = scenePixel(quality, prefix + pass + "-ps");
            Program material{shaders, vertex, surface, outputs, "vsScene", "psScene"};
            material.bakedLight = bakedLight;
            material.reversed = reverse;
            material.samples = camera.samples;
            states.opaque = pipelines(material, false, solid);
            if (quality.layerInspection) {
                auto count = material;
                count.countLayers = true;
                inspection = pipelines(count);
            }
            // The stock depth programs serve lobed surfaces too: same vertices, same alpha test. Those of a host
            // shader have the depth program of that shader.
            states.front.emplace(behindDepth(material, true));
            material.emitterPass = true;
            states.blended = pipelines(material, true, blended);
        };
        otherLobes.resize(1 + quality.shaders.size());
        otherLobeLayers.resize(otherLobes.size());
        const bool pack = lobesPack();
        setUpscalePrewarm(pack);
        make(lobeLayout, "lobes-packed-", vs, camera.surfaces.emplace_back(), set.layers);
        setUpscalePrewarm(!pack);
        make(independentLayout, "lobes-", vs, otherLobes[0], otherLobeLayers[0]);
        setUpscalePrewarm(true);
        for (size_t i = 0; i < quality.shaders.size(); ++i) {
            auto& own = hosts.emplace_back(); // The sun map and the shadow pages use the programs without lobes.
            auto& states = camera.surfaces.emplace_back();
            if (i >= lobedHosts.size() || !lobedHosts[i])
                continue;
            // The first frame waits for what the scene draws with the maps that it has. The rest compiles later.
            const auto stem = "material-" + quality.shaders[i];
            const Counted solid = used(int(i), false, quality.screenReflections, true), blended = used(int(i), true, false, true), later{};
            const bool pack = lobesPack();
            make(lobeLayout, stem + "-lobes-packed-", hostVertices[i], states, own.layers, pack ? solid : later, pack ? blended : later);
            make(independentLayout, stem + "-lobes-", hostVertices[i], otherLobes[i + 1], otherLobeLayers[i + 1], pack ? later : solid, pack ? later : blended);
        }
        if (quality.scatterBlur) {
            const auto shaders = pipelineLayout({sceneLayout, materialLayout, lobeLayout});
            const auto surface = scenePixel(quality, "lobes-packed-scatter-" + pass + "-ps");
            Program apart{shaders, vs, surface, webgpu::ScatterPass::TARGETS, "vsScene", "psScene"};
            apart.bakedLight = bakedLight;
            apart.reversed = reverse;
            apart.samples = camera.samples;
            scattering = pipelines(apart);
            scatteringFront.emplace(behindDepth(apart, false));
            scatter.create(gpu, [&](const char* name) { return shader(shaderDirectory, name); }, camera.samples);
        }
        bindLobes();
    }
    // The copy of the solid scene, for glass and for host shaders that look behind their surface.
    void createCopy(Camera& view, bool pairs) {
        const auto input = [&](unsigned binding, bool depth = false) {
            auto entry = sampled(binding);
            if (view.samples > 1 || depth)
                entry.texture.sampleType = wgpu::TextureSampleType::UnfilterableFloat;
            entry.texture.multisampled = view.samples > 1;
            return entry;
        };
        const auto screen = [&](const wgpu::BindGroupLayout& bindings, const char* name, const char* entry,
                                std::span<const wgpu::TextureFormat> colours) {
            Program made{pipelineLayout({bindings}), shader(shaderDirectory, "lobes-mip-vs"), shader(shaderDirectory, name),
                         colours, "vsMip", entry};
            made.fullscreen = true;
            return pipeline(made);
        };
        constexpr std::array one{HDR}, near{VELOCITY};
        constexpr std::array two{HDR, HDR};
        const bool four = view.samples > 1;
        if (!mipLayout) {
            mipLayout = layout({sampled(1), uniform(2, FRAGMENT)});
            mipState = screen(mipLayout, "lobes-mip-ps", "psMip", one);
        }
        view.copyLayout = layout({uniform(0, FRAGMENT), input(1), input(3)});
        view.copy = screen(view.copyLayout, four ? "lobes-copy-ms-ps" : "lobes-copy-ps", "psCopy", one);
        if (pairs)
            view.pair = screen(view.copyLayout, four ? "lobes-pair-ms-ps" : "lobes-pair-ps", "psCopyMotion", two);
        if (seeing.empty())
            return;
        view.distanceLayout = layout({uniform(0, FRAGMENT), input(1, true)});
        view.distance = screen(view.distanceLayout, four ? "behind-depth-ms-ps" : "behind-depth-ps", "psBehind", near);
    }
    std::shared_ptr<SceneColour> sceneColour(const Camera& view, wgpu::Extent3D extent, const Image& hdr, const Image& motion,
                                             const Image& sceneDepth) const {
        auto c = std::make_shared<SceneColour>();
        c->width = extent.width;
        c->height = extent.height;
        const unsigned levels = std::bit_width(std::max(extent.width, extent.height));
        c->image = image(extent, HDR, ATTACH, "Picture behind glass", levels);
        for (unsigned i = 0; i < levels; ++i) {
            const wgpu::TextureViewDescriptor one{.baseMipLevel = i, .mipLevelCount = 1};
            c->levels.push_back(c->image.texture.CreateView(&one));
        }
        c->steps.resize(levels);
        c->steps[0] = group(view.copyLayout, {bind(0, frame), bind(1, hdr.view), bind(3, motion.view)});
        if (view.distanceLayout) {
            c->distance = image(extent, VELOCITY, ATTACH, "Distance of the solid scene");
            c->measured = group(view.distanceLayout, {bind(0, frame), bind(1, sceneDepth.view)});
        }
        const rhi::Extent allocation{extent.width, extent.height};
        tx::Pyramid(allocation, allocation, levels).record([&](tx::Level level) {
            const auto i = level.index;
            if (!i)
                return;
            const std::array<std::uint32_t, 4> data{level.last, 0, 0, 0};
            c->limits.push_back(buffer(wgpu::BufferUsage::Uniform, sizeof(data), data.data(), "Picture behind glass"));
            c->steps[i] = group(mipLayout, {bind(1, c->levels[i - 1]), bind(2, c->limits.back())});
        });
        return c;
    }

    ViewImages viewImages(const Camera& view, wgpu::Extent3D extent, const Image& sceneDepth,
                          const TemporalBuffers& history, bool allowMirror = true,
                          std::uint64_t extra = UINT64_MAX) const {
        ViewImages v;
        fillViewImages(view, extent, sceneDepth, history, v, allowMirror, extra);
        return v;
    }

    // Keep every completed allocation in the candidate so a later refusal or
    // exception can retire it and account for its bytes without losing handles.
    void fillViewImages(const Camera& view, wgpu::Extent3D extent, const Image& sceneDepth,
                        const TemporalBuffers& history, ViewImages& v, bool allowMirror,
                        std::uint64_t extra) const {
        v.temporal = history;
        v.hdr = image(extent, HDR, ATTACH, "Camera light", 1, view.samples);
        v.motion = image(extent, HDR, ATTACH, "Camera motion", 1, view.samples);
        v.depth = sceneDepth;
        // Only cross into JavaScript when building a replacement set.
        const auto shape = [](const Image& image) -> mx::Attachment {
            return {{image.texture.GetWidth(), image.texture.GetHeight()}, image.texture.GetSampleCount()};
        };
        mx::checkAttachments({extent.width, extent.height}, view.samples, shape(v.depth), shape(v.hdr), shape(v.motion));
        if (view.copyLayout)
            v.colour = sceneColour(view, extent, v.hdr, v.motion, v.depth);
        for (auto& buffer : v.history)
            buffer = image(extent, HDR, ATTACH, "Picture history");
        for (auto& own : v.frames)
            own = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
        completeView(view, extent, v, allowMirror, extra);
    }

    void bindResolve(const Camera& view, ViewImages& v) const {
        if (field.program.enabled() || !v.history[0].texture)
            return;
        const auto& detail = v.temporal.bytes ? v.temporal.fields : noDetail;
        for (unsigned i = 0; i < 2; ++i) {
            const auto groupFor = [&](const auto&... extra) {
                return skyGroup(view.postLayout, 5, bind(0, v.frames[i]), bind(1, v.hdr.view), bind(2, v.motion.view),
                                bind(3, v.history[1 - i].view), bind(4, clamp), extra...);
            };
            v.resolve[i] = reconstruction ? groupFor(bind(6, detail[1 - i]), bind(7, detail[i])) : groupFor();
        }
    }

    // Bytes to combine the mirror with the front surface in one image, or zero to keep two passes.
    // The front surface starts on an even row to keep derivatives in the same 2x2 groups. The
    // mirror stays at the origin for the camera's light lists.
    std::uint64_t mirrorGrowth(wgpu::Extent3D extent, unsigned samples, std::uint64_t extra) const {
        const auto size = detail::mirrorExtent(extent.width, extent.height);
        const unsigned row = size.y + (size.y & 1);
        const auto combined = std::uint64_t(extent.width) * (extent.height + row);
        const auto growth = (combined - std::uint64_t(size.x) * size.y) * 20 * samples;
        const auto bytes = detail::mirrorBytes(extent.width, extent.height, samples, temporalMirror);
        return extent.height + row <= limits.maxTextureDimension2D && growth <= extra && bytes + growth <= (128ull << 20)
                   ? growth
                   : 0;
    }

    // What the view profile adds to a view's images.
    void completeView(const Camera& view, wgpu::Extent3D extent, ViewImages& v, bool allowMirror,
                      std::uint64_t extra) const {
        bindResolve(view, v);
        if (reflect.ready() && profile.screenReflections) {
            Image radiance, motion;
            const auto size = detail::mirrorExtent(extent.width, extent.height);
            wgpu::Extent3D scaled{size.x, size.y, 1};
            unsigned frontRow = 0;
            std::uint64_t extraBytes = 0;
            if (mirrorFrame && allowMirror && detail::canMirror(extent.width, extent.height, view.samples, temporalMirror)) {
                extraBytes = mirrorGrowth(extent, view.samples, extra);
                if (extraBytes) {
                    frontRow = size.y + (size.y & 1);
                    scaled = {extent.width, extent.height + frontRow, 1};
                }
                radiance = image(scaled, HDR, ATTACH, "Mirror light", 1, view.samples);
                motion = image(scaled, HDR, ATTACH, "Mirror motion", 1, view.samples);
            }
            const std::array<Image, 2> history{
                v.history[0].texture ? v.history[0] : noReflection,
                v.history[1].texture ? v.history[1] : noReflection};
            v.reflect = reflect.images(v.hdr.view, v.motion.view, history, extent.width, extent.height,
                                       radiance.view, view.samples == 1, motion.view, frontRow != 0);
            if (radiance.texture) {
                v.reflect.frontRow = frontRow;
                v.reflect.extraBytes = extraBytes;
                v.reflect.radiance = std::move(radiance);
                v.reflect.motion = std::move(motion);
                v.reflect.depth = image(scaled, DEPTH, ATTACH, "Mirror depth", 1, view.samples);
            }
            // Prepare both camera draws with the resident scene. A larger fog or
            // occlusion field or an instance-buffer replacement invalidates the cache.
            const auto& result = v.reflect.reflected;
            const auto velocity = view.samples == 1 ? v.reflect.motion.view : wgpu::TextureView{};
            v.reflect.samples[0][2] = {sceneGeneration, noOcclusion,
                                        shadingGroup(sun, noOcclusion, {}, result, {}, velocity)};
            if (v.colour) {
                v.reflect.samples[1][2] = {sceneGeneration, noOcclusion,
                                           shadingGroup(sun, noOcclusion, v.colour->image.view, result)};
                if (v.history[0].texture)
                    for (unsigned i = 0; i < 2; ++i)
                        v.colour->travel[i][2] = {sceneGeneration, noOcclusion,
                                                  shadingGroup(sun, noOcclusion, v.colour->image.view, v.history[i].view)};
            }
        }
    }

    // What a render target holds without the blur of scattered light.
    std::uint64_t targetImages(std::size_t index, bool upscale = true) const {
        const auto& item = display.items[index];
        const auto mirror = item.scene.reflect.radiance.texture
                                ? detail::mirrorBytes(item.shape.width, item.shape.height, camera.samples, temporalMirror) : 0;
        auto bytes = passes::temporal::targetBytes(item.shape, camera.samples, profile.screenReflections) + item.scene.temporal.bytes +
                     item.scene.reflect.extraBytes + mirror;
        if (!upscales.empty() && !item.scene.history[0].texture)
            bytes -= std::uint64_t(item.shape.width) * item.shape.height * 16;
        if (upscale && index + 1 < upscales.size() && upscales[index + 1].part)
            bytes += upscales[index + 1].part->status().bytes;
        return bytes;
    }
    // The blur of a render target counts against what all of them may hold. Without room it draws the edge.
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

    // What the shared budget grants each target. Throws when the images alone exceed it.
    struct ViewBudget {
        std::uint64_t history = 0, extra = 0;
        bool mirror = false;
    };
    std::vector<ViewBudget> shareBudget(std::span<const RenderTarget> list, unsigned samples = 0) const {
        if (!samples) samples = camera.samples;
        const bool reflections = reflect.ready() && profile.screenReflections;
        auto available = passes::temporal::targetRoom(list, samples, reflections);
        std::vector<ViewBudget> shares(list.size());
        if (profile.temporalScale != TemporalScale::off) {
            const auto histories = passes::temporal::shareTargets(list, available, profile.temporalHistory, historyLimit());
            for (std::size_t i = 0; i < list.size(); ++i)
                shares[i].history = histories[i];
        }
        // Keep every compact mirror that already fits. Only the remaining budget
        // may be spent on combining the surface and mirror passes.
        if (mirrorFrame && reflections) {
            for (std::size_t i = 0; i < list.size(); ++i) {
                const auto& t = list[i];
                shares[i].mirror =
                    detail::canMirror(t.width, t.height, samples, temporalMirror) &&
                    passes::temporal::take(available, detail::mirrorBytes(t.width, t.height, samples, temporalMirror));
            }
            for (std::size_t i = 0; i < list.size(); ++i) {
                shares[i].extra = available;
                if (shares[i].mirror)
                    available -= mirrorGrowth({list[i].width, list[i].height, 1}, samples, available);
            }
        }
        return shares;
    }

    // Build without replacing any live binding. A profile change borrows the
    // output images so a skipped target keeps exactly its previous picture.
    wgpu::CommandBuffer buildTargets(std::span<const RenderTarget> list, const Camera& view,
                                    const std::vector<ViewBudget>& budgets, DisplayTargets& next,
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
            const auto& share = budgets[next.items.size() - 1];
            auto& images = target.scene;
            images.depth = image(extent, DEPTH, ATTACH, "Camera depth", 1, view.samples);
            images.temporal = makeHistory(extent, share.history);
            fillViewImages(view, extent, images.depth, images.temporal, images, share.mirror, share.extra);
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

    void acceptTargets(DisplayTargets& next, bool replacement) {
        for (unsigned i = 1; i < webgpu::OutputPass::SLOTS; ++i) {
            track.forget(i);
            if (mapping.ready()) mapping.release(i);
            if (focus.ready()) focus.release(i);
            if (occlusion.ready()) occlusion.release(i);
            if (fog.ready()) fog.release(i);
            if (openSky) openSky->release(i);
            if (falling) falling->release(i);
            scatter.release(i);
            lightPoints.release(i);
        }
        std::swap(display, next);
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
    }

    void configureTargets(std::span<const RenderTarget> list) {
        requireFixedMaps();
        wgpu::Limits supported;
        if (gpu.GetLimits(&supported) != wgpu::Status::Success)
            throw std::runtime_error("WebGPU device limits unavailable");
        detail::validateTargets(list, materials.size(), supported.maxTextureDimension2D);
        for (const auto& target : list) fog.validateExtent(target.width, target.height);
        const auto budgets = shareBudget(list, lazyRaster ? 1 : camera.samples);
        if (!list.empty() && bent)
            throw std::logic_error("Display targets require Quality::computeBend = false");
        if (lazyRaster) {
            // The shared caller commits its logical views after this returns.
            // Their requests select the sample count at the next frame gate.
            std::vector<RenderTarget> next(list.begin(), list.end());
            retryRaster();
            targetRequest = std::move(next);
            return;
        }
        if (std::ranges::equal(list, display.items, {}, {}, &DisplayTarget::shape)) return;
        DisplayTargets next;
        if (!list.empty() && !overlay) createOverlay();
        (void)buildTargets(list, camera, budgets, next, false, true);
        if (overlay) {
            std::vector<wgpu::TextureView> feeds;
            for (const auto& target : next.items) feeds.push_back(target.view);
            overlay->pass.setFeeds(feeds);
        }
        acceptTargets(next, true);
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
            std::vector<ViewBudget> budgets;
            try {
                budgets = shareBudget(list, samples);
            } catch (const std::length_error& error) {
                sampleSwitch.refuse(UpscaleReason::memoryBudget, error.what());
                return false;
            }
            candidate.samples = samples;
            candidate.replaceTargets = targetRequest.has_value();
            candidate.checked = std::make_shared<std::atomic<int>>(0);
            gpu.PushErrorScope(wgpu::ErrorFilter::OutOfMemory);
            try {
                if (changingProfile) {
                    candidate.images.depth = image(size, DEPTH, ATTACH, "Camera depth", 1, samples);
                    fillViewImages(nextCamera, size, candidate.images.depth, {}, candidate.images, true, UINT64_MAX);
                }
                candidate.clear = buildTargets(list, nextCamera, budgets, candidate.targets,
                                               !candidate.replaceTargets, false);
                if (candidate.replaceTargets && (overlay || !list.empty())) {
                    candidate.ownsOverlay = !overlay;
                    candidate.overlay = overlay ? std::make_unique<Overlay>(*overlay) : std::make_unique<Overlay>();
                    if (!overlay)
                        candidate.overlay->pass.create(gpu, queue, shader(shaderDirectory, "hud-vs"), shader(shaderDirectory, "hud-ps"));
                    std::vector<wgpu::TextureView> feeds;
                    for (const auto& target : candidate.targets.items) feeds.push_back(target.view);
                    candidate.overlay->pass.setFeeds(feeds);
                }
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
            if (spareSun) std::swap(sun, *spareSun);
            std::swap(camera, *spareCamera);
            depth = camera.window.depth;
            retireRasterImages(spareCamera->window);
        }
        if (candidate.overlay) {
            if (overlay) {
                // setHud is legal while the replacement waits for its scope.
                candidate.overlay->quads = std::move(overlay->quads);
                candidate.overlay->sheet = std::move(overlay->sheet);
                if (candidate.ownsOverlay) {
                    retireUpscaleBytes(overlay->pass.bytes());
                    overlay->pass.retire();
                }
            }
            overlay = std::move(candidate.overlay);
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

    void presentTargets(const Hud& hud, glm::vec4 clear) {
        checkEdits();
        validateLighting({.clear = clear});
        requireFixedMaps();
        if (!overlay)
            createOverlay();
        // A rejected HUD leaves the recorded views ready for another present.
        detail::checkHud(hud.quads(), modes, display.rendered, formats);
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
        const po::Surface picture{reinterpret_cast<std::uintptr_t>(view.Get()), {size.width, size.height},
                                  std::uint32_t(hdrActive ? HDR : OUTPUT), hdrActive};
        clear = picture.clear(clear);
        const wgpu::Color background{clear.r, clear.g, clear.b, clear.a};
        if (picture.hdr)
            overlay->pass.enableHdr();
        overlay->pass.encode(queue, encoder, view, size, hud.quads(), modes, sceneViews,
                             &background, hud.glyphSheet(), hdrActive);
        timed.seal(encoder);
        ScenePass::submit(encoder);
        timed.sent();
        display.recorded = 0;
    }

    // The views share one pair of outline images, which must not shrink and grow as they take turns.
    glm::uvec2 largestView() const {
        glm::uvec2 out(size.width, size.height);
        for (const auto& target : display.items)
            out = glm::max(out, glm::uvec2(target.shape.width, target.shape.height));
        return out;
    }

    // Null selects the window. Rejects before any queue write.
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
    std::set<int> layersMade;   // Of PictureLayer, whose programs were all there in some frame.
    bool record(const Packet& packet, const Lighting& lights, const Effects& effects, int wanted,
                FrameStats::Totals* stats) {
        checkEdits();
        watch.errors();
        if (const auto& stopped = watch.lost(adapterName()))
            throw DeviceLost(*stopped);
        if (packet.upscalePrepared && !packet.upscale.draw)
            return false;
        layer = {};
        if (field.program.enabled())
            field.checkSubmission();
        auto* snapshot = field.copies.available(packet.field.copy.tag);
        const auto fieldPlan = field.program.enabled()
                                   ? field.schedule.prepare(field.program, packet.field,
                                                            fp::Policy::implicitBeforeResolve, field.bindings(),
                                                            field.copies.index(snapshot))
                                   : fp::Plan{};
        const auto resolvePlan = po::resolve(field.program.enabled(), effects.resolve.enabled);
        const bool useCustom = resolvePlan == po::Resolve::custom;
        auto* const target = select(packet);
        const auto poseView = posing.begin(packet.windowFrame, target != nullptr, packet.view.reset, skin);
        passes::pages::Batch pageWork;
        if (pageTable)
            pageWork = {packet.shadowWords, packet.changes, pageSide, pageLayers.size(), bool(pageStill.texture)};
        auto& images = target ? target->scene : camera.window;
        if (!target)
            checkDisplay();
        chosen = packet.ranges;
        const unsigned outputSlot = target ? 1 + packet.target : 0;
        const po::Mapping finishing(effects, outputSlot, hdrActive, falling && packet.weather.drops.count > 0,
                                    focus.ready());
        const po::Overlays overlays(outputSlot, packet.outline.active(), packet.debug.active(),
                                    overlay && !overlay->quads.empty(), effects.lastPass != nullptr);
        const bool automatic = finishing.automatic, pyramid = finishing.pyramid;
        const bool defocused = finishing.defocused, raining = finishing.rain;
        const bool linear = finishing.linear(mapping.ready());
        auto* const upscale = packet.upscalePrepared && outputSlot < upscales.size() ? &upscales[outputSlot] : nullptr;
        auto* const upPart = upscale ? upscale->part.get() : nullptr;
        const auto resolveRoute = passes::temporal::route(packet.upscale.active, upPart != nullptr, upscale && upscale->policy.stockOnly(),
                                                          [] { return false; }, // No vendor program runs in a browser.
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
        wgpu::TextureView linearTarget;
        passes::temporal::ExposureFrame exposure;
        struct PendingReadback {
            webgpu::OutputPass& pass;
            ~PendingReadback() { pass.abandon(); }
        } readback{mapping};
        if (mapping.ready()) {
            // Every frame of the view, so the history scale stays current across paths.
            mapping.poll([&](unsigned at, std::uint32_t generation, const ExposureReading& reading) {
                track.read(at, generation, reading);
            });
            exposed.exposure = exposure.begin(track, outputSlot, lights.exposure, packet.hostCut, automatic);
        }
        const bool opened = openSky && effects.openSky.enabled();
        const passes::view::History last{.drawn = !target || display.rendered[packet.target]};
        auto uniforms = detail::viewConstants(packet, exposed, effects,
            {.shadowResolution = sun.resolution, .firstDraw = skin.firstDraw(), .samples = camera.samples,
             .output = {viewWidth, viewHeight}, .fsr = fsr, .defocused = defocused, .supersampled = images.temporal.supersampled,
             .history = last.color(), .photometric = localData != nullptr,
             .environment = hasEnvironment || opened,
             .strands = localData && lobeProgram >= 0 && detail::anyHair(scene, detail::LobeRoute{lobeProgram, lobedHosts}),
             .alternate = alternate.has_value(), .thin = widths != nullptr, .atmosphere = atmosphere.view != nullptr,
             .pages = pageTable != nullptr, .reversed = reverse});
        checkEdits();
        checkMaps();
        // Reject CPU tail revisions and unsupported packing before acquiring.
        const auto skinning = skins.profile(effects.packedMotion, effects.firstPackedDraw);
        auto* const poseOwner = poseView.owns(skinning.count) ? &skins : nullptr;
        if (skinning.count || packet.bend.count)
            (void)skin.bindPose();
        const auto surfacePlan = passes::view::surfaces(scene, packet.opaque, packet, effects,
                                                        {lobeProgram, lobedHosts, seeing, scatter.ready() && packedLobes},
                                                        [&] { return scatterFits(outputSlot, viewWidth, viewHeight); });
        const auto& [route, inspect, copies, scatterMode] = surfacePlan;
        lastScatter = scatterMode;
        late.begin();
        const bool sees = copies.distance, needColour = copies.first, blurs = scatterMode == ScatterMode::blur;
        const li::Upload lightUpload(packet);
        const li::Bounce bounceWork(packet.diffuseCells, packet.diffuseField, packet.diffuseWide, limits.maxComputeWorkgroupsPerDimension);
        // Decide quality at full capacity so later mesh edits cannot disable light points or shadows.
        const li::Room room{auxiliaryProbes ? packet.pointsBegin() : render::lights::MAX_BYTES, auxiliaryProbes ? diffuseEnd(diffuseDraws) : render::lights::MAX_BYTES,
                            std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize)};
        const auto lightPlan = passes::view::lights(packet, effects, uniforms, room,
            {.points = lightPoints.ready(camera.samples) && camera.depth, .contacts = contacts.ready(camera.samples) && camera.depth,
             .occlusion = occlusion.ready()},
            [&] { return depthHolds(packet.opaque, {packet.instances, uniforms}, route, target != nullptr); });
        const auto& [occlude, pointWork, occluder, touching, pointsBegin, contactBegin] = lightPlan;
        const auto atPoints = pointWork.selected;
        const bool points = pointWork.bytes != 0, contact = touching.any();
        if (const auto bytes = lightPlan.bytes(packet, contact, bounceWork))
            reserveLight(bytes);
        Submission submission(*this);
        passes::weather::Recording weatherRecording(opened ? openSky.get() : nullptr, falling.get());
        if (localData) {
            if (opened) {
                const glm::uvec2 pixels{packet.temporal.width, packet.temporal.height};
                openSky->plan(outputSlot, effects.openSky, packet.camera,
                             passes::sky::inputs(uniforms, exposed, effects, packet.camera, pixels, packet.effectCut, camera.samples));
                uniforms.reserved[0].w = passes::sky::atlasScale(effects, openSky->scale());
            }
            lightUpload.record(pointsBegin, [&](auto words, size_t, rhi::ByteRange output) {
                queue.WriteBuffer(localData, output.offset, words.data(), words.size_bytes());
            });
        }
        const st::Frame streams(skin, packet.instances, draws.size(), vertices.GetSize(), instances.GetSize(),
                                skinning.count || packet.bend.count);
        for (const auto& range : streams.skin)
            queue.WriteBuffer(vertices, range.offset, range.bytes.data(), range.bytes.size());
        const auto contactPlan = contact ? lightPlan.contact(uniforms, packet, effects, reverse) : detail::ContactPlan{};
        lastContact = contact;
        lastContactLamps = contactPlan.count - unsigned(contactPlan.sun);
        detail::OutputFrame finalPass{};
        // The history holds the picture already unless a display effect, the sky, a caller's program or
        // thin draws over it change what is shown.
        const bool thinOverlay = po::foreground(!thin.features.empty(), packet.temporal.scale != TemporalScale::off, fsr);
        const bool kept = !fsr && !spatial && linear && !raining && !defocused && !atmosphere.view &&
                          !field.program.enabled() && !useCustom && !thinOverlay && detail::showsHistory(uniforms);
        if (linear) {
            if (!kept)
                linearTarget = mapping.prepare(outputSlot, viewWidth, viewHeight);
            mapping.read(queue, outputSlot, kept ? images.history[images.write].view : linearTarget, viewWidth, viewHeight,
                         pyramid);
            finalPass = finishing.frame(uniforms, exposure.pre, exposure.scale, packet.hostCut, outputSlot,
                                        {viewWidth, viewHeight}, finishing.hdr ? state.peak / state.paperWhite : 1.f,
                                        1.f, exposure.frames(), kept);
        }
        const bool accumulate = packet.view.sampling == render::Sampling::temporal;
        using Occluder = passes::occlusion::Source;
        if (occluder.source == Occluder::points) {
            uniforms.occlusion = detail::pointOcclusion(occlude.strength, unsigned(pointsBegin / 4),
                                                        packet.temporal.width, packet.temporal.height);
        } else if (occlusion.ready())
            uniforms.occlusion = occlusion.prepare(
                outputSlot, packet.temporal.width, packet.temporal.height, occlude,
                last.cutsOcclusion(packet.effectCut), packet.view.reset,
                detail::occlusionCamera(packet.view.inverseVP, glm::vec3(packet.view.eyeTime)), accumulate, occluder);
        const bool occluding = occluder.source == Occluder::field && occlusion.running();
        const auto imageId = [](const wgpu::Texture& t) { return reinterpret_cast<std::uintptr_t>(t.Get()); };
        const auto cameraInputs = [&] {
            return mx::Inputs{imageId(images.depth.texture), imageId(images.hdr.texture), imageId(images.motion.texture),
                              {imageId(images.history[1 - images.write].texture), imageId(images.history[images.write].texture)},
                              fsr ? imageId(upPart->resultTexture()) : 0};
        };
        // WebGPU texture metadata is immutable. Query it once, then compare
        // live handle identities without crossing into JavaScript again.
        const auto contactCapacity = contact ? localData.GetSize() : 0;
        const auto depthExtent = contact ? rhi::Extent{images.depth.texture.GetWidth(), images.depth.texture.GetHeight()}
                                         : rhi::Extent{};
        const auto contactSamples = contact ? images.depth.texture.GetSampleCount() : 0;
        const auto contactBinding = [&]() -> mx::Binding {
            if (!contact) return {};
            return {imageId(images.depth.texture), reinterpret_cast<std::uintptr_t>(images.depth.view.Get()),
                    depthExtent, contactSamples, reinterpret_cast<std::uintptr_t>(localData.Get()), contactCapacity,
                    contactBegin, uniforms.contact};
        };
        const mx::Camera mixed(
            {.slot = outputSlot, .samples = camera.samples, .raster = {packet.temporal.width, packet.temporal.height},
             .output = {viewWidth, viewHeight}, .reverse = reverse, .points = points,
             .occlusion = occluding, .current = occlusion.current(),
             .upscale = fsr, .spatial = spatial, .linear = linear},
            cameraInputs(), contact ? &contactPlan : nullptr, contactCapacity);
        mx::Recording cameraWork(cameraOrder, mixed, contactBinding());
        const bool reflectionCut = passes::reflection::cut(packet.effectCut, fsr, packet.view.reset);
        const bool preparedTrace = reflect.ready() && profile.screenReflections;
        const auto trace = preparedTrace
            ? passes::reflection::prepare(images.reflect.previous, detail::reflectionStrength(effects),
                                          packet.camera, uniforms.reserved[1].x, {viewWidth, viewHeight},
                                          reflectionCut, packet.mirror)
            : passes::reflection::Trace{};
        const bool reflections = trace.active;
        const bool reflectionHistoryValid = trace.usable;
        if (reflections) {
            if (packet.mirror.index != UINT32_MAX) {
                const auto mirrored = detail::mirrorConstants(uniforms, packet.mirror, images.reflect.previous.source,
                                                               reflectionCut);
                queue.WriteBuffer(mirrorFrame, 0, &mirrored, sizeof(mirrored));
            }
            auto surface = uniforms;
            detail::enableReflections(surface, effects.screenReflections);
            surface.occlusion.y = -1.f;
            queue.WriteBuffer(surfaceFrame, 0, &surface, sizeof(surface));
            detail::enableReflections(uniforms, effects.screenReflections, packet.mirror.moving);
        }
        writeFrame(std::as_bytes(std::span(&uniforms, 1)), streams.instances);
        // The resolve reads its own copy, one for each history. The next frame can then write the shared
        // constants and start while this resolve still runs.
        for (unsigned i = 0; i < 2; ++i)
            if (i == images.write || (!fsr && !thin.features.empty())) // The foreground composite binds the other group.
                queue.WriteBuffer(images.frames[i], 0, &uniforms, sizeof(uniforms));
        if (fsr && widths) {
            const auto foreground = passes::temporal::Feedback::foreground(
                uniforms, viewWidth, viewHeight, !thin.radialCoverage && !effects.continuousLighting);
            queue.WriteBuffer(images.frames[1 - images.write], 0, &foreground, sizeof(foreground));
        }
        const glm::uvec2 viewSize{packet.temporal.width, packet.temporal.height};
        const auto airView = passes::view::air(packet, effects, uniforms,
            opened ? passes::view::Sky{true, openSky->carried(), openSky->lightning(), openSky->cloudy()} : passes::view::Sky{},
            exposed.ambient, hasEnvironment ? fogSky : glm::vec3(0), skyAround, bool(falling), fog.ready() ? fog.froxelBytes(viewSize) : 0);
        const auto& [airPlan, airs] = airView;
        const bool misty = airPlan.work.misty, wetted = airPlan.work.ground, fogged = airPlan.fogged;
        const bool pictured = passes::sky::pictured({.opened = opened, .panorama = sky.ready(), .atmosphere = atmosphereSky.ready(), .fsr = fsr},
                                                    packet.camera, effects);
        const auto opaqueDraws = thin.partition(packet.opaque, inspect, scene);
        if (opened != skyLit) {
            skyLit = opened;
            bindScene();
        }
        const bool picking = packet.store && packet.picked.active();
        passes::visibility::Occlusion hiddenWork;
        bool culling = packet.hidden.active();
        if (culling && !covers(outputSlot, viewSize, packet.hidden.boxes.size(), packet.hidden.words())) {
            packet.hidden.refuse(uncovered[outputSlot].why); // Every object draws.
            culling = false;
        }
        // Draw every object, for a view without lists of its own.
        const auto leave = [&] {
            collected.now.leave();
            packet.hidden.enter(hidden::NONE);
        };
        leave();
        pyramid::Seen seen;
        const bool looks = (picking || culling) && farthest.reserve(outputSlot, viewSize) == webgpu::Fit::yes;
        if (picking || culling)
            seen = farthest.begin(queue, outputSlot, viewSize, reverse, uniforms.vp, packet.view.reset, looks);
        showing = {};
        if (hiding.ready())
            hiding.collect();
        if (culling) {
            hiding.begin(queue, outputSlot, packet.hidden, uniforms.vp, viewSize, reverse, seen,
                         farthest.texels(outputSlot), hiddenWork, visibilityWriter);
            showing = {&packet.hidden, hiding.listed(), hiding.counted(), hiding.arguments()};
        }
        collected.bins = picking ? unsigned(packet.picked.parts[clusters::PICTURE].bins.size()) : 0;
        if (picking) {
            auto& all = *clusterFrame;
            passes::visibility::views(all.views, uniforms.vp, viewSize, packet.changes, [&] { return packet.shadowWords.front(); });
            const auto plain = packet.picked.plain(packet.ranges.empty() ? scene.draws : packet.ranges, packet.opaque);
            if (picks.begin(queue, outputSlot, *packet.store, packet.picked, plain, all, viewSize, camera.samples, reverse, seen, farthest.texels(outputSlot), looks, instances, clusterWalk))
                bindCollected(picks.drawnClusters(), picks.words(), picks.triangles(), picks.arguments());
        } else if (packet.feed) {
            picks.feed(queue, *packet.feed);
        }
        // Clusters may stand behind something. A view without such ones, or without any, has one round of them.
        const passes::visibility::Recovery recovery{picking && picks.again(), culling};
        // What the next draws of the camera take from the clusters.
        const auto view = [&](clusters::Current::Rounds rounds) {
            if (picking)
                collected.now.enter(packet.picked, clusters::Lists::CAMERA, scene.draws.size(), recovery.picked(rounds));
            packet.hidden.enter(recovery.hiddenRound(clusters::Lists::CAMERA, rounds));
        };
        if (resolvePlan != po::Resolve::stock) {
            if (resolvePlan == po::Resolve::field)
                field.schedule.check(fieldPlan, field.bindings());
            const auto postFrame = po::resolveFrame(uniforms, exposed.ambient, effects.resolve, packet.field, field.program);
            queue.WriteBuffer(resolvePlan == po::Resolve::field ? field.uniforms : extension.uniforms,
                              0, &postFrame, sizeof(postFrame));
        }
        webgpu::PassTimer::Submission timed(timing);
        auto encoder = gpu.CreateCommandEncoder();
        fo::Order<fo::webgpu> steps;
        // A view that has to wait shows nothing new, but what it renewed for later frames is noted as done:
        // the light of the sky, its clouds, the shelter from rain. So the graphics card gets that all the same.
        passes::volume::Pending gasWork;
        passes::fog::Pending fogWork;
        const auto submittedScene = [&] {
            gasWork.submitted();
            fogWork.submitted();
            weatherRecording.submitted();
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
            if (media || occluding)
                historySubmission.submit(gpu, prefix);
            else
                prefix();
            submittedScene();
            return false;
        };
        if (fsr) upPart->beginMasks(encoder);
        if (opened) {
            steps(fo::sky);
            openSky->encode(queue, encoder);
            if (fsr && !upPart->prepareClouds(openSky->cloudInputs()))
                return sendUnseen();
            if (packet.distantWord) { // Before any pass reads the probes. The rest of the list comes through the queue.
                steps(fo::lights);
                const auto at = lightUpload.gridAddress(packet.distantWord, 16);
                const float scale = uniforms.reserved[0].w;
                queue.WriteBuffer(localData, lightUpload.gridAddress(packet.distantWord + packet.distantScale), &scale, sizeof(scale));
                encoder.CopyBufferToBuffer(openSky->shares(), 0, localData, at, 64);
            }
        }
        const auto shade = opened ? openSky->shadow() : wgpu::Buffer{}; // Of clouds on everything.
        if (noClouds) {
            if (shade && packet.diffuseOffset) {
                const auto word = packet.diffuseOffset + packet.bounceFlags;
                const auto at = lightUpload.gridAddress(word);
                const std::uint32_t flags = packet.lightWords[word] | packet.bounceClouds;
                queue.WriteBuffer(localData, at, &flags, sizeof(flags));
            }
            // The map goes away some time after the clouds.
            if (const auto& now = shade ? shade : noClouds; cloudsOnBounce.Get() != now.Get()) {
                cloudsOnBounce = now;
                bindDiffuse();
            }
        }
        // The images of the clouds cannot do without memory. The smoke can, so it asks after them.
        passes::view::smoke(smoke, packet, effects, uniforms, airView, camera.samples, "The browser has no graphics memory left for more cells",
                            [&] { return volumes.reserve(queue, smoke, *packet.volumes, packet.lamps.size()); });
        webgpu::VolumePass::Inputs gas;
        if (!smoke.jobs.empty()) {
            gas = {.frame = frame, .lights = localData, .pageTable = pageTable, .sunMap = sun.normals.view, .pageCompare = pageCompare};
            if (pageTable) {
                const wgpu::TextureViewDescriptor array{.dimension = wgpu::TextureViewDimension::e2DArray};
                gas.pageAtlas = pageDepth.texture.CreateView(&array);
            }
            if (opened)
                gas.clouds = openSky->shadow();
            steps(fo::smoke);
            volumes.step(queue, encoder, smoke, *packet.volumes, gas, gasWork);
            if (opened)
                volumes.around(encoder, smoke, openSky->shares(), webgpu::OpenSkyPart::EVERYWHERE);
        }
        steps(fo::bounce);
        const auto snapshotBytes = solveDiffuse(encoder, bounceWork, !packet.diffuseOffset || packet.diffuseReuse);
        steps(fo::pose);
        if (skinning.count) {
            if (poseOwner)
                (void)poseOwner->encode(queue, encoder, vertices, skin.offset(), skinning, poseView.reset, target != nullptr, packet.pose);
        } else if (packet.bend.count)
            bends.encode(queue, encoder, vertices, 0, skin.offset(), packet.bend);
        steps(fo::pages);
        if (pageTable)
            updatePages(encoder, packet, pageWork, uniforms.temporal.z, uniforms.eyeTime.w, effects.disableLobes ? -1 : lobeProgram, outputSlot);
        // Cached shadow pages above always use the original materials. A target
        // with a material does too and never samples its own attachment.
        const FeedScope feeds(materials, display.monitor, target && target->shape.material == UINT32_MAX);
        const auto pass = [&](const char* label, const wgpu::BindGroup& bindings, const wgpu::TextureView& a,
                              const wgpu::TextureView& b, const wgpu::TextureView& z, auto emit,
                              wgpu::Color clear, bool keepDepth = false, bool drawnDepth = false) {
            std::array colors{attachment(a), attachment(b)};
            colors[0].clearValue = clear;
            colors[1].clearValue = {0, 0, 0, 0};
            // Quality::lobes: keep depth for the transmissive pass.
            const wgpu::RenderPassDepthStencilAttachment depthTarget{
                .view = z,
                .depthLoadOp = drawnDepth ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear,
                // Quality::lobes keeps depth for its own passes; ambient occlusion reads the camera
                // depth after the scene.
                .depthStoreOp = keepDepth || (z.Get() == images.depth.view.Get() &&
                                              mixed.opaque(drawnDepth, false).store == graph::Store::store)
                                    ? wgpu::StoreOp::Store : wgpu::StoreOp::Discard,
                .depthClearValue = z.Get() == images.depth.view.Get() || z.Get() == images.reflect.depth.view.Get()
                                       ? mixed.clear : 1.f};
            const wgpu::RenderPassDescriptor desc{.label = label,
                                                  .colorAttachmentCount = colors.size(),
                                                  .colorAttachments = colors.data(),
                                                  .depthStencilAttachment = z ? &depthTarget : nullptr};
            auto commands = beginPass(encoder, desc);
            commands.SetBindGroup(0, bindings);
            emit(commands);
            commands.End();
        };
        const bool custom = !hosts.empty();
        steps(fo::sun);
        pass("Reflective shadow map", light, sun.normals.view, sun.flux.view, sun.depth.view,
             [&](auto& cmds) {
                 detail::splitShaders(packet.shadows[0], scene, custom, effects.disableLobes ? -1 : lobeProgram, [&](auto ids, int shader) {
                     layered(cmds, ids, shader, [&](auto run) {
                         draw(cmds, run, shader < 0 ? lightStates : hosts[size_t(shader)].light);
                     });
                 });
             },
             {0, 0, 0, 0});
        // After the sun map, which the fog samples, and before the scene that reads the volume.
        steps(fo::air);
        if (air.begin(queue, airs, fogged))
            bindScene(); // The volume grew.
        if (shade) {
            const auto copy = passes::weather::cloudCopy(airs, shade.GetSize(), air.bytes());
            encoder.CopyBufferToBuffer(shade, copy.source, air.buffer(), copy.target, copy.bytes);
        }
        const auto* const above = airPlan.work.shelter;
        if (above)
            falling->shelter(queue, encoder, outputSlot, *above, uniforms.temporal.z, uniforms.eyeTime.w, [&](const wgpu::RenderPassEncoder& cmds) {
                cmds.SetBindGroup(0, group(pageBindings, {bind(0, falling->constants()), bind(1, instances), bind(2, wrap)}));
                leave();
                drawDepth(cmds, packet, above->draws, effects.disableLobes ? -1 : lobeProgram, above->ranges);
                view(clusters::Current::Rounds::both);
            });
        if (const auto strike = opened ? openSky->strike() : detail::FlashHead{}; strike.base.w > 0 && above)
            falling->shade(queue, encoder, outputSlot, detail::shadeHead(above->place, packet.camera.eye, strike.base, strike.foot));
        if (airPlan.sharing())
            falling->share(queue, encoder, outputSlot, air, airs, airPlan.work, opened ? openSky->shares() : wgpu::Buffer{},
                           webgpu::OpenSkyPart::EVERYWHERE);
        if (fog.ready()) {
            webgpu::FogPass::Inputs in{.frame = frame, .lights = localData, .pageTable = pageTable,
                                       .normals = sun.normals.view};
            if (pageTable) {
                const wgpu::TextureViewDescriptor array{.dimension = wgpu::TextureViewDimension::e2DArray};
                in.pageAtlas = pageDepth.texture.CreateView(&array);
                in.pageCompare = pageCompare;
            }
            in.ambient = airPlan.ambient;
            in.gain = uniforms.reserved[1].x;
            in.cut = passes::view::History::cutsFog(packet.effectCut);
            in.volume = air.buffer();
            in.parts = airs.bits;
            if (opened) {
                in.around = openSky->shares();
                in.aroundAt = webgpu::OpenSkyPart::FOG;
            }
            if (misty)
                in.weather = airPlan.work.medium.air;
            steps(fo::fog);
            fog.encode(queue, encoder, outputSlot, fogged ? effects.fog : Fog{}, packet.camera, viewSize, in, fogWork);
        }
        if (airPlan.clear)
            openSky->farAir(queue, encoder, air.buffer(), airs);
        steps(fo::smokeLight);
        volumes.shine(encoder, smoke, gas);
        const auto drawSky = [&](auto& cmds, bool mirrored) {
            if (opened)
                openSky->draw(cmds, camera.samples, reverse, mirrored);
            else if (sky.ready())
                sky.draw(cmds, reverse);
            else
                atmosphereSky.draw(cmds, reverse);
        };
        // Recreate groups only when a fog buffer, a scene buffer or an AO field changes.
        const bool ao = occluding && uniforms.occlusion.x > 0;
        const unsigned readIndex = ao ? occlusion.readIndex() : 2;
        const auto& readField = ao ? occlusion.readField(outputSlot) : noOcclusion;
        const auto cachedGroup = [&](auto& cache, const wgpu::TextureView& copy, const wgpu::TextureView& reflected,
                                     const wgpu::TextureView& velocity = {}) {
            if (!cache.group || cache.generation != sceneGeneration || cache.field.Get() != readField.Get())
                cache = {sceneGeneration, readField, shadingGroup(sun, readField, copy, reflected, {}, velocity)};
            return cache.group;
        };
        // Most frames use few of the camera program's parts. Their pipelines leave the others out.
        const auto parts = detail::cameraParts(uniforms, pageTable ? &packet.shadowWords : nullptr,
                                               packet.shadeOffset > 0, packet.generalLamps, packet.coated,
                                               air.lit(), packet.diffuseField != 0, wetted || misty, openSky || falling,
                                               opened && openSky->strike().base.w > 0);
        const auto soon = opened && openSky->mayFlash() ? unsigned(detail::PART_FLASH) : 0u;
        layer = {.parts = detail::layerParts(parts, wanted), .wait = repeatable, .hold = effects.finish.debug != wanted};
        const auto sidesOf = [&](std::span<const unsigned> ids) {
            Versions::Drawn drawn{};
            for (const auto id : ids)
                drawn[scene.materials[scene.draws[id].material].doubleSided] = true;
            return drawn;
        };
        const auto& cutouts = inspect ? maskedLayers : masked;
        const bool canDepth = mr::separateDepth(bool(camera.depth), inspect, effects.jointFiltering);
        // A tile-based GPU always gains. Elsewhere a view full of triangles draws once.
        const std::span<const render::Draw> triangleDraws = packet.ranges.empty() ? scene.draws : packet.ranges;
        bool depthFirst = canDepth && (tiled || mixed.prepass || recovery.active() ||
                                       (measured && detail::depthPays(opaqueDraws, triangleDraws, packet.temporal.width,
                                                                      packet.temporal.height, 2)));
        // Only the surfaces in front have points. All others look for probes themselves.
        const auto frontParts = atPoints.probes ? parts & ~detail::PART_PROBES : parts;
        // Whether the depth of these host surfaces can go first. False while the browser compiles it. Those with
        // lobes have the depth program of their shader.
        const auto hostDepth = [&](std::span<const unsigned> run, int shader) {
            const auto& host = camera.surfaces[size_t(route.host(shader))];
            return host.depth && available(*host.depth, sidesOf(run));
        };
        // The program that shades them after that. Null while the browser compiles it. The surfaces
        // then draw with their whole program, with the same picture.
        const auto hostFirst = [&](std::span<const unsigned> run, int shader) -> const Sides* {
            auto& host = camera.surfaces[size_t(shader)];
            if (!depthFirst || !host.front)
                return nullptr;
            const bool depth = hostDepth(run, shader); // Starts both compilers at once.
            const auto* const shade = packet.upscalePrepared
                ? host.front->ready(frontParts, sidesOf(run), soon, [this](const Prepared& p) { return versionReady(p, repeatable); })
                : host.front->ready(frontParts, sidesOf(run), soon);
            return depth ? shade : nullptr;
        };
        const detail::Holes cutOut(packet.instances, uniforms);
        const auto viewport = [&](auto& cmds) {
            if (packet.temporal.scale != TemporalScale::off || fsr || spatial)
                cmds.SetViewport(0, 0, float(packet.temporal.width), float(packet.temporal.height), 0, 1);
        };
        const auto meshBinding = [&] {
            const auto buffer = [](const wgpu::Buffer& b) { return reinterpret_cast<std::uintptr_t>(b.Get()); };
            return mr::Binding{cameraInputs(), {buffer(vertices), buffer(indices), buffer(instances)}};
        };
        const mr::Surfaces materialPass(cameraWork, meshBinding().mesh, scene, hosts.size(), route, seeing);
        // A host surface only writes depth once both programs are ready,
        // unless a depth-only consumer requested every available host.
        const auto depthDraws = [&](auto& cmds, std::span<const unsigned> list, bool everyHost,
                                    std::vector<std::uint8_t>* marks = nullptr) {
            const auto select = [&](auto part, mr::Program program, auto emit) {
                if (program.host >= 0) {
                    const auto& host = camera.surfaces[size_t(program.host)];
                    if (host.depth && (everyHost ? hostDepth(part, program.shader) : hostFirst(part, program.shader) != nullptr))
                        emit(part, &*host.depth, nullptr);
                } else {
                    const auto* cut = camera.holes && !cutouts ? &*camera.holes : nullptr;
                    emit(part, &*camera.depth, cut);
                }
            };
            materialPass.depth(meshBinding(), list, cutOut, marks, [](auto) { return true; }, select,
                               [&](auto ids, const auto& pipeline) { draw(cmds, ids, pipeline); });
        };
        auto& reflection = images.reflect;
        wgpu::BindGroup shading = sun.shading;
        // The depth of a view alone. The programs are those of the camera pass, so it has the colour targets
        // too. It keeps none of them.
        const auto depthPass = [&](bool begin, bool everyHost) {
            std::array colors{attachment(images.hdr.view), attachment(images.motion.view)};
            for (auto& color : colors)
                color.storeOp = wgpu::StoreOp::Discard;
            const wgpu::RenderPassDepthStencilAttachment depthTarget{.view = images.depth.view,
                                                                     .depthLoadOp = begin ? wgpu::LoadOp::Clear : wgpu::LoadOp::Load,
                                                                     .depthStoreOp = wgpu::StoreOp::Store,
                                                                     .depthClearValue = mixed.clear};
            const wgpu::RenderPassDescriptor desc{.label = "Depth",
                                                  .colorAttachmentCount = colors.size(),
                                                  .colorAttachments = colors.data(),
                                                  .depthStencilAttachment = &depthTarget};
            auto cmds = beginPass(encoder, desc);
            // A cold traced field does not exist until this depth has placed the points.
            cmds.SetBindGroup(0, mixed.ambient == mx::Occlusion::current ? sun.shading : shading);
            viewport(cmds);
            depthDraws(cmds, opaqueDraws, everyHost);
            cmds.End();
        };
        const bool rounds = recovery.active();
        steps(fo::clusters);
        if (picking)
            picks.pick(encoder, outputSlot, clusters::PICTURE, clusterWalk);
        recovery.record(packet.hidden.looks(), [&] {
            view(clusters::Current::Rounds::first);
            steps(fo::visibility);
            depthPass(true, true);
        }, [&] {
            farthest.cover(encoder, outputSlot, images.depth.view, passes::visibility::Depth(camera.samples));
        }, [&] {
            picks.pickAgain(encoder, outputSlot, clusterWalk);
        }, [&] {
            hiding.look(encoder, hiddenWork);
        }, [&](bool missing) {
            view(clusters::Current::Rounds::second);
            if (missing)
                depthPass(false, true);
            cameraWork.stored(cameraInputs(), mx::Producer::visibility);
        });
        view(clusters::Current::Rounds::both);
        if (reflections) {
            const auto capture = [&](auto& cmds, std::span<const unsigned> ids) {
                detail::splitShaders(ids, scene, custom, route,
                    [&](auto run, int shader) {
                        if (shader >= 0)
                            layered(cmds, run, shader, [&](auto part) {
                                draw(cmds, part, camera.surfaces[size_t(shader)].opaque, nullptr, nullptr,
                                     route.lobed(shader));
                            });
                        else
                            detail::drawOpaque(run, cutOut, camera.solids, masked,
                                [&](auto part, const Sides& states) { draw(cmds, part, states); },
                                effects.jointFiltering ? &integrated.value() : nullptr);
                    });
            };
            // Glass writes depth here, so the trace starts at the front surface.
            const auto front = [&](auto& cmds, unsigned row, bool ahead) { // `ahead` says that all of their depth is there.
                cmds.SetViewport(0, float(row), float(packet.temporal.width), float(packet.temporal.height), 0, 1);
                if (!packet.captureFront())
                    return;
                if (canDepth) {
                    const auto depthPlan = mr::Front::prepare(
                        receivers, packet.opaque, packet.receivers, triangleDraws, scene.draws.size(),
                        {packet.temporal.width, packet.temporal.height}, ahead, tiled,
                        [&](auto& marks) { depthDraws(cmds, packet.opaque, true, &marks); });
                    const bool twice = depthPlan.first;
                    if (depthPlan.fill)
                        depthDraws(cmds, receivers.depth, true);
                    if (depthPlan.fill && twice)
                        depthDraws(cmds, receivers.behind, true);
                    capture(cmds, receivers.whole);
                    const auto wanted = detail::surfaceParts(parts);
                    detail::splitShaders(receivers.behind, scene, custom, route, [&](auto run, int shader) {
                        if (shader < 0)
                            return draw(cmds, run, (twice ? camera.front : camera.lean)->pick(wanted, sidesOf(run)));
                        auto& host = camera.surfaces[size_t(shader)];
                        if (!twice && !host.lean) // Lobes. Their short program shades after a depth alone.
                            depthDraws(cmds, run, true);
                        const auto* const lean = (twice || !host.lean ? host.front : host.lean)->ready(wanted, sidesOf(run));
                        layered(cmds, run, shader, [&](auto part) {
                            draw(cmds, part, lean ? *lean : host.opaque, nullptr, nullptr, route.lobed(shader));
                        });
                    });
                } else {
                    capture(cmds, packet.opaque);
                }
                capture(cmds, packet.panes);
            };
            const auto mirror = [&](auto& cmds) {
                cmds.SetViewport(0, 0, float(packet.mirror.size.x), float(packet.mirror.size.y), 0, 1);
                leave();
                capture(cmds, packet.mirrorDraws);
                view(clusters::Current::Rounds::both);
                if (pictured)
                    drawSky(cmds, true);
            };
            const bool active = packet.mirror.index != UINT32_MAX;
            steps(fo::surfaces);
            if (active && reflection.frontRow) {
                pass("Mirror and front surfaces", sun.mirror, reflection.radiance.view, reflection.motion.view,
                     reflection.depth.view, [&](auto& cmds) {
                         mirror(cmds);
                         cmds.SetBindGroup(0, sun.surface);
                         front(cmds, reflection.frontRow, false);
                     }, {0, 0, 0, 0});
            } else {
                if (active)
                    pass("Mirrored view", sun.mirror, reflection.radiance.view, reflection.motion.view,
                         reflection.depth.view, mirror, {0, 0, 0, 0});
                // The camera pass starts with the same depth, unless a blended surface or a thin one adds to it.
                const auto coverage = materialPass.covers(canDepth && packet.captureFront(), packet.opaque,
                                                          opaqueDraws, packet.panes);
                pass("Reflection surfaces", sun.surface, images.hdr.view, images.motion.view, images.depth.view,
                     [&](auto& cmds) { front(cmds, 0, rounds); }, {0, 0, 0, 0}, coverage.store, rounds);
                cameraWork.stored(cameraInputs(), coverage.producer(points, receivers.whole));
                depthFirst |= cameraWork.hasDepth();
            }
            auto c = trace.constants(reflection.previous, packet.camera, effects.screenReflections,
                                     {packet.temporal.width, packet.temporal.height},
                                     webgpu::ReflectionPass::levels(viewWidth, viewHeight), accumulate, wetted);
            if (packet.mirror.index != UINT32_MAX)
                detail::mirrorTrace(c, packet.mirror, uniforms, effects.reflections);
            steps(fo::reflections);
            reflect.reflect(queue, encoder, reflection, c, images.write, packet.temporal.width, packet.temporal.height);
            shading = cachedGroup(reflection.samples[0][readIndex], {}, reflection.reflected,
                                  camera.samples == 1 ? reflection.motion.view : wgpu::TextureView{});
        } else if (ao) {
            shading = occlusion.shading(outputSlot, sceneGeneration,
                                         [&](const wgpu::Buffer& field) { return shadingGroup(sun, field); });
        }
        const auto plain = [&](auto& states, const Sides& general, std::span<const unsigned> ids) -> const Sides& {
            if (!states.lean) return general;
            return packet.upscalePrepared
                ? states.lean->pick(parts, sidesOf(ids), soon, [this](const Prepared& p) { return versionReady(p, repeatable); })
                : states.lean->pick(parts, sidesOf(ids), soon);
        };
        // Asked for only where it draws, so that nothing compiles in vain.
        const auto solid = [&](std::span<const unsigned> ids) -> const Sides& {
            return inspect ? layers.value() : plain(camera, camera.solids, ids);
        };
        auto* const opaqueStats = stats ? &stats->opaque : nullptr;
        auto* const transparentStats = stats ? &stats->transparent : nullptr;
        const auto blendedSurfaces = [&](const wgpu::RenderPassEncoder& cmds, std::span<const unsigned> some) {
            if (some.empty())
                return;
            const auto blendedDraws = [&](std::span<const unsigned> ids) {
                detail::splitShaders(ids, scene, custom, route, [&](auto run, int shader) {
                    if (shader >= 0) {
                        const auto index = size_t(shader);
                        layered(cmds, run, shader, [&](auto part) {
                            draw(cmds, part, inspect ? hosts[index].layers.value() : camera.surfaces[index].blended,
                                 nullptr, transparentStats, route.lobed(shader));
                        });
                    } else {
                        draw(cmds, run, inspect ? solid(run) : camera.blends, nullptr, transparentStats);
                    }
                });
            };
            if (camera.emitters && !inspect)
                detail::splitEmitters(some, std::span(std::as_const(packet.instances)), [&](auto ids, bool emitter) {
                                          if (emitter)
                                              draw(cmds, ids, *camera.emitters, nullptr, transparentStats);
                                          else
                                              blendedDraws(ids);
                                      });
            else
                blendedDraws(some);
        };
        const auto transparentDraws = [&](const wgpu::RenderPassEncoder& cmds) {
            blendedSurfaces(cmds, packet.transparent);
            if (alternate && !packet.transparent.empty())
                draw(cmds, packet.transparent, *alternate, nullptr, stats ? &stats->transparent : nullptr);
        };
        lastPoints = atPoints;
        // The program that reads light points may still compile. The whole one draws meanwhile and looks for probes at every pixel.
        const auto standsIn = [&](bool whole) { lastPoints.probes &= !whole; };
        lastDiffuseTail = std::max(pointWork.bytes, snapshotBytes);
        // Occlusion and contact shadows need the depth of every surface, also of one that cannot shade after
        // it yet.
        if (cameraWork.needsDepth()) {
            steps(fo::depth);
            depthPass(true, atPoints.occlusion || mixed.contacts.count);
            cameraWork.stored(cameraInputs(), mx::Producer::fill);
        }
        cameraWork.shade(contactBinding(), [&](const auto& work) {
            steps(fo::contacts);
            contacts.encode(queue, encoder, mixed.view.slot, mixed.view.samples, images.depth.view, localData, work);
        });
        if (points)
            cameraWork.sample(cameraInputs(), mx::Reader::points, [&] {
                steps(fo::points);
                webgpu::EffectContext::Recorder recorder(encoder);
                lightPoints.record(*effectContext, recorder, outputSlot, camera.samples, {{.view = images.depth.view}}, {{.buffer = localData}},
                                   detail::pointFrame(uniforms.vp, glm::vec3(uniforms.eyeTime), packet.temporal.width,
                                                      packet.temporal.height, reverse, atPoints.probes ? packet.diffuseBegin() / 4 : 0,
                                                      unsigned(pointsBegin / 4), occlude, packet.shadeOffset),
                                   passes::lighting::draws(pointWork));
            });
        const auto drawOcclusion = [&] {
            const auto lens = occlusion.pending().lens(uniforms, reverse, packet.lampMoved, pointsBegin,
                                                        occlusion.pending().traced() && localData ? localData.GetSize() : 0);
            occlusion.encode(queue, encoder, outputSlot, images.depth.view, images.motion.view,
                             lens, localData, cloudsOnBounce);
        };
        if (mixed.ambient == mx::Occlusion::current) {
            steps(fo::ambient);
            cameraWork.sample(cameraInputs(), mx::Reader::ambient, drawOcclusion);
        }
        const bool smoky = smoke.any();
        const bool cloudy = opened && pictured && openSky->marched();
        const bool split = needColour || blurs || smoky || cloudy || (fsr && !packet.transparent.empty());
        const auto opaqueDepth = cameraWork.opaque(cameraInputs(), contactBinding(), split);
        steps(fo::opaque);
        pass(split ? "Opaque" : "Opaque and transparent", shading, images.hdr.view, images.motion.view,
             images.depth.view,
             [&](auto& cmds) {
                 viewport(cmds);
                 if (depthFirst && opaqueDepth.load == graph::Load::clear)
                     depthDraws(cmds, opaqueDraws, false);
                 const auto opaqueRun = [&](auto run, mr::Program program) {
                     const auto shader = program.shader;
                     if (shader >= 0) {
                         const auto index = size_t(shader);
                         auto& host = camera.surfaces[index];
                         const bool lobed = program.lobed, own = program.host >= 0;
                         if (lobed && !inspect) {
                             const auto emit = [&](std::span<const unsigned> ids, bool glass) {
                                 const auto* const after = !depthFirst || glass ? nullptr
                                     : own ? hostFirst(ids, shader)
                                     : packet.upscalePrepared
                                         ? host.front->ready(frontParts, sidesOf(ids), soon, [this](const Prepared& p) { return versionReady(p, repeatable); })
                                         : host.front->ready(frontParts, sidesOf(ids), soon);
                                 standsIn(!after && !glass && host.front);
                                 const Sides *const solid = after ? after : &host.opaque,
                                             *const cut = after && camera.holes && !cutouts && !own ? after : &host.opaque;
                                 detail::drawOpaque(ids, cutOut, solid, std::optional<const Sides*>(cut),
                                                    [&](auto some, const Sides* states) { draw(cmds, some, *states, nullptr, opaqueStats, true); });
                             };
                             detail::splitGlass(run, scene, emit);
                             return;
                         }
                         // Where the pair above draws or is on its way, a version of this one would compile in vain.
                         const bool once = !depthFirst || !host.front || std::ranges::any_of(run, cutOut);
                         const auto& chosen = inspect ? hosts[index].layers.value()
                                              : once  ? plain(host, host.opaque, run)
                                                      : host.opaque;
                         const auto* const after = hostFirst(run, shader);
                         standsIn(!after && host.front);
                         if (lobed && split)
                             draw(cmds, run, chosen, nullptr, opaqueStats, true);
                         else if (after) {
                             bindPictures(cmds, shader);
                             detail::drawOpaque(
                                 run, cutOut, chosen, std::optional<Sides>{},
                                 [&](auto ids, const Sides& states) { draw(cmds, ids, states, nullptr, opaqueStats); },
                                 nullptr, after);
                         } else
                             layered(cmds, run, shader, [&](auto part) { draw(cmds, part, chosen, nullptr, opaqueStats, lobed); });
                         return;
                     }
                     const Sides* const front = !depthFirst ? nullptr : packet.upscalePrepared
                         ? &camera.front->pick(frontParts, sidesOf(run), soon, [this](const Prepared& p) { return versionReady(p, repeatable); })
                         : &camera.front->pick(frontParts, sidesOf(run), soon);
                     if (lastPoints.probes)
                         standsIn(!front || front == &camera.front->whole());
                     detail::drawOpaque(
                         run, cutOut, depthFirst && camera.holes && !cutouts ? *front : solid(run), cutouts,
                         [&](auto ids, const Sides& states) { draw(cmds, ids, states, nullptr, opaqueStats); },
                         effects.jointFiltering ? &integrated.value() : nullptr,
                         front);
                 };
                 materialPass.opaque(meshBinding(), opaqueDraws, late, needColour, blurs, opaqueRun);
                 if (!thin.remainders.empty())
                     draw(cmds, thin.remainders, solid(thin.remainders), nullptr, opaqueStats, false, thin.background, &splitIndices);
                 if (!thin.features.empty() && !thinOverlay) {
                     cmds.SetVertexBuffer(bakedLight ? BAKED + 1 : BAKED, widths);
                     draw(cmds, thin.features, camera.support, nullptr, opaqueStats, false, thin.foreground,
                          &splitIndices);
                 }
                 if (pictured)
                     drawSky(cmds, false);
                 if (fogged) // The background has no surface to carry the fog in front of it.
                     fog.background(cmds, reverse);
                 else if (misty)
                     falling->background(cmds, reverse);
                 if (!split)
                     transparentDraws(cmds);
             },
             {0, 0, 0, 0}, opaqueDepth.store == graph::Store::store, opaqueDepth.load == graph::Load::load);
        if (cameraPending())
            return sendUnseen(); // Keep the submitted picture until its biased camera programs are ready.
        if (blurs) {
            scatter.reserve(outputSlot, {viewWidth, viewHeight, 1}, [&](wgpu::Extent3D extent, wgpu::TextureFormat format, unsigned levels, unsigned samples) {
                return image(extent, format, ATTACH, "Skin light", levels, samples);
            });
            scatter.encode(queue, encoder, outputSlot, images.hdr, images.motion, images.depth, packet.scatter,
                           uniforms.vp, {packet.temporal.width, packet.temporal.height}, [&](auto& cmds) {
                               cmds.SetBindGroup(0, shading);
                               // With light points every one of these has written its depth first.
                               const auto* const front = points ? scatteringFront->ready(frontParts, sidesOf(late.skin)) : nullptr;
                               standsIn(!front);
                               draw(cmds, late.skin, front ? *front : scattering, nullptr, opaqueStats, true);
                           });
            late.skin.clear();
        }
        auto maskPlan = passes::bridge::masks(fsr, needColour, cloudy, smoky, reflections);
        maskPlan.begin(reflectionHistoryValid, opened && pictured,
                       [&] { upPart->reflectionMask(encoder, images.write); },
                       [&] { upPart->clouds(encoder, packet.view.reset); },
                       [&] { upPart->snapshot(encoder, images.write); });
        if (cloudy) // Glass, blended surfaces and smoke come after it, in front of all clouds.
            openSky->over(encoder, shading, images.hdr.view, images.motion.view, images.depth.view, viewSize, camera.samples, reverse);
        webgpu::VolumePass::Scene behind;
        tx::Prefix prefix;
        const auto depthOf = [&](unsigned id) { return detail::drawDistance(scene, packet.instances, packet.camera, id); };
        if (smoky) {
            behind = {&images.hdr, &images.depth, air.lit() ? air.buffer() : wgpu::Buffer{},
                      {packet.temporal.width, packet.temporal.height}};
            volumes.open(smoke, behind);
            prefix = late.beforeCopy(copies, smoke, packet.transparent,
                {scene, packet.instances, uniforms.vp, {packet.temporal.width, packet.temporal.height}}, seeing, route, depthOf);
        }
        if (needColour || smoky || ((blurs || cloudy || fsr) && !packet.transparent.empty())) {
            // Transmissive surfaces see the copied opaque scene. Then blended surfaces draw over them.
            auto bindings = shading;
            wgpu::RenderPassEncoder cmds;
            bool masked = false;
            tx::Sequence transmission(copies, late);
            const auto resume = [&](bool blend = false) {
                const bool wantsMask = fsr && blend;
                if (cmds && masked != wantsMask) { cmds.End(); cmds = nullptr; }
                if (cmds)
                    return;
                masked = wantsMask;
                std::array colors{attachment(images.hdr.view, true), attachment(images.motion.view, true),
                    masked ? attachment(upPart->maskView(), true) : wgpu::RenderPassColorAttachment{}};
                // Smoke, ambient occlusion and a second copy read depth after this pass.
                const auto depthStore = mixed.opaque(true, smoky || transmission.twice).store;
                const wgpu::RenderPassDepthStencilAttachment depthTarget{
                    .view = images.depth.view, .depthLoadOp = wgpu::LoadOp::Load,
                    .depthStoreOp = depthStore == graph::Store::store ? wgpu::StoreOp::Store : wgpu::StoreOp::Discard,
                    .depthClearValue = 0}; // Unused, but must be finite.
                const wgpu::RenderPassDescriptor desc{.label = needColour ? "Transmissive and transparent" : "Transparent",
                                                      .colorAttachmentCount = masked ? 3u : 2u,
                                                      .colorAttachments = colors.data(),
                                                      .depthStencilAttachment = &depthTarget};
                cmds = beginPass(encoder, desc);
                viewport(cmds);
                cmds.SetBindGroup(0, bindings);
            };
            const auto pause = [&] {
                if (cmds)
                    cmds.End();
                cmds = nullptr;
            };
            const auto blendRun = [&](tx::Draws ids) {
                resume(true);
                blendedSurfaces(cmds, ids);
            };
            const auto smokeRun = [&](std::size_t from, std::size_t to) {
                pause();
                volumes.draw(encoder, from, to, gas, behind);
            };
            if (needColour) {
                prefix.draw(packet.transparent, smoke, depthOf, blendRun, smokeRun);
                // The copy is a scene input. Keep the same AO read field as the opaque pass.
                if (!images.colour)
                    throw std::logic_error("Missing scene copy for a background reader");
                const auto currentCopy = [&] {
                    return tx::Binding{outputSlot, imageId(images.hdr.texture), imageId(images.colour->image.texture),
                                       imageId(images.colour->distance.texture)};
                };
                const bool travels = reflections && camera.pair;
                const rhi::Extent allocation{images.colour->width, images.colour->height};
                const tx::Pyramid chain(allocation, allocation, images.colour->levels.size(),
                                        travels ? allocation : rhi::Extent{});
                const auto copyScene = [&](tx::Version version, bool distance) {
                    if (version == tx::Version::afterReaders)
                        pause();
                    images.colour->encode(encoder, travels ? camera.pair : camera.copy, mipState,
                                          travels ? (fsr ? upPart->resultView() : images.history[images.write].view) : wgpu::TextureView{},
                                          chain);
                    if (distance)
                        images.colour->measure(encoder, camera.distance);
                };
                const auto& copy = images.colour->image.view;
                const auto seeingGroup = [&] {
                    return cachedGroup(images.colour->seen[readIndex], copy, reflections ? reflection.reflected : wgpu::TextureView{},
                                       images.colour->distance.view);
                };
                const auto readers = [&](tx::Draws ids, tx::Version) {
                    bindings = seeingGroup();
                    resume();
                    detail::splitShaders(ids, scene, custom, route, [&](auto run, int shader) {
                        auto& host = camera.surfaces[size_t(shader)];
                        const auto& chosen = inspect ? hosts[size_t(shader)].layers.value() : plain(host, host.opaque, run);
                        layered(cmds, run, shader, [&](auto part) { draw(cmds, part, chosen, nullptr, opaqueStats, route.lobed(shader)); });
                    });
                };
                const auto glass = [&](tx::Draws ids, tx::Version) {
                    const auto travelled = reflections ? (fsr ? upPart->resultView() : images.history[images.write].view) : wgpu::TextureView{};
                    bindings = sees ? cachedGroup(images.colour->glassSeen[images.write][readIndex], copy, travelled, images.colour->distance.view)
                               : reflections ? cachedGroup(images.colour->travel[images.write][readIndex], copy, travelled)
                                             : cachedGroup(images.colour->samples[readIndex], copy, {});
                    if (cmds)
                        cmds.SetBindGroup(0, bindings);
                    resume();
                    detail::splitShaders(ids, scene, custom, route, [&](auto run, int shader) {
                        draw(cmds, run, inspect ? hosts[size_t(shader)].layers.value() : camera.surfaces[size_t(shader)].opaque,
                             nullptr, opaqueStats, true);
                    });
                };
                transmission.record(mixed, currentCopy, copyScene, readers, glass);
                if (prefix.jobs && late.writesDepth())
                    volumes.depthChanged();
                if (!packet.transparent.empty())
                    bindings = sees          ? seeingGroup()
                               : reflections ? cachedGroup(reflection.samples[1][readIndex], copy, reflection.reflected)
                                             : cachedGroup(images.colour->samples[readIndex], copy, {});
                if (cmds)
                    cmds.SetBindGroup(0, bindings);
            }
            if (smoky) {
                prefix.finish(packet.transparent, smoke, depthOf, blendRun, smokeRun);
            } else {
                resume(true);
                transparentDraws(cmds);
            }
            pause();
        }
        if (fsr && cameraPending()) return sendUnseen();
        maskPlan.finish([&] { upPart->composite(encoder, images.write); },
                        [&] { upPart->reflectionSnapshot(encoder, images.write); }, [] {});
        if (maskPlan.volumes)
            passes::bridge::reactive(smoke, viewSize, passes::bridge::Coverage::draw,
                                     [&](auto rect) { upPart->reactive(encoder, rect); });
        if (mixed.ambient == mx::Occlusion::next)
            drawOcclusion();
        // FSR can retire both stock histories. A subsequent spatial draw
        // samples the current HDR scene without restoring either one.
        const auto [feedback, feedbackTexture] = mx::feedback(
            mx::resolve(fsr, spatial),
            [&] { return std::pair{images.history[images.write].view, images.history[images.write].texture}; },
            [&] { return std::pair{images.hdr.view, images.hdr.texture}; },
            [&] { return std::pair{upPart->resultView(), upPart->resultTexture()}; });
        if (cameraPending() || (spatial && !upPart->status().spatialReady))
            return sendUnseen();
        wgpu::TextureView output;
        mx::Image outputImage;
        if (target) {
            outputImage = imageId(target->texture);
            output = target->view;
        } else {
            const auto surfaceImage = acquire();
            if (!surfaceImage) {
                display.recorded = 0;
                return sendUnseen();
            }
            outputImage = imageId(surfaceImage);
            output = surfaceImage.CreateView();
        }
        const auto resolved = cameraInputs();
        const auto delivery = cameraWork.output(resolved, outputImage);
        const po::Composition composition(
            {outputImage, {viewWidth, viewHeight}, std::uint32_t(finishing.hdr ? HDR : OUTPUT), finishing.hdr},
            delivery.presents(), delivery.bind(imageId(feedbackTexture)),
            linearTarget ? imageId(mapping.image(outputSlot, linearTarget)) : 0,
            {thinOverlay, raining, defocused, delivery.linear, kept});
        std::shared_ptr<passes::FrameImports> imports;
        if (defocused || field.program.enabled())
            imports = std::make_shared<passes::FrameImports>();
        // A camera or surface wait can submit a prefix and retry the same
        // simulation tick. Only the encoder that resolves this view may
        // change its persistent state or write the requested snapshot.
        if (field.program.enabled()) {
            encodeField(encoder, packet.field.inputs, fieldPlan, snapshot,
                        field.resolve.at(images.write).at(fieldPlan.result).buffers, imports->field);
            if (snapshot)
                snapshot->encode(gpu, encoder, field.states[fieldPlan.result], fieldPlan.copy);
        }
        const auto& bindings = resolvePlan == po::Resolve::field ? field.resolve[images.write][fieldPlan.result].group
                               : useCustom             ? extension.groups[images.write]
                                                       : images.resolve[images.write];
        passes::temporal::Sample currentSample;
        if (delivery.resolve == mx::Resolve::upscale) {
            const auto render = packet.upscale.render;
            currentSample = passes::temporal::Sample::from(glm::vec2(packet.view.jitter), render.width, render.height,
                                                          packet.view.eyeTime.w, uniforms.reserved[1].x);
            const auto c = passes::temporal::camera(currentSample, upscale->sample, packet.clipPlanes,
                packet.camera.halfExtent(), packet.upscalePhaseCount, reverse, packet.view.reset);
            upscaleSubmission.ticket = upPart->encode(encoder, c, linear ? linearTarget : output, linear, images.write,
                                                      linear ? mapping.viewState(outputSlot) : wgpu::BindGroup{});
        } else if (delivery.resolve == mx::Resolve::spatial) {
            (void)upPart->spatial(encoder, packet.upscale.render, packet.upscale.output,
                                  linear ? linearTarget : output, linear, images.write,
                                  linear ? mapping.viewState(outputSlot) : wgpu::BindGroup{});
        } else pass("Temporal resolve", bindings, delivery.linear ? linearTarget : output,
             images.history[images.write].view, {},
             [&](auto& cmds) {
                 cmds.SetPipeline(useCustom ? extension.post : kept ? camera.postKept : linear ? camera.postLinear : camera.post);
                 if (linear)
                     cmds.SetBindGroup(1, mapping.viewState(outputSlot));
                 cmds.Draw(3);
             },
             {0, 0, 0, 0});
        const auto drawForeground = [&] {
            // Recycle the now unused camera attachments at full output size.
            auto foregroundShading = shading;
            if (fsr) {
                beginUpscaleCamera(false); // The unjittered foreground uses its ordinary camera program.
                auto& cached = upscale->foregroundShading[1 - images.write][readIndex];
                if (!cached.group || cached.generation != sceneGeneration || cached.field.Get() != readField.Get())
                    cached = {sceneGeneration, readField, shadingGroup(sun, readField, {}, {}, images.frames[1 - images.write])};
                foregroundShading = cached.group;
            }
            pass("Thin foreground", foregroundShading, images.hdr.view, images.motion.view, images.depth.view,
                 [&](auto& cmds) {
                     cmds.SetVertexBuffer(bakedLight ? BAKED + 1 : BAKED, widths);
                     draw(cmds, thin.features, camera.support, nullptr, opaqueStats, false, thin.foreground,
                          &splitIndices);
                 },
                 {0, 0, 0, 0});
            const auto color = attachment(linear ? linearTarget : output, true);
            const wgpu::RenderPassDescriptor desc{.label = "Depth-tested foreground",
                                                  .colorAttachmentCount = 1, .colorAttachments = &color};
            auto cmds = beginPass(encoder, desc);
            cmds.SetPipeline(linear ? camera.compositeLinear : camera.composite);
            cmds.SetBindGroup(0, fsr ? upscale->foregroundResolve[1 - images.write] : images.resolve[1 - images.write]);
            cmds.Draw(3);
            cmds.End();
        };
        const auto drawDrops = [&] {
            const auto& plan = airPlan.work.drops;
            webgpu::WeatherPart::Lights in{.frame = frame, .lights = localData, .pageTable = pageTable, .air = air.buffer(), .normals = sun.normals.view, .pageCompare = pageCompare};
            if (pageTable) {
                const wgpu::TextureViewDescriptor array{.dimension = wgpu::TextureViewDimension::e2DArray};
                in.pageAtlas = pageDepth.texture.CreateView(&array);
            }
            if (opened)
                in.around = openSky->shares();
            falling->drops(queue, encoder, plan, in, feedback, linearTarget);
        };
        const auto drawFocus = [&](passes::focus::Images previous) {
            return focus.encode(queue, encoder, outputSlot,
                                detail::focusFrame(viewWidth, viewHeight, effects.finish.focusDistance, effects.finish.defocus,
                                                   effects.finish.maxBlurPixels),
                                {linearTarget, mapping.image(outputSlot, linearTarget)},
                                {feedback, feedbackTexture},
                                previous, imports->lens);
        };
        composition.record(drawForeground, drawDrops, drawFocus, [&] {
            mapping.encode(queue, encoder, finalPass, output, finishing.hdr, track.generation(outputSlot));
        });
        for (auto item : overlays.layers()) {
            switch (item) {
            case po::Layer::outline: {
                leave(); // A shape shows through what hides its object.
                const auto draws = [&](const wgpu::RenderPassEncoder& cmds, const wgpu::Buffer& page) {
                    cmds.SetBindGroup(0, group(pageBindings, {bind(0, page), bind(1, instances), bind(2, wrap)}));
                    po::marks(packet.outline, [&](unsigned stencil, auto shapes) {
                        cmds.SetStencilReference(stencil);
                        // Lobes change nothing in a shape, so their draws keep the stock program.
                        detail::splitShaders(shapes, scene, !hosts.empty(),
                                             [&](auto ids, int shader) {
                                                 bindPictures(cmds, shader);
                                                 draw(cmds, ids, shader < 0 ? outlined : hosts[size_t(shader)].outlined);
                                             });
                    });
                };
                outlines.encode(queue, encoder, packet.outline, uniforms.temporal.z, uniforms.eyeTime.w, {viewWidth, viewHeight},
                                largestView(), feedback, output, finishing.hdr,
                                [&](wgpu::Extent3D extent, wgpu::TextureFormat format, unsigned samples) {
                                    return image(extent, format, ATTACH, "Outline", 1, samples);
                                }, draws);
                break;
            }
            case po::Layer::debug: {
                debugShapes.encode(queue, encoder, packet.debug, feedback, output, finishing.hdr);
                break;
            }
            case po::Layer::hud: {
                if (finishing.hdr)
                    overlay->pass.enableHdr();
                overlay->pass.encode(queue, encoder, output, size, overlay->quads, modes, sceneViews, nullptr,
                                     overlay->sheet, finishing.hdr);
                break;
            }
            case po::Layer::last: {
                const auto color = attachment(output, true);
                const wgpu::RenderPassDescriptor desc{.label = "Last pass", .colorAttachmentCount = 1, .colorAttachments = &color};
                auto pass = beginPass(encoder, desc);
                po::borrowedPass([&] {
                    effects.lastPass->draw(composition.target.host(
                        LastPass::Frame{.device = gpu.Get(), .queue = queue.Get(), .pass = pass.Get()}));
                }, [&] { pass.End(); });
                break;
            }
            }
        }
        if (culling)
            hiding.close(queue, packet.hidden, hiddenWork);
        showing = {}; // The shadow pages of the next frame draw every object.
        timed.seal(encoder);
        cameraWork.seal(true);
        const auto send = [&] {
            if (imports) imports->submitting();
            ScenePass::submit(encoder);
            submittedScene();
            passes::deform::submitted(posing, target != nullptr, skin, poseOwner);
            // Unseen prefixes do not advance the camera's motion or field history.
            if (occluder.retires())
                occlusion.release(outputSlot);
            else if (occlusion.ready())
                occlusion.submitted(outputSlot);
            if (imports) {
                // Submit only transfers ownership. The browser may complete
                // after this view and even the renderer have been destroyed.
                const auto serial = ++importSerial;
                imports->submitted(serial);
                queue.OnSubmittedWorkDone(wgpu::CallbackMode::AllowSpontaneous,
                    [imports, serial](wgpu::QueueWorkDoneStatus status, wgpu::StringView) {
                        imports->finished(serial, status == wgpu::QueueWorkDoneStatus::Success);
                    });
            }
        };
        if (fieldPlan.clearStates || !fieldPlan.steps.empty() || snapshot)
            field.submission.submit(gpu, send);
        else
            // Every full submission publishes a new history, including
            // manual exposure and offscreen views without any effects.
            historySubmission.submit(gpu, send);
        exposure.submitted(track);
        if (upscaleSubmission.ticket.value) {
            upPart->submitted(upscaleSubmission.ticket);
            upscaleSubmission.ticket = {};
            upscale->sample = currentSample;
        }
        timed.sent();
        if (field.program.enabled()) {
            const auto admitted = field.schedule.submitted(fieldPlan);
            if (snapshot && admitted.tag)
                snapshot->submitted(admitted);
        }
        if (linear)
            mapping.submitted();
        if (picking)
            picks.submitted();
        if (culling)
            hiding.submitted();
        submission.submitted();
        drawn = true;
        if (preparedTrace)
            trace.submitted(reflection.previous);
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
        }
        return true;
    }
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
    stripWidths = std::ranges::find(impl_->thin.enabled, 1) != impl_->thin.enabled.end();
    renderer.output().motion.configure(impl_->moving, scene.draws.size());
    lobedHosts = impl_->lobedHosts;
    initializeUpscale(quality, !impl_->seeing.empty());
}
Pipeline::~Pipeline() = default;
bool Pipeline::pollField(uint64_t tag, std::span<glm::vec4> destination) {
    impl_->checkEdits();
    impl_->field.checkSubmission();
    return impl_->field.copies.poll(tag, destination);
}
std::string Pipeline::adapter() const {
    return impl_->adapterName();
}
std::optional<LostDevice> Pipeline::lost() const {
    return impl_->watch.lost(impl_->adapterName());
}
void Pipeline::loseDevice() {
    engine_gpu_lose();
}
bool Pipeline::cloudsArrive(unsigned target) const {
    return impl_->openSky && impl_->openSky->arrives(target == UINT32_MAX ? 0 : 1 + target);
}
double Pipeline::graphicsBytes() const {
    return impl_->watch.bytes();
}
render::MemoryReport Pipeline::memory() const {
    return impl_->watch.memory();
}
TextureStats Pipeline::textureStats() const {
    return impl_->textureStats();
}
bool Pipeline::coatMapsLimited() const noexcept {
    return impl_->coatMapsLimited;
}
DeviceLimits Pipeline::limits() const noexcept {
    return impl_->largest();
}
bool Pipeline::directSkinning() const noexcept {
    return impl_->skins.direct();
}
std::optional<std::uint64_t> Pipeline::localMemoryHeadroom() const noexcept {
    return std::nullopt;
}
unsigned Pipeline::compiling() const noexcept {
    return impl_->compiling();
}
ProgramState Pipeline::programState() const { return impl_->programs(); }
bool Pipeline::raysReady() const { return false; }
bool Pipeline::tracing() const {
    return false;
}
upscaling::Choice Pipeline::prepareUpscale(unsigned target, upscaling::PlanInput input, upscaling::View& owner) {
    using Status = webgpu::UpscalePart::Status;
    auto& p = *impl_;
    const unsigned slot = target == UINT32_MAX ? 0 : target + 1;
    if (p.upscales.size() <= slot) p.upscales.resize(slot + 1);
    // Images, bindings and answers of one view. UpscalePolicy decides.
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
            // A part that failed cannot start again. The next one asks for what is missing anew.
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
                    .historyLimit = p.historyLimit()};
        }
        bool refresh(bool) override {
            const bool replaced = view.inputColor.Get() != images.hdr.texture.Get() || view.inputReflection.Get() != images.reflect.result.Get();
            if (replaced) {
                view.foregroundResult = {};
                view.foregroundResolve = {};
                view.foregroundShading = {};
                p.discardStock(view);
                if (view.part && p.camera.samples == 1)
                    view.part->prepareSpatial({images.hdr.texture, images.motion.texture, images.depth.texture, images.frames, images.reflect.result});
                view.inputColor = images.hdr.texture;
                view.inputReflection = images.reflect.result;
            }
            if (view.part) status = view.part->status();
            return replaced;
        }
        // Released images leave the count when the queue is done with them. The stock pictures stay until the
        // replacement is complete, so only the part goes first.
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
            return {.live = total, .own = Impl::stockBytes(images) + view.stock.bytes + status.bytes, .released = status.bytes};
        }
        std::optional<std::uint64_t> headroom() override { return std::nullopt; } // A browser does not tell.

        // One step further. The programs and images of the part and the camera programs answer in a later frame.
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
            view.part->prepare(choice.render, choice.output, input.availableBytes, input.compositeSnapshot);
            if (auto answer = advance(input.availableBytes, true); answer.state != Answer::State::ready) return answer;
            if (status.state != Status::State::ready || status.render != choice.render || status.output != choice.output)
                return {Answer::State::preparing};
            if (p.widths && view.foregroundResult.Get() != view.part->resultView().Get()) {
                view.foregroundResult = view.part->resultView();
                for (unsigned i = 0; i < 2; ++i)
                    view.foregroundResolve[i] = p.skyGroup(p.camera.postLayout, 5,
                        bind(0, images.frames[i]), bind(1, images.hdr.view), bind(2, images.motion.view),
                        bind(3, view.foregroundResult), bind(4, p.clamp),
                        bind(6, p.noDetail[0]), bind(7, p.noDetail[1]));
            }
            if (images.reflect.result && images.reflect.upscaleHistory.Get() != view.part->resultView().Get()) {
                p.reflect.history(images.reflect, view.part->resultView(), view.part->resultView(), true);
                if (images.colour) { images.colour->travel = {}; images.colour->glassSeen = {}; }
            }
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
            auto& state = view.state;
            p.sampleSwitch.report(state);
            state.sceneSamples = p.camera.samples;
            state.requestedSamples = upscaleRequestedSamples;
            state.gpuBytes = bytes;
            upscaling::abandoned(view);
        };
        waiting(*direct.upscale);
        for (const auto& view : views) waiting(*view->history.upscale);
        return false;
    }
    if (previousSamples != p.camera.samples && spareRaster)
        std::swap(activeRaster, *spareRaster);
    if (generation != p.targetGeneration) {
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
bool Pipeline::switchRaster(bool) { // setTargets leaves the change to prepareTargetFrame here.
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
const clusters::Counts& Pipeline::geometryCounts(unsigned slot) const { return impl_->picks.last(slot); }
std::span<const clusters::Counts> Pipeline::geometryFinished(unsigned) const { return impl_->picks.finished(); }
const char* Pipeline::geometryWaits(unsigned slot, glm::uvec2 pixels, std::uint64_t detail, std::size_t objects, bool) {
    auto& my = *impl_;
    const auto* const compiles = my.wakeClusters();
    my.retryClusters();
    if (my.pickWait.again(my.picks.isShort() || std::ranges::contains(my.flat, true)))
        my.askClusters();
    // Asks for the memory while the programs compile. A view that had a depth pyramid can do without one of its new size.
    const auto depth = my.farthest.reserve(slot, pixels);
    my.flat[slot] = depth == clusters::Fit::no;
    auto fit = my.farthest.has(slot) ? clusters::Fit::yes : depth;
    if (fit == clusters::Fit::no && !my.farthest.any())
        my.picks.giveBack();
    else
        fit = std::max(fit, my.picks.reserve(*my.clusterStore, detail, objects, pixels, fit));
    geometryStale |= my.picks.widened();
    const char* const refused = my.picks.isShort()          ? webgpu::shortOfClusters(my.picks.refused())
                                : depth == clusters::Fit::no ? webgpu::shortOfClusters(webgpu::Refused::depth)
                                                             : nullptr;
    geometryReason = refused ? refused : "";
    if (fit == clusters::Fit::later)
        geometryComing = unsigned(std::ranges::count_if(renderer.source().clusters.meshes, [](const auto& mesh) { return bool(mesh); }));
    return compiles ? compiles : fit == clusters::Fit::later ? clusters::COMING : fit == clusters::Fit::no ? refused : nullptr;
}
bool Pipeline::geometryBegun() const { return true; } // Its buffers come together.
const clusters::Room& Pipeline::geometryRoom() const { return impl_->picks.lists(); }
unsigned Pipeline::geometryHolds(std::size_t objects, unsigned share) { return impl_->picks.holds(objects, share); }
std::uint64_t Pipeline::geometryBytes() const { return impl_->picks.bytes() + impl_->farthest.bytes(); }
const char* Pipeline::cullingWaits(unsigned slot) { return impl_->cullingWaits(slot); }
std::span<const unsigned> Pipeline::cullingCounts(unsigned slot) const { return impl_->hiding.last(slot); }
std::uint64_t Pipeline::cullingBytes() const { return impl_->hiding.bytes() + impl_->farthest.bytes(); }
SceneStorage Pipeline::store(const render::SceneEdit& change) {
    return impl_->edit(change);
}
void Pipeline::setMaterialMaps(std::span<const MaterialMap> maps) {
    prepareMaps(maps);
    impl_->replace(maps);
    commitMaps(maps);
}
bool Pipeline::selectResidentMaps(bool enabled) {
    return impl_->selectResident(enabled);
}
std::uint64_t Pipeline::layTerrain(unsigned material, unsigned slot, const detail::TerrainPack& pack) {
    return impl_->terrainLayers.place(material, slot, pack);
}
void Pipeline::paintPicture(unsigned picture, const PictureRect& where, std::span<const std::uint8_t> pixels, unsigned stride) {
    impl_->pictures.paint(picture, where, pixels, stride);
}
std::uint64_t Pipeline::paintTerrain(unsigned slot, std::uint32_t column, std::uint32_t row, std::uint32_t columns,
                                     std::uint32_t rows, std::span<const std::uint8_t> rgba) {
    return impl_->terrainLayers.paint(slot, column, row, columns, rows, rgba);
}
void Pipeline::storeHud(const Hud& hud, std::span<const uint8_t> declared) {
    auto& impl = *impl_;
    if (hud.empty()) {
        if (impl.overlay)
            impl.overlay->quads.clear();
        return;
    }
    detail::checkHud(hud.quads(), impl.modes, declared, impl.formats);
    if (!impl.overlay)
        impl.createOverlay();
    impl.overlay->quads.assign(hud.quads().begin(), hud.quads().end());
    impl.overlay->sheet = hud.glyphSheet();
}
void Pipeline::configureTargets(std::span<const RenderTarget> list) {
    impl_->configureTargets(list);
}
void Pipeline::configureViews(const ViewProfile& profile) {
    impl_->configureViews(profile);
}
bool Pipeline::resizePages(unsigned, unsigned side, bool optional) {
    if (optional)
        return false; // No local memory budget to size a larger array.
    impl_->resizePages(side);
    return true;
}
bool Pipeline::prepareDetail(unsigned target) {
    if (target == UINT32_MAX)
        return impl_->windowDetail();
    const auto& items = impl_->display.items;
    return target < items.size() && items[target].scene.temporal.bytes;
}
bool Pipeline::mirrorAvailable(unsigned target) const noexcept {
    if (target == UINT32_MAX)
        return bool(impl_->camera.window.reflect.radiance.texture);
    const auto& items = impl_->display.items;
    return target < items.size() && items[target].scene.reflect.radiance.texture;
}

std::uint64_t Pipeline::targetStorage(unsigned index) const noexcept {
    const auto& items = impl_->display.items;
    if (index >= targets.size() || index >= items.size()) return 0;
    return impl_->targetImages(index) + impl_->scatter.bytes(1 + index);
}
void Pipeline::chargeViewStorage(RasterStorage& storage) const noexcept {
    storage.histories += impl_->camera.window.temporal.bytes;
    storage.window += impl_->camera.window.reflect.extraBytes + impl_->scatter.bytes(0) +
                      impl_->outlines.bytes() + impl_->debugShapes.bytes();
    unsigned slot = 0;
    for (const auto& item : impl_->display.items)
        storage.targets += item.scene.temporal.bytes + item.scene.reflect.extraBytes + impl_->scatter.bytes(++slot);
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
void Pipeline::reportTemporal(TemporalState& state) const noexcept {
    state.splitCoverage &= !impl_->thin.features.empty();
    state.radialCoverage &= !impl_->thin.features.empty();
    state.historyBytes = impl_->lastHistoryBytes;
    if (impl_->lastSupersampled)
        state.technique = TemporalTechnique::supersampled;
}
void Pipeline::presentTargets(const Hud& hud, glm::vec4 clear) {
    impl_->presentTargets(hud, clear);
}
void Pipeline::applyOutput(const Output& output) {
    impl_->request = output;
    impl_->evaluate();
}
OutputState Pipeline::outputState() const {
    return impl_->state;
}
void Pipeline::requireHistory() const {
    impl_->checkEdits();
}
std::optional<ExposureReading> Pipeline::reading(unsigned slot) const {
    auto& impl = *impl_;
    impl.mapping.poll([&](unsigned at, std::uint32_t generation, const ExposureReading& r) {
        impl.track.read(at, generation, r);
    });
    return impl.track.latest(slot);
}
void Pipeline::resize(unsigned w, unsigned h) {
    impl_->resize(w, h);
    if (w != width || h != height) {
        reset();
        if (impl_->request.hdr == Hdr::available)
            impl_->evaluate(); // A resize often follows a move to another display.
    }
    width = w;
    height = h;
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
        .rays = passes::rays::shadows(effects.rayShadows.enabled, passes::rays::noBrowser, false, 0),
        .scatter = impl_->lastScatter,
        .layer = shown,
        .volumeScale = impl_->smoke.jobs.empty() ? std::nullopt : std::optional{impl_->smoke.layerScale},
        .volumeBytes = impl_->volumes.ready() ? impl_->volumes.bytes() : 0,
        .weatherBytes = impl_->falling ? impl_->falling->memory() : 0,
        .sky = {sky ? sky->memory() : 0, sky ? float(sky->age()) : 0.f,
                sky && sky->waits(), sky && sky->cloudy(), sky && sky->waits() ? sky->fault() : std::string{}}};
}
} // namespace engine::gpu
