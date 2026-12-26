#include "../transport.hpp"
#include "../lobe-packing.hpp"
#include <map>
#include <set>
#include "hidden.hpp"
#include "map-scene.hpp"
#include "../../materials/sky.hpp"
#include "../../render/atmosphere.hpp"
#include "bend.hpp"
#include "clusters.hpp"
#include "depth-pyramid.hpp"
#include "field-copies.hpp"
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
#include "open-sky.hpp"
#include "weather.hpp"
#include "targets.hpp"
#include "ambient-occlusion.hpp"
#include "contact-shadows.hpp"
#include "light-points.hpp"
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

namespace engine::gpu {
using namespace engine::webgpu;

struct Pipeline::Impl final : MapScene {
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
    std::array<DiffuseKernel, 6> diffuseKernels;
    void prepareDiffusePrograms() {
        for (unsigned index = 0; index < diffuseKernels.size(); ++index) {
            auto& kernel = diffuseKernels[index];
            constexpr const char* names[]{"diffuse-seed", "diffuse-step", "diffuse-return",
                                          "diffuse-filter", "diffuse-wide", "diffuse-field"};
            const auto module = shader(shaderDirectory, names[index]);
            const wgpu::ComputePipelineDescriptor desc{
                .compute = {.module = module, .entryPoint = index == 5 ? "captureField" : index == 3 ? "filterDiffuse" :
                           index == 1 || index == 2 ? "propagateDiffuse" : "captureDiffuse"}};
            kernel.program = gpu.CreateComputePipeline(&desc);
        }
        bindDiffuse();
    }
    void bindDiffuse() {
        for (auto& kernel : diffuseKernels)
            kernel.bindings = group(kernel.program.GetBindGroupLayout(0), {bind(0, frame), bind(1, localData)});
    }
    // Quality::virtualGeometry: the meshes and the passes that pick from them.
    std::optional<clusters::Store> clusterStore;
    std::string clusterReason;
    webgpu::ClusterPass picks;
    std::unique_ptr<clusters::Constants> clusterFrame;
    // The depth that both of them test against, and Quality::occlusionCulling.
    webgpu::DepthPyramid farthest;
    webgpu::HiddenPass hiding;
    std::string cullingReason;
    std::array<bool, 2> depthSamples{}; // One sample and four.
    bool clustersAwake = false, clustersReady = false;
    void createFarthest(bool later) {
        if (!farthest.ready())
            farthest.create(gpu, [&](const char* name) { return shader(shaderDirectory, name); }, depthSamples[0], depthSamples[1], later);
    }
    void createPicks(bool later) {
        createFarthest(later);
        picks.create(gpu, [&](const char* name) { return shader(shaderDirectory, name); }, later);
    }
    // Why Quality::occlusionCulling cannot draw yet, or null.
    const char* cullingWaits() {
        return farthest.arrived() && hiding.arrived() ? nullptr : "The browser is still compiling its shaders";
    }
    // Start the programs when the first model with clusters arrives. The browser compiles them in the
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
    webgpu::LightPointPass lightPoints;
    webgpu::ContactPass contacts; // Quality::contactShadows.
    unsigned diffuseDraws = 0; // Quality::diffuseDraws, or fewer where a buffer cannot hold them.
    uint64_t pointsBegin = 0; // Behind the lights, and behind the probes where there are any.
    // Room for what the largest view so far keeps there. False where a buffer of this device cannot
    // hold it.
    bool reserveLight(uint64_t bytes) {
        if (bytes > std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize))
            return false;
        if (bytes <= localData.GetSize())
            return true;
        const auto grown = buffer(wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc, bytes, nullptr, "Scene draws");
        const auto encoder = gpu.CreateCommandEncoder();
        encoder.CopyBufferToBuffer(localData, 0, grown, 0, localData.GetSize()); // The probes stay.
        ScenePass::submit(encoder);
        gpu.replace(localData, grown);
        bindScene();
        if (diffuseKernels[0].program)
            bindDiffuse();
        return true;
    }
    // Whether these programs can draw such surfaces now. Starts the compiler for one that was not asked for.
    bool available(const Sides& programs, Versions::Drawn drawn) const {
        bool ready = true;
        for (unsigned side = 0; side < 2; ++side)
            if (drawn[side]) {
                programs[side].want();
                ready &= repeatable || programs[side].ready();
            }
        return ready;
    }
    // Whether the depth pass draws every opaque surface in view, so that points can hold occlusion. A
    // surface that cuts its own holes is not in it, and neither is a split thin one. Once one was seen
    // the answer stays no, so that the picture does not change as such a surface comes and goes.
    bool partialDepths[2]{}; // Of the window and of the render targets.
    bool depthHolds(std::span<const unsigned> draws, std::span<const render::Instance> instances, const detail::LobeRoute& route, bool offscreen) {
        auto& partialDepth = partialDepths[offscreen];
        partialDepth |= std::ranges::find(thin.enabled, 1) != thin.enabled.end();
        bool prepared = true;
        for (const auto id : draws) {
            if (partialDepth)
                return false;
            const auto& material = scene.materials[scene.draws[id].material];
            const bool cut = instances[id].surface.w > 0;
            if (material.shader < 0) { // Lobed surfaces write theirs with the stock programs. Glass has none.
                partialDepth = cut && (!camera.holes || masked);
                continue;
            }
            // Such a one draws after the others and reads no occlusion, and neither does glass.
            if (detail::seesBehind(seeing, material.shader) || detail::transmissive(material, route))
                continue;
            const auto& host = camera.surfaces[size_t(material.shader)];
            partialDepth = cut || !host.depth;
            if (!partialDepth)
                prepared &= available(*host.depth, {!material.doubleSided, material.doubleSided});
        }
        return prepared && !partialDepth;
    }
    void solveDiffuse(const wgpu::CommandEncoder& encoder, unsigned cells, bool wide, unsigned field) {
        const auto dispatch = [&](unsigned index) {
            auto& kernel = diffuseKernels[index];
            auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Bounce light"});
            pass.SetPipeline(kernel.program);
            pass.SetBindGroup(0, kernel.bindings);
            pass.DispatchWorkgroups(index >= 4 ? cells : (cells + 63) / 64);
            pass.End();
        };
        if (field) {
            while (field--)
                dispatch(5);
            return;
        }
        dispatch(wide ? 4 : 0);
        for (unsigned pair = 0; pair < 2; ++pair) {
            dispatch(1);
            dispatch(2);
        }
        dispatch(3);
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
    std::vector<unsigned> held, heldSkin, heldSeeing; // Transmissive and scattering draws and those of shaders that call behind, for their own passes.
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
    bool reconstruction = false; // Quality::temporalScale prepared the programs.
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
    uint64_t lastPointBytes = 0;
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
    bool beside = false; // The last window frame was a draw, so render targets stand beside a window.
    bool mapsEnabled = false, deformsOnDevice = false, bent = false;
    std::vector<uint8_t> moving; // Host shaders with materialVertex, by Quality::shaders index.
    // Quality::outputPass: automatic exposure and the extended-range canvas.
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
    webgpu::SkyPass sky; // Quality::sky.
    webgpu::OpenSkyPass openSky; // Quality::openSky.
    webgpu::WeatherPass falling; // Quality::weather.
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
        std::array<std::array<wgpu::BindGroup, 2>, 2> resolve;
        wgpu::ComputePipeline compute;
        std::vector<Step> steps;
        FieldCopies copies;
        unsigned read = 0;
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
        const auto schema = program.graph ? layout({step, storage(1, stage), output})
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
    }

    unsigned encodeField(const wgpu::CommandEncoder& encoder, const FieldFrame& request,
                         std::span<const detail::FieldDispatch> schedule) {
        if (request.inputs.empty())
            return field.read;
        queue.WriteBuffer(field.inputs, 0, request.inputs.data(), request.inputs.size_bytes());
        // WebGPU zero-initializes new buffers. Encode subsequent resets on
        // this submission so an abandoned recording cannot erase the field.
        unsigned read = field.read;
        if (request.reset) {
            for (unsigned i = 0; i < field.buffers(); ++i)
                encoder.ClearBuffer(field.states[i]);
            read = 0;
        }
        const unsigned count = field.program.graph ? unsigned(schedule.size()) : request.steps;
        if (!count)
            return read;
        for (unsigned i = 0; i < count; ++i) {
            auto& dispatch = field.steps[i].dispatch;
            if (field.program.graph)
                dispatch = schedule[i];
            else
                dispatch.words = {field.program.inputs, field.program.states, i, request.steps};
        }
        queue.WriteBuffer(field.parameters, 0, field.steps.data(), count * sizeof(FieldStage::Step));
        auto pass = beginPass(encoder, wgpu::ComputePassDescriptor{.label = "Field"});
        pass.SetPipeline(field.compute);
        // Each dispatch is a separate usage scope. Graph passes share one
        // atomic arena, while ordinary steps alternate their state buffers.
        for (unsigned i = 0; i < count; ++i) {
            const uint32_t offset = i * sizeof(FieldStage::Step);
            pass.SetBindGroup(0, field.updates[read], 1, &offset);
            const auto lanes = field.program.graph ? schedule[i].words[3] : field.program.states;
            pass.DispatchWorkgroups((lanes + 63) / 64, 1, 1);
            if (!field.program.graph)
                read = 1 - read;
        }
        pass.End();
        return read;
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
        detail::resolveShadowFallback(quality, false);
        if (quality.tracing == Tracing::required)
            throw std::invalid_argument("Inline ray queries are unavailable on WebGPU");
        shaderDirectory = cfg.shaderDirectory;
        for (const unsigned samples : {1u, 4u})
            depthSamples[samples == 4] = quality.sceneSamples == samples ||
                                         (quality.alternateRaster && quality.alternateRaster->sceneSamples == samples);
        if (quality.virtualGeometry) { // Before the first program.
            const auto* obstacle = detail::geometryObstacle(quality, scene, cfg.shaderDirectory);
            if (!obstacle)
                obstacle = picks.fit(limits);
            if (obstacle) {
                clusterReason = obstacle;
            } else {
                clusterStore.emplace((std::min)(std::uint64_t(quality.virtualGeometry) << 20, picks.most()), clusters::ENTRIES);
                clusterFrame = std::make_unique<clusters::Constants>();
                // A scene that has none yet does not wait for the programs. See wakeClusters.
                clustersAwake = clusters::draws(scene.clusters);
                if (clustersAwake)
                    createPicks(false);
                enableCollected(cfg.shaderDirectory, clustersAwake);
            }
        }
        // Every object in view draws until the browser has compiled these.
        const auto* hides = detail::cullingObstacle(quality, scene, cfg.shaderDirectory);
        if (!hides)
            hides = quality.differentialMotion ? "Quality::differentialMotion" : webgpu::HiddenPass::fit(limits);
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
        const auto views = uploadScene(scene, maps);
        if (quality.materialMaps)
            enableMaps(maps, views);
        // HUD sources are the initial scene textures, unaffected by map overlays.
        shaderDirectory = cfg.shaderDirectory;
        sceneViews = views;
        bound = maps;
        mapsEnabled = quality.materialMaps;
        deformsOnDevice = quality.computeBend || quality.skinning;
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
            if (quality.computeBend)
                throw std::invalid_argument("GPU skinning and bends cannot share the deformation tail");
            if (quality.skinning->vertices()) // A setup that takes actors later may start empty.
                (void)skin.bindPose();
            skins.create(gpu, queue, shader(cfg.shaderDirectory, "skin"), *quality.skinning, scene,
                         quality.temporalScale != TemporalScale::off);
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
        if (quality.photometric && !atmosphere.view)
            noReflection = image({1, 1, 1}, HDR, wgpu::TextureUsage::TextureBinding, "Empty image");
        if (quality.screenReflections) {
            if (!quality.reflectionPlanes.empty() && quality.reflectionTechnique == ReflectionTechnique::automatic)
                mirrorFrame = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
            surfaceFrame = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
            temporalMirror = mirrorFrame && quality.temporalScale != TemporalScale::off;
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
            if (diffuseEnd(diffuseDraws) + detail::pointLayout(cfg.width, cfg.height).bytes() >
                std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize))
                diffuseDraws = std::min(diffuseDraws, Quality{}.diffuseDraws);
            localData = buffer(wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc,
                               quality.diffuseGrid ? diffuseEnd(diffuseDraws) : render::lights::MAX_BYTES, nullptr, "Lights and bounce light");
            pointsBegin = localData.GetSize();
            if (quality.diffuseGrid)
                prepareDiffusePrograms();
            if (quality.diffuseGrid || quality.ambientOcclusion)
                for (const auto samples : {camera.samples, spareCamera ? spareCamera->samples : camera.samples})
                    if (!lightPoints.ready(samples))
                        lightPoints.add(gpu, [&](const char* name) { return shader(cfg.shaderDirectory, name); }, samples,
                                        quality.diffuseGrid, quality.ambientOcclusion);
            if (quality.contactShadows)
                for (const auto samples : {camera.samples, spareCamera ? spareCamera->samples : camera.samples})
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
                occlusion.create(gpu, part("horizon" + four), part("filter" + four), traced, rays, quality.sceneSamples);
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
                openSky.create(gpu, [this, directory = cfg.shaderDirectory](const char* name) { return shader(directory, name); }, sceneLayout,
                               spareCamera ? std::initializer_list<unsigned>{camera.samples, spareCamera->samples} : std::initializer_list<unsigned>{camera.samples},
                               local ? materials::ibl::tileSize(local->width, local->height) : detail::skyTile,
                               local ? std::span<const std::uint16_t>(local->rgba16f) : std::span<const std::uint16_t>{}, quality.reversedDepth);
            }
            if (quality.weather) {
                if (!quality.shadowPages)
                    makeCasters(cfg);
                if (quality.environment)
                    skyAround = detail::environmentLobes(*quality.environment);
                falling.create(gpu, [&](const char* name) { return shader(cfg.shaderDirectory, name); }, quality.shadowPages != 0, sceneLayout, quality.sceneSamples);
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
            if (spareCamera)
                create(*spareCamera);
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
            wgpu::ShaderSourceWGSL source;
            source.code = "@fragment fn psDepth() {}";
            const wgpu::ShaderModuleDescriptor desc{.nextInChain = &source, .label = "depth-first"};
            depthPixel = gpu.CreateShaderModule(&desc);
            // The alpha test of readSurface in mesh.slang, on the scene program's bindings and
            // interpolants. Multiply in the same order, so that both cut exactly the same pixels.
            // Then cutawayHole of transport.slang, which leaves room for a difference in rounding.
            wgpu::ShaderSourceWGSL holes;
            holes.code = R"(
struct Draw { transforms: array<vec4<f32>, 12>, base: vec4<f32>, emissive: vec4<f32>, surface: vec4<f32>, detail: vec4<f32> }
struct Frame { vp: mat4x4<f32>, others: array<vec4<f32>, 12>, eye: vec4<f32>, more: array<vec4<f32>, 31>, cutaways: array<vec4<f32>, 8> }
@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(1) var<storage, read> draws: array<Draw>;
@group(0) @binding(2) var wrap: sampler;
@group(1) @binding(0) var albedo: texture_2d<f32>;
fn gone(p: vec3<f32>) -> f32 {
    var most = 0.0;
    for (var k = 0u; k < 4u; k++) {
        let place = frame.cutaways[2u * k];
        let shape = frame.cutaways[2u * k + 1u];
        if (!(place.w > 0.0)) { break; }
        var gap: f32;
        var off: f32;
        if (all(vec3<f32>(frame.vp[0].w, frame.vp[1].w, frame.vp[2].w) == vec3<f32>(0.0))) {
            let z = vec3<f32>(frame.vp[0].z, frame.vp[1].z, frame.vp[2].z);
            let along = normalize(z / max(max(abs(z.x), abs(z.y)), max(abs(z.z), 1e-30)));
            gap = dot(place.xyz - p, along);
            off = length(place.xyz - p - along * gap);
        } else {
            let sight = place.xyz - frame.eye.xyz;
            let reach = max(length(sight), 1e-3);
            let ray = p - frame.eye.xyz;
            let at = dot(ray, sight) / reach;
            gap = reach - at;
            off = length(ray - sight * (at / reach)) * reach / max(at, 1e-3);
        }
        if (gap > shape.y && off < place.w) {
            let edge = clamp((place.w - off) / max(place.w * shape.x, 1e-4), 0.0, 1.0);
            let front = clamp((gap - shape.y) / max(shape.y, 0.05), 0.0, 1.0);
            most = max(most, shape.z * edge * edge * (3.0 - 2.0 * edge) * front);
        }
    }
    return most;
}
@fragment fn psDepth(@builtin(position) clip: vec4<f32>, @location(0) position: vec3<f32>, @location(2) uv: vec2<f32>, @location(4) color: vec4<f32>, @interpolate(flat) @location(5) id: u32) {
    let base = textureSample(albedo, wrap, uv) * color * draws[id].base;
    if (base.a < draws[id].surface.w) { discard; }
    if ((u32(abs(draws[id].emissive.w)) & 65536u) != 0u) {
        let pixel = floor(clip.xy);
        let share = gone(position);
        if (share > 0.0 && share > fract(52.9829189 * fract(0.06711056 * pixel.x + 0.00583715 * pixel.y) + frame.cutaways[1].w)) { discard; }
    }
})";
            const wgpu::ShaderModuleDescriptor holesDesc{.nextInChain = &holes, .label = "depth-first cut-outs"};
            const auto holesPixel = gpu.CreateShaderModule(&holesDesc);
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
                features.splitCoverage = view.samples == 1 && quality.temporalScale != TemporalScale::off;
                view.support = pipelines(features);
            });
        }
        if (quality.layerInspection) {
            auto count = program;
            count.countLayers = true;
            layers = pipelines(count);
        }
        if (quality.jointFiltering) {
            const auto shaderModule = load("joint-ps", true);
            Program joint{shaders, vs, shaderModule, outputs, "vsScene", "psScene"};
            joint.samples = camera.samples;
            joint.reversed = reverse;
            integrated = pipelines(joint);
        }
        if (quality.sampleCutouts) {
            const auto coverage = load("coverage-" + scenePass, true);
            Program cutouts{shaders, vs, coverage, outputs, "vsScene", "psScene"};
            cutouts.samples = camera.samples;
            cutouts.reversed = reverse;
            masked = pipelines(cutouts);
            if (quality.layerInspection) {
                cutouts.countLayers = true;
                maskedLayers = pipelines(cutouts);
            }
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
                           shader(cfg.shaderDirectory, "output-vs"), shader(cfg.shaderDirectory, "output-ps"));
        if (quality.bloomPyramid)
            mapping.createBloom(shader(cfg.shaderDirectory, "bloom-down"), shader(cfg.shaderDirectory, "bloom-up"));
        if (quality.focusBlur)
            focus.create(gpu, [&](const char* name) { return shader(cfg.shaderDirectory, name); }, webgpu::OutputPass::SLOTS);
        constexpr std::array targets{OUTPUT, HDR};
        const auto resolve = load("resolve-vs");
        profile = {quality.temporalScale, quality.temporalHistory, quality.screenReflections};
        reconstruction = quality.temporalScale != TemporalScale::off;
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
                return reconstruction && quality.openSky ? shader(shaderDirectory, ("open-sky-" + name).c_str()) : load(name);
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
        const bool wanted = request.hdr != Hdr::off;
        const bool high = wanted && EM_ASM_INT({
            return typeof matchMedia == 'function' && matchMedia('(dynamic-range: high)').matches ? 1 : 0;
        });
        const bool use = mapping.ready() && (request.hdr == Hdr::always || (request.hdr == Hdr::available && high));
        if (use != hdrSurface) {
            if (use) {
                mapping.enableHdr();
                if (overlay)
                    overlay->pass.enableHdr();
            }
            encodeSurface(use);
        }
        hdrActive = use;
        const float peak = request.peak > 0 ? request.peak : detail::fallbackPeak;
        state = {.hdr = use,
                 .format = use ? "rgba16float extended sRGB (1 = system SDR white)" : "bgra8unorm sRGB",
                 .paperWhite = use ? request.paperWhite : 0,
                 .peak = use ? std::max(peak, request.paperWhite) : 0,
                 .displayPeak = 0,
                 .reason = wanted && !use ? std::string(mapping.ready() ? "The browser reports a standard dynamic range display"
                                                                        : "Quality::outputPass is off")
                                          : std::string{}};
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
                              bind(6, skyLit ? openSky.atlas() : environment.view), bind(7, pageTable),
                              bind(8, pageDepth.texture.CreateView(&array)), bind(9, pageCompare),
                              bind(10, pageNearest));
        }
        return sceneGroup(sceneLayout, field, copy, reflected, velocity, bind(0, cameraFrame), bind(1, instances),
                          bind(2, wrap), bind(3, map.normals.view), bind(4, map.flux.view), bind(5, localData),
                          bind(6, skyLit ? openSky.atlas() : environment.view));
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

    SceneStorage edit(const render::SceneEdit& change) {
        checkMaps();
        if (mapsEnabled || bent)
            throw std::logic_error("Scene edits need Quality::computeBend = false and Quality::materialMaps = false");
        if (display.recorded > 0)
            throw std::logic_error("Draw or present the window before editing the scene");
        (void)detail::SkinUpload{scene};
        skins.follows(scene);
        const auto maps = render::boundMaterials(scene);
        if (lobeLayout)
            (void)render::boundLobeMaps(scene); // Refuse a wrong map before anything changes.
        const auto result = ScenePass::edit(scene, change, bound, maps, sceneViews);
        if (!change.levelsOnly) {
            skin.rebind();
            skins.edited();
        }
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
        return {result.uploaded, reserved(), result.retiring, skins.reserved(), result.grew};
    }

    void createOverlay() {
        auto next = std::make_unique<Overlay>();
        next->pass.create(gpu, queue, shader(shaderDirectory, "hud-vs"), shader(shaderDirectory, "hud-ps"));
        overlay = std::move(next);
    }

    Image pageDepth, pageStill; // pageStill holds the depth of what stands still, with Quality::movingShadows.
    void allocatePages(unsigned count, unsigned side, bool keepStill) {
        const auto usage = keepStill ? ATTACH | wgpu::TextureUsage::CopySrc | wgpu::TextureUsage::CopyDst : ATTACH;
        pageDepth = image({side, side, count}, DEPTH, usage, "Shadow pages");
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

    void updatePages(const wgpu::CommandEncoder& encoder, const Packet& packet, float packed, float time, int lobes, unsigned view) {
        queue.WriteBuffer(pageTable, 0, packet.shadowWords.data(), packet.shadowWords.size_bytes());
        if (packet.changes.empty())
            return;
        // Submit all page constants together. Only the changed slices are cleared.
        unsigned index = 0;
        for (const auto& page : packet.changes) {
            transforms[index].matrix = page.matrix;
            transforms[index++].motion = {packed, time, 0, 0};
        }
        queue.WriteBuffer(pageMatrices, 0, transforms.data(), index * sizeof(detail::PageFrame));
        const auto extent = packet.shadowWords.front();
        const bool picking = packet.store && packet.picked.active();
        const auto render = [&](const render::shadows::Update& page, std::span<const unsigned> casting, bool clear) {
            const auto change = size_t(&page - packet.changes.data());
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
        const auto draw = [&](std::span<const render::shadows::Update> some) {
            for (const auto& page : some)
                if (page.clears())
                    render(page, page.draws, true);
            // Every page copies before the first one draws again, so the GPU changes between the two only once.
            for (const auto& page : some)
                if (page.still != render::shadows::Still::none) {
                    const auto layer = [&](const Image& pages) {
                        return wgpu::TexelCopyTextureInfo{.texture = pages.texture, .origin = {0, 0, page.slot}};
                    };
                    const auto from = layer(page.saves() ? pageDepth : pageStill), to = layer(page.saves() ? pageStill : pageDepth);
                    const wgpu::Extent3D size{extent, extent, 1};
                    encoder.CopyTextureToTexture(&from, &to, &size);
                }
            for (const auto& page : some)
                if (!page.movers.empty())
                    render(page, page.movers, false);
        };
        if (!picking)
            draw(packet.changes);
        else
            for (unsigned turn = clusters::SHADOWS; turn < packet.picked.turns(); ++turn) {
                if (packet.picked.parts[turn].active())
                    picks.pick(encoder, view, turn);
                draw(packet.picked.changed(turn));
            }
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
    static constexpr auto windowBudget = std::uint64_t(256) << 20;

    // The window makes its history on its first draw. A game that shows only render targets has none.
    bool windowDetail() {
        auto& window = camera.window;
        if (!reconstruction || field.program.enabled() || window.temporal.bytes)
            return window.temporal.bytes != 0;
        const auto history = detailBytes(size.width, size.height, windowBudget);
        if (!history)
            return false;
        window.temporal = makeHistory(size, history);
        bindResolve(camera, window);
        if (spareCamera) {
            spareCamera->window.temporal = window.temporal;
            bindResolve(*spareCamera, spareCamera->window);
        }
        return true;
    }

    // Replace what `next` keeps differently. The images and pictures of every view stay.
    void configureViews(const ViewProfile& next) {
        checkMaps();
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
        if (spareCamera)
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
        checkMaps();
        if (!w || !h)
            throw std::invalid_argument("Invalid pipeline extent");
        fog.validateExtent(w, h);
        // Render targets keep their own size, images and history.
        if (!configure(w, h, camera.samples))
            return;
        camera.window.temporal.destroy();
        camera.window.reflect.destroy();
        const auto old = std::exchange(camera.window, {});
        camera.window = viewImages(camera, size, depth, {});
        old.retire(gpu);
        const auto& images = camera.window;
        for (unsigned i = 0; i < 2; ++i) {
            if (field.program.enabled()) {
                // Frame history and simulation steps have independent parity. Resize never resets state.
                for (unsigned j = 0; j < field.buffers(); ++j)
                    field.resolve[i][j] = group(
                        camera.postLayout, {bind(0, field.uniforms), bind(1, images.hdr.view),
                                            bind(2, images.motion.view), bind(3, images.history[1 - i].view),
                                            bind(4, clamp), bind(5, field.inputs), bind(6, field.states[j])});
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
        if (spareCamera) {
            // Only one profile records at a time. Switching profiles always cuts history.
            const auto spare = std::exchange(spareCamera->window, {});
            spareCamera->window = viewImages(*spareCamera, size,
                                             image(size, DEPTH, ATTACH, "Camera depth", 1, spareCamera->samples),
                                             camera.window.temporal);
            spare.retire(gpu);
            gpu.retire(spare.depth.texture);
        }
    }

    void switchRaster() {
        // All previous frames were submitted on the same queue. Both sets
        // stay resident. configure() also needs the current depth sample count.
        if (spareSun)
            std::swap(sun, *spareSun);
        if (spareCamera) {
            std::swap(camera, *spareCamera);
            depth = camera.window.depth;
        }
        camera.window.write = 0;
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
        // Reserve both paths up front. Both bind six maps. Count the copy in group 0 too.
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
        make(lobeLayout, "lobes-packed-", vs, camera.surfaces.emplace_back(), set.layers);
        make(independentLayout, "lobes-", vs, otherLobes[0], otherLobeLayers[0]);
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
        for (unsigned i = 1; i < levels; ++i) {
            // Level i reads the last valid texel of level i - 1.
            const unsigned sw = std::max(1u, extent.width >> (i - 1)), sh = std::max(1u, extent.height >> (i - 1));
            const std::array<std::uint32_t, 4> data{(sw - 1) | ((sh - 1) << 16), 0, 0, 0};
            c->limits.push_back(buffer(wgpu::BufferUsage::Uniform, sizeof(data), data.data(), "Picture behind glass"));
            c->steps[i] = group(mipLayout, {bind(1, c->levels[i - 1]), bind(2, c->limits.back())});
        }
        return c;
    }

    ViewImages viewImages(const Camera& view, wgpu::Extent3D extent, const Image& sceneDepth,
                          const TemporalBuffers& history, bool allowMirror = true,
                          std::uint64_t extra = UINT64_MAX) const {
        ViewImages v;
        v.temporal = history;
        v.hdr = image(extent, HDR, ATTACH, "Camera light", 1, view.samples);
        v.motion = image(extent, HDR, ATTACH, "Camera motion", 1, view.samples);
        v.depth = sceneDepth;
        if (view.copyLayout)
            v.colour = sceneColour(view, extent, v.hdr, v.motion, v.depth);
        for (auto& buffer : v.history)
            buffer = image(extent, HDR, ATTACH, "Picture history");
        for (auto& own : v.frames)
            own = buffer(wgpu::BufferUsage::Uniform, sizeof(detail::Constants), nullptr, "Frame constants");
        completeView(view, extent, v, allowMirror, extra);
        return v;
    }

    void bindResolve(const Camera& view, ViewImages& v) const {
        if (field.program.enabled())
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
            v.reflect = reflect.images(v.hdr.view, v.motion.view, v.history, extent.width, extent.height,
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
                for (unsigned i = 0; i < 2; ++i)
                    v.colour->travel[i][2] = {sceneGeneration, noOcclusion,
                                              shadingGroup(sun, noOcclusion, v.colour->image.view, v.history[i].view)};
            }
        }
    }

    // What a render target holds without the blur of scattered light.
    std::uint64_t targetImages(std::size_t index) const {
        const auto& item = display.items[index];
        const auto mirror = item.scene.reflect.radiance.texture
                                ? detail::mirrorBytes(item.shape.width, item.shape.height, camera.samples, temporalMirror) : 0;
        return targetBytes(item.shape, camera.samples, profile.screenReflections) + item.scene.temporal.bytes +
               item.scene.reflect.extraBytes + mirror;
    }
    // The blur of a render target counts against what all of them may hold. Without room it draws the edge.
    bool scatterFits(unsigned slot, unsigned w, unsigned h) const {
        if (!slot || scatter.fits(slot, w, h))
            return true;
        std::uint64_t bytes = detail::scatterBytes(w, h, camera.samples);
        for (unsigned i = 0; i < display.items.size(); ++i)
            bytes += targetImages(i) + (1 + i == slot ? 0 : scatter.bytes(1 + i));
        return bytes <= maxTargetBytes;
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
    std::vector<ViewBudget> shareBudget(std::span<const RenderTarget> list) const {
        const bool reflections = reflect.ready() && profile.screenReflections;
        auto available = validateTargetMemory(list, camera.samples, reflections);
        std::vector<ViewBudget> shares(list.size());
        // Make room for a lock on every view first. Spend only the surplus on
        // higher-resolution histories, in target order, before creating any resources.
        if (profile.temporalScale != TemporalScale::off) {
            for (std::size_t i = 0; i < list.size(); ++i) {
                const auto& t = list[i];
                shares[i].history =
                    detail::temporalBytes(TemporalHistory::output, t.width, t.height, historyLimit(), available);
                available -= 2 * shares[i].history;
            }
            for (std::size_t i = 0; i < list.size(); ++i) {
                available += 2 * shares[i].history;
                shares[i].history = detailBytes(list[i].width, list[i].height, available);
                available -= 2 * shares[i].history;
            }
        }
        // Keep every compact mirror that already fits. Only the remaining budget
        // may be spent on combining the surface and mirror passes.
        if (mirrorFrame && reflections) {
            for (std::size_t i = 0; i < list.size(); ++i) {
                const auto& t = list[i];
                const auto bytes = detail::mirrorBytes(t.width, t.height, camera.samples, temporalMirror);
                if (bytes <= available && detail::canMirror(t.width, t.height, camera.samples, temporalMirror)) {
                    shares[i].mirror = true;
                    available -= bytes;
                }
            }
            for (std::size_t i = 0; i < list.size(); ++i) {
                shares[i].extra = available;
                if (shares[i].mirror)
                    available -= mirrorGrowth({list[i].width, list[i].height, 1}, camera.samples, available);
            }
        }
        return shares;
    }

    void configureTargets(std::span<const RenderTarget> list) {
        requireFixedMaps();
        wgpu::Limits supported;
        if (gpu.GetLimits(&supported) != wgpu::Status::Success)
            throw std::runtime_error("WebGPU device limits unavailable");
        detail::validateTargets(list, materials.size(), supported.maxTextureDimension2D);
        for (const auto& target : list)
            fog.validateExtent(target.width, target.height);
        const auto budgets = shareBudget(list);
        if (display.recorded > 0)
            throw std::logic_error("Draw or present the window before changing render targets");
        if (!list.empty() && bent)
            throw std::logic_error("Display targets require Quality::computeBend = false");
        if (std::ranges::equal(list, display.items, {}, {}, &DisplayTarget::shape))
            return;
        // Build the replacement first, so a missing shader keeps the current set.
        DisplayTargets next;
        std::vector<wgpu::TextureView> feeds;
        if (!list.empty()) {
            if (!overlay)
                createOverlay();
            const wgpu::TextureFormat decoded = wgpu::TextureFormat::BGRA8UnormSrgb;
            auto encoder = gpu.CreateCommandEncoder();
            for (const auto& shape : list) {
                const wgpu::Extent3D extent{shape.width, shape.height, 1};
                const wgpu::TextureDescriptor desc{.label = "HDR display target",
                                                   .usage = ATTACH,
                                                   .dimension = wgpu::TextureDimension::e2D,
                                                   .size = extent,
                                                   .format = OUTPUT,
                                                   .viewFormatCount = 1,
                                                   .viewFormats = &decoded};
                DisplayTarget target;
                target.shape = shape;
                target.texture = gpu.CreateTexture(&desc);
                target.view = target.texture.CreateView();
                const wgpu::TextureViewDescriptor albedo{.format = decoded};
                target.albedo = target.texture.CreateView(&albedo);
                const auto& share = budgets[next.items.size()];
                target.scene = viewImages(camera, extent, image(extent, DEPTH, ATTACH, "Camera depth", 1, camera.samples),
                                          makeHistory(extent, share.history), share.mirror, share.extra);
                // Opaque black until the first view, so monitors never read undefined alpha.
                auto color = attachment(target.view);
                color.clearValue = {0, 0, 0, 1};
                const wgpu::RenderPassDescriptor clear{.label = "HDR display target clear",
                                                       .colorAttachmentCount = 1,
                                                       .colorAttachments = &color};
                beginPass(encoder, clear).End();
                feeds.push_back(target.view);
                next.items.push_back(std::move(target));
            }
            ScenePass::submit(encoder);
            next.rendered.assign(list.size(), 0);
            next.monitor = monitorMaterials(next.items);
        }
        if (overlay)
            overlay->pass.setFeeds(feeds);
        for (unsigned i = 1; i < webgpu::OutputPass::SLOTS; ++i) {
            track.forget(i);
            if (mapping.ready())
                mapping.release(i);
            if (focus.ready())
                focus.release(i);
            if (occlusion.ready())
                occlusion.release(i);
            if (fog.ready())
                fog.release(i);
            if (openSky.ready())
                openSky.release(i);
            if (falling.ready())
                falling.release(i);
            scatter.release(i);
        }
        std::swap(display, next);
        // Release large attachments now instead of at the next garbage collection.
        for (const auto& old : next.items)
            old.destroy();
    }

    // Count window frames once, regardless of how many targets were drawn for the HUD.
    void checkDisplay() {
        if (request.hdr == Hdr::available && ++checks == 30) {
            checks = 0;
            evaluate();
        }
    }

    void presentTargets(const Hud& hud, glm::vec4 clear) {
        validateLighting({.clear = clear});
        requireFixedMaps();
        if (!overlay)
            createOverlay();
        // A rejected HUD leaves the recorded views ready for another present.
        detail::checkHud(hud.quads(), modes, display.rendered, formats, sourceFormats());
        checkDisplay();
        beside = false;
        const auto output = acquire();
        if (!output) {
            display.recorded = 0;
            return;
        }
        webgpu::PassTimer::Submission timed(timing);
        auto encoder = gpu.CreateCommandEncoder();
        const wgpu::Color background{clear.r, clear.g, clear.b, clear.a};
        if (hdrActive)
            overlay->pass.enableHdr();
        overlay->pass.encode(queue, encoder, output.CreateView(), size, hud.quads(), modes, sceneViews,
                             &background, hud.glyphSheet(), hdrActive);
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
        const auto expected = detail::temporalViewport(packet.temporal.scale, target.shape.width, target.shape.height);
        if (packet.view.screen.x != float(expected.width) || packet.view.screen.y != float(expected.height))
            throw std::invalid_argument("Prepare the view at its render target size");
        if (display.recorded >= 4 * maxTargets)
            throw std::logic_error("Present before recording more views");
        return &target;
    }

    // Each view is one submission. Queue writes to the shared frame, instance
    // and light buffers stay ordered with it, so views need no extra copies.
    std::set<int> layersMade;   // Of PictureLayer, whose programs were all there in some frame.
    PictureLayer lastLayer{};   // In the last picture.
    bool record(const Packet& packet, const Lighting& lights, const Effects& asked, FrameStats::Totals* stats) {
        watch.errors();
        if (const auto& stopped = watch.lost(adapterName()))
            throw DeviceLost(*stopped);
        // The finished picture stays until the browser has compiled what draws a layer.
        const int wanted = asked.finish.debug;
        auto effects = asked;
        if (wanted > Finish::layers && !repeatable && !layersMade.contains(wanted))
            effects.finish.debug = 0;
        lastLayer = PictureLayer(effects.finish.debug);
        layer = {};
        std::vector<detail::FieldDispatch> schedule;
        if (field.program.graph)
            schedule = detail::fieldSchedule(field.program, packet.field);
        auto* snapshot = field.copies.available(packet.field.copy.tag);
        const bool useCustom = effects.resolve.enabled;
        auto* const target = select(packet);
        auto& images = target ? target->scene : camera.window;
        if (!target)
            checkDisplay();
        // The output pass takes over the display mapping for automatic exposure and an HDR canvas.
        const bool automatic = effects.exposure.mode == ExposureMode::automatic;
        chosen = packet.ranges;
        const bool pyramid = detail::pyramidBloom(effects.finish); // Validated: needs the output pass.
        const bool defocused = focus.ready() && detail::defocuses(effects); // It requires the output pass.
        const bool raining = falling.ready() && packet.weather.drops.count > 0;
        const bool linear = mapping.ready() && (raining || automatic || (!target && hdrActive) || pyramid || defocused || detail::sharpens(effects.finish));
        const unsigned outputSlot = target ? 1 + packet.target : 0;
        const unsigned viewWidth = target ? target->shape.width : size.width;
        const unsigned viewHeight = target ? target->shape.height : size.height;
        Lighting exposed = lights;
        wgpu::TextureView linearTarget;
        float historyScale = 1;
        if (mapping.ready()) {
            // Every frame of the view, so the history scale stays current across paths.
            mapping.poll([&](unsigned at, std::uint32_t generation, const ExposureReading& reading) {
                track.read(at, generation, reading);
            });
            exposed.exposure = track.begin(outputSlot, lights.exposure, packet.hostCut, automatic);
            historyScale = track.historyScale(outputSlot, exposed.exposure);
        }
        auto uniforms = detail::constants(packet, exposed, effects, sun.resolution, skin.firstDraw());
        uniforms.temporal.x = std::min(uniforms.temporal.x, packet.memory);
        if (defocused)
            uniforms.optics.y = 0; // The resolve then draws the motion streaks alone.
        if (packet.temporal.scale != TemporalScale::off) {
            const bool entering = packet.temporal.splitCoverage && packet.unchangedSurfaces;
            const float historyMode = packet.accumulate ? 28.f : entering ? 20.f : 12.f;
            uniforms.finishBloom.w += images.temporal.supersampled ? historyMode : 4.f;
            if (packet.resetDetail)
                uniforms.temporal.x = 0.f;
            uniforms.reserved[2].z = float(viewWidth);
            uniforms.reserved[2].w = float(viewHeight);
        }
        uniforms.direction.w = float(packet.shadeOffset);
        if (packet.patchOffset)
            uniforms.bounce.w = -float(packet.patchOffset);
        if (packet.diffuseOffset)
            uniforms.bounce.w = -float(diffuseBegin / 4);
        checkMaps();
        // Reject CPU tail revisions and unsupported packing before acquiring.
        const auto skinning = skins.profile(effects.packedMotion, effects.firstPackedDraw);
        if (skinning.count)
            (void)skin.bindPose();
        wgpu::TextureView output;
        if (target) {
            output = target->view;
        } else {
            const auto surfaceImage = acquire();
            if (!surfaceImage) {
                display.recorded = 0;
                return false;
            }
            output = surfaceImage.CreateView();
        }
        // Which program draws a surface, with and without its lobes.
        const detail::LobeRoute route = effects.disableLobes ? detail::LobeRoute{} : detail::LobeRoute{lobeProgram, lobedHosts};
        // Smooth light at a few points of the picture instead of at every pixel. It needs the depth first.
        const auto occlude = detail::supportedOcclusion(effects.ambientOcclusion, packet.diffuseField != 0);
        LightPointState atPoints;
        if (effects.lightPoints == LightPoints::automatic && lightPoints.ready(camera.samples) && camera.depth &&
            !effects.jointFiltering && effects.finish.debug != Finish::layers) {
            atPoints.probes = packet.diffuseField != 0;
            atPoints.occlusion = occlude.enabled && occlusion.ready() &&
                                 (occlude.quality != OcclusionQuality::traced ||
                                  detail::pointsCarryRays(packet.temporal.width, packet.temporal.height)) &&
                                 depthHolds(packet.opaque, packet.instances, route, target != nullptr);
            if ((atPoints.probes || atPoints.occlusion) &&
                !reserveLight(pointsBegin + detail::pointLayout(packet.temporal.width, packet.temporal.height).bytes()))
                atPoints = {};
        }
        const bool points = atPoints.probes || atPoints.occlusion;
        // The shade of the view lies behind its light points.
        const auto contactBegin = pointsBegin + (points ? detail::pointLayout(packet.temporal.width, packet.temporal.height).bytes() : 0);
        auto touching = contacts.ready(camera.samples) && camera.depth ? detail::contactShown(effects, uniforms, packet.shadowWords)
                                                                     : detail::ContactLights{};
        const auto fits = [&](bool lamps) {
            return reserveLight(contactBegin + detail::contactBytes(packet.temporal.width, packet.temporal.height, lamps));
        };
        // Where the buffer cannot hold those of lamps, the sun keeps its own.
        touching.lamps = touching.lamps && fits(true);
        touching.sun = touching.sun && (touching.lamps || fits(false));
        const bool contact = touching.any();
        const auto contactPlan = contact ? detail::contactView(uniforms, effects, touching, packet.lightWords, packet.shadowWords,
                                                               packet.temporal.width, packet.temporal.height, reverse,
                                                               unsigned(contactBegin / 4))
                                         : detail::ContactPlan{};
        lastContact = contact;
        lastContactLamps = contactPlan.count - unsigned(contactPlan.sun);
        Submission submission(*this);
        const bool opened = openSky.ready() && effects.openSky.enabled();
        if (localData) {
            detail::configurePhotometry(uniforms, effects, hasEnvironment || opened, packet.hasLocalLights(),
                                        packet.reconstructSpots, lobeProgram >= 0 && detail::anyHair(scene, detail::LobeRoute{lobeProgram, lobedHosts}));
            if (packet.plainSpots)
                uniforms.reserved[0].x = 2;
            if (opened) {
                const glm::uvec2 pixels{packet.temporal.width, packet.temporal.height};
                auto drawn = uniforms; // With the direction of depth that draws.
                if (reverse)
                    detail::reverseDepth(drawn, packet.clipPlanes);
                openSky.plan(outputSlot, effects.openSky, packet.camera,
                             {.size = pixels, .jitter = glm::vec2(uniforms.jitter) * glm::vec2(pixels), .gain = uniforms.reserved[1].x,
                              .dim = effects.environmentScale, .ambient = exposed.ambient, .fog = effects.fog.ambientScale, .cut = packet.effectCut,
                              .depth = detail::cloudDepth(drawn.vp, packet.camera.eye, packet.camera.forward), .many = camera.samples == 4});
                // The atlas holds light times a scale of its own.
                uniforms.reserved[0].w = effects.environmentScale / openSky.scale();
            }
            uniforms.radiance.w = detail::layerWord(lights, packet.layeredLamps);
            if (alternate)
                uniforms.reserved[3].w = 1;
            else if (widths && camera.samples == 1 && packet.temporal.scale != TemporalScale::off)
                uniforms.reserved[3].w = packet.temporal.splitCoverage ? -1.f : -2.f;
            if (atmosphere.view)
                detail::configureAtmosphere(uniforms, effects);
            const auto prefix = packet.diffuseOffset ? packet.diffuseOffset : packet.lightWords.size();
            queue.WriteBuffer(localData, 0, packet.lightWords.data(), prefix * 4);
            if (packet.diffuseOffset) {
                const auto grid = packet.lightWords.subspan(prefix);
                queue.WriteBuffer(localData, diffuseBegin, grid.data(), grid.size_bytes());
                if (!packet.diffuseUpload.empty())
                    queue.WriteBuffer(localData, packet.diffuseDestination, packet.diffuseUpload.data(), packet.diffuseUpload.size_bytes());
            }
        }
        if (packet.bend.count)
            (void)skin.bindPose();
        for (const auto& range : skin.ranges())
            queue.WriteBuffer(vertices, range.offset, range.bytes.data(), range.bytes.size());
        if (reverse)
            detail::reverseDepth(uniforms, packet.clipPlanes);
        if (pageTable)
            uniforms.reserved[2].x = 1;
        detail::OutputFrame finalPass{};
        // The history holds the picture already unless a display effect, the sky, a caller's program or
        // thin draws over it change what is shown.
        const bool kept = linear && !raining && !defocused && !atmosphere.view && !field.program.enabled() && !useCustom &&
                          (thin.features.empty() || packet.temporal.scale == TemporalScale::off) &&
                          detail::showsHistory(uniforms);
        if (linear) {
            if (!kept)
                linearTarget = mapping.prepare(outputSlot, viewWidth, viewHeight);
            mapping.read(queue, outputSlot, kept ? images.history[images.write].view : linearTarget, viewWidth, viewHeight,
                         pyramid);
            const auto pre = exposed.exposure;
            // Positive while adapting: the resolve then extracts bloom at the displayed gain.
            uniforms.temporal.w = automatic && !packet.hostCut ? historyScale : -historyScale;
            const bool hdrView = !target && hdrActive;
            finalPass = detail::outputFrame(effects.exposure,
                                            {uniforms.finishTone, detail::finishEnabled(effects.finish),
                                             pyramid ? .25f * effects.finish.bloom : 0.f, effects.finish.sharpen},
                                            pre, packet.hostCut, outputSlot, viewWidth, viewHeight, hdrView,
                                            hdrView ? state.peak / state.paperWhite : 1.f, 1.f,
                                            track.views[outputSlot].frames, kept);
        }
        const bool accumulate = packet.view.sampling == render::Sampling::temporal;
        // Rays start at the points after the camera pass and keep a history. The horizon needs neither.
        const bool raysAtPoints = atPoints.occlusion && occlude.quality == OcclusionQuality::traced;
        const bool shadeAtPoints = atPoints.occlusion && !raysAtPoints;
        if (shadeAtPoints) {
            // Nothing from the frames before, so their fields can go.
            if (occlusion.bytes(outputSlot))
                occlusion.release(outputSlot);
            uniforms.occlusion = detail::pointOcclusion(occlude.strength, unsigned(pointsBegin / 4),
                                                        packet.temporal.width, packet.temporal.height);
        } else if (occlusion.ready())
            uniforms.occlusion = occlusion.prepare(
                outputSlot, packet.temporal.width, packet.temporal.height, occlude,
                packet.effectCut || (target && !display.rendered[packet.target]), packet.view.reset,
                detail::occlusionCamera(packet.view.inverseVP, glm::vec3(packet.view.eyeTime)), accumulate);
        const bool occluding = !shadeAtPoints && occlusion.ready() && occlusion.running();
        const bool reflections = reflect.ready() && profile.screenReflections && effects.reflections > 0 &&
                                 effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
        if (reflections) {
            if (packet.mirror.index != UINT32_MAX) {
                const auto mirrored = detail::mirrorConstants(uniforms, packet.mirror, images.reflect.source,
                                                               packet.effectCut);
                queue.WriteBuffer(mirrorFrame, 0, &mirrored, sizeof(mirrored));
            }
            auto surface = uniforms;
            detail::enableReflections(surface, effects.screenReflections);
            surface.occlusion.y = -1.f;
            queue.WriteBuffer(surfaceFrame, 0, &surface, sizeof(surface));
            detail::enableReflections(uniforms, effects.screenReflections, packet.mirror.moving);
        }
        writeFrame(std::as_bytes(std::span(&uniforms, 1)), packet.instances);
        // The resolve reads its own copy, one for each history. The next frame can then write the shared
        // constants and start while this resolve still runs.
        for (unsigned i = 0; i < 2; ++i)
            if (i == images.write || !thin.features.empty()) // The foreground composite binds the other group.
                queue.WriteBuffer(images.frames[i], 0, &uniforms, sizeof(uniforms));
        webgpu::PassTimer::Submission timed(timing);
        auto encoder = gpu.CreateCommandEncoder();
        const auto weather = packet.weather.beside(effects.openSky, opened ? openSky.carried() : 0);
        const bool misty = falling.ready() && weather.misty;
        const bool fogged = fog.ready() && (effects.fog.enabled() || misty) && effects.measurement != Measurement::illuminance &&
                            effects.finish.debug != Finish::layers;
        const glm::uvec2 viewSize{packet.temporal.width, packet.temporal.height};
        if (opened != skyLit) {
            skyLit = opened;
            bindScene();
        }
        if (opened) {
            openSky.encode(queue, encoder);
            if (packet.distantWord) { // Before any pass reads the probes.
                const auto at = diffuseBegin + 4ull * (packet.distantWord - packet.diffuseOffset);
                const float scale = uniforms.reserved[0].w;
                queue.WriteBuffer(localData, at + 4 * packet.distantScale, &scale, sizeof(scale));
                encoder.CopyBufferToBuffer(openSky.shares(), 0, localData, at, 64);
            }
        }
        webgpu::VolumePass::Inputs gas;
        smoke.jobs.clear();
        if (packet.volumes && !packet.volumes->empty()) {
            // The gas moves on in any case. It draws unless the view shows something else than light.
            const bool shown = effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
            packet.volumes->frame(smoke,
                                  detail::volumeScene(uniforms, packet.camera, {packet.temporal.width, packet.temporal.height}, camera.samples,
                                                      exposed.ambient + (hasEnvironment ? fogSky * effects.environmentScale : glm::vec3(0)),
                                                      fogged, shown, packet.volumes->reduced()),
                                  packet.lamps);
            if (!volumes.reserve(queue, smoke, *packet.volumes)) {
                smoke.jobs.clear();
                packet.volumes->shrink("The browser has no graphics memory left for more cells");
            }
        }
        if (!smoke.jobs.empty()) {
            gas = {.frame = frame, .lights = localData, .pageTable = pageTable, .sunMap = sun.normals.view, .pageCompare = pageCompare};
            if (pageTable) {
                const wgpu::TextureViewDescriptor array{.dimension = wgpu::TextureViewDimension::e2DArray};
                gas.pageAtlas = pageDepth.texture.CreateView(&array);
            }
            if (opened)
                gas.clouds = openSky.shadow();
            volumes.step(queue, encoder, smoke, gas);
            if (opened)
                volumes.around(encoder, smoke, openSky.shares(), webgpu::OpenSkyPass::EVERYWHERE);
        }
        const bool picking = packet.store && packet.picked.active(), culling = packet.hidden.active();
        // Draw every object, for a view without lists of its own.
        const auto leave = [&] {
            collected.now.leave();
            packet.hidden.enter(hidden::NONE);
        };
        leave();
        const glm::uvec2 pixels{packet.temporal.width, packet.temporal.height};
        pyramid::Seen seen;
        if (picking || culling)
            seen = farthest.begin(queue, outputSlot, pixels, reverse, uniforms.vp, packet.view.reset);
        showing = {};
        if (hiding.ready())
            hiding.collect();
        if (culling) {
            hiding.begin(queue, outputSlot, packet.hidden, uniforms.vp, pixels, reverse, seen, farthest.texels(outputSlot));
            showing = {&packet.hidden, hiding.listed(), hiding.counted(), hiding.arguments()};
        }
        collected.bins = picking ? unsigned(packet.picked.parts[clusters::PICTURE].bins.size()) : 0;
        if (picking) {
            auto& all = *clusterFrame;
            all.views[clusters::Lists::CAMERA] = {uniforms.vp, glm::vec2(pixels)};
            for (std::size_t i = 0; i < packet.changes.size(); ++i)
                for (const bool movers : {false, true})
                    if (const auto view = clusters::Lists::page(i, movers); view < clusters::VIEWS)
                        all.views[view] = {packet.changes[i].matrix, glm::vec2(float(packet.shadowWords.front()))};
            if (picks.begin(queue, outputSlot, *packet.store, packet.picked, all, pixels, camera.samples, reverse, seen, farthest.texels(outputSlot), instances))
                bindCollected(picks.drawnClusters(), picks.words(), picks.triangles(), picks.arguments());
        } else if (packet.feed) {
            picks.feed(queue, *packet.feed);
        }
        // What the next draws of the camera take from the clusters.
        const auto view = [&](clusters::Current::Rounds rounds) {
            if (picking)
                collected.now.enter(packet.picked, clusters::Lists::CAMERA, scene.draws.size(), rounds);
            using enum clusters::Current::Rounds;
            packet.hidden.enter(rounds == first ? hidden::FIRST : rounds == second ? hidden::SECOND : hidden::BOTH);
        };
        unsigned fieldRead = field.read;
        if (field.program.enabled()) {
            const auto postFrame =
                detail::fieldResolve(uniforms, packet.field, field.program, exposed.ambient);
            queue.WriteBuffer(field.uniforms, 0, &postFrame, sizeof(postFrame));
            fieldRead = encodeField(encoder, packet.field, schedule);
            if (snapshot)
                snapshot->encode(gpu, encoder, field.states[fieldRead], packet.field.copy);
        } else if (useCustom) {
            const auto postFrame = detail::customResolve(uniforms, effects.resolve, exposed.ambient);
            queue.WriteBuffer(extension.uniforms, 0, &postFrame, sizeof(postFrame));
        }
        if (packet.diffuseOffset && !packet.diffuseReuse)
            solveDiffuse(encoder, packet.diffuseCells, packet.diffuseWide, packet.diffuseField);
        // An unchanged still pose records nothing. The views of one window frame share the pose the
        // first of them wrote. A window that starts again poses once more, because it shows no motion
        // then. A render target that starts again beside a window must not take the motion from it.
        if (skinning.count) {
            if (!display.recorded || (!target && packet.view.reset))
                (void)skins.encode(queue, encoder, vertices, skin.offset(), skinning,
                                   packet.view.reset && !(target && beside), target != nullptr, packet.pose);
        } else if (packet.bend.count)
            bends.encode(queue, encoder, vertices, 0, skin.offset(), packet.bend);
        if (pageTable)
            updatePages(encoder, packet, uniforms.temporal.z, uniforms.eyeTime.w, effects.disableLobes ? -1 : lobeProgram, outputSlot);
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
                .depthStoreOp = keepDepth || (occluding && z.Get() == images.depth.view.Get()) ? wgpu::StoreOp::Store
                                                                                          : wgpu::StoreOp::Discard,
                .depthClearValue = reverse && (z.Get() == images.depth.view.Get() ||
                                               z.Get() == images.reflect.depth.view.Get()) ? 0.f : 1.f};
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
        const bool clear = opened && effects.measurement != Measurement::illuminance && effects.finish.debug != Finish::layers;
        const bool wetted = falling.ready() && packet.weather.ground;
        const auto shade = opened ? openSky.shadow() : wgpu::Buffer{};
        const auto airs = detail::airTable(fogged ? fog.froxelBytes(viewSize) : 0, {clear ? detail::airFarBytes : 0, shade ? detail::cloudShadowBytes : 0,
                                                                                        falling.ready() && packet.weather.shelter ? detail::shelterBytes : 0, wetted ? detail::groundBytes : 0, misty ? sizeof(detail::WeatherMediumFrame) : 0});
        if (air.begin(queue, airs, fogged))
            bindScene(); // The volume grew.
        if (shade)
            encoder.CopyBufferToBuffer(shade, 0, air.buffer(), 8ull * airs.at[std::size_t(detail::AirPart::clouds)], detail::cloudShadowBytes);
        if (falling.ready() && packet.weather.shelter)
            falling.shelter(queue, encoder, outputSlot, *packet.weather.shelter, uniforms.temporal.z, uniforms.eyeTime.w, [&](const wgpu::RenderPassEncoder& cmds) {
                cmds.SetBindGroup(0, group(pageBindings, {bind(0, falling.constants()), bind(1, instances), bind(2, wrap)}));
                leave();
                drawDepth(cmds, packet, packet.weather.shelter->draws, effects.disableLobes ? -1 : lobeProgram, packet.weather.shelter->ranges);
                view(clusters::Current::Rounds::both);
            });
        if (wetted || misty || (falling.ready() && packet.weather.shelter)) {
            auto work = weather;
            work.medium.air.more.w = fogged ? effects.fog.distance : 0.f;
            work.medium.ambient += glm::vec4(exposed.ambient + (hasEnvironment ? fogSky * effects.environmentScale : glm::vec3(0)), 0);
            falling.share(queue, encoder, outputSlot, air, airs, work, opened ? openSky.shares() : wgpu::Buffer{}, webgpu::OpenSkyPass::EVERYWHERE);
        }
        if (fog.ready()) {
            webgpu::FogPass::Inputs in{.frame = frame, .lights = localData, .pageTable = pageTable,
                                       .normals = sun.normals.view};
            if (pageTable) {
                const wgpu::TextureViewDescriptor array{.dimension = wgpu::TextureViewDimension::e2DArray};
                in.pageAtlas = pageDepth.texture.CreateView(&array);
                in.pageCompare = pageCompare;
            }
            in.ambient = exposed.ambient; // Surfaces add the environment to the ambient.
            if (hasEnvironment)
                in.ambient += fogSky * effects.environmentScale;
            in.gain = uniforms.reserved[1].x;
            in.cut = packet.effectCut;
            in.volume = air.buffer();
            in.parts = airs.bits;
            if (opened) {
                in.around = openSky.shares();
                in.aroundAt = webgpu::OpenSkyPass::FOG;
            }
            if (misty) {
                in.weather = weather.medium.air;
                in.weather.more.w = effects.fog.distance;
            }
            fog.encode(queue, encoder, outputSlot, fogged ? effects.fog : Fog{}, packet.camera, viewSize, in);
        }
        if (clear)
            openSky.farAir(queue, encoder, air.buffer(), airs);
        volumes.shine(encoder, smoke, gas);
        const bool pictured = (opened || (sky.ready() && !packet.camera.orthographic())) &&
                              effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
        const auto drawSky = [&](auto& cmds, bool mirrored) {
            if (opened)
                openSky.draw(cmds, camera.samples, reverse, mirrored);
            else
                sky.draw(cmds, reverse);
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
        const bool inspect = effects.finish.debug == Finish::layers;
        // Most frames use few of the camera program's parts. Their pipelines leave the others out.
        const auto parts = detail::cameraParts(uniforms, pageTable ? &packet.shadowWords : nullptr,
                                               packet.shadeOffset > 0, packet.generalLamps, packet.coated,
                                               air.lit(), packet.diffuseField != 0, wetted || misty, openSky.ready() || falling.ready());
        layer = {.parts = detail::layerParts(parts, wanted), .wait = repeatable, .hold = effects.finish.debug != wanted};
        const auto sidesOf = [&](std::span<const unsigned> ids) {
            Versions::Drawn drawn{};
            for (const auto id : ids)
                drawn[scene.materials[scene.draws[id].material].doubleSided] = true;
            return drawn;
        };
        const auto& cutouts = inspect ? maskedLayers : masked;
        const auto opaqueDraws = thin.partition(packet.opaque, inspect, scene);
        const bool canDepth = camera.depth && !inspect && !effects.jointFiltering;
        // A tile-based GPU always gains. Elsewhere a view full of triangles draws once.
        const std::span<const render::Draw> triangleDraws = packet.ranges.empty() ? scene.draws : packet.ranges;
        bool depthFirst = canDepth && (tiled || points || contact || picking || culling ||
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
            const auto* const shade = host.front->ready(frontParts, sidesOf(run));
            return depth ? shade : nullptr;
        };
        const detail::Holes cutOut(packet.instances, uniforms);
        const auto viewport = [&](auto& cmds) {
            if (packet.temporal.scale != TemporalScale::off)
                cmds.SetViewport(0, 0, float(packet.temporal.width), float(packet.temporal.height), 0, 1);
        };
        // The depth of every surface that has a program for it alone. A host surface that may cut holes has
        // none and draws once. The depth in front still hides it. Without `everyHost` only those that can shade
        // after it draw.
        // With `marks` nothing draws, and what would is marked there.
        const auto depthDraws = [&](auto& cmds, std::span<const unsigned> list, bool everyHost, std::vector<std::uint8_t>* marks = nullptr) {
            detail::splitShaders(list, scene, custom, route, [&](auto run, int shader) {
                const bool lobed = route.lobed(shader);
                const auto* const host = route.host(shader) >= 0 ? &camera.surfaces[size_t(route.host(shader))] : nullptr;
                const Sides *cut = camera.holes && !cutouts && !host ? &*camera.holes : nullptr,
                            *first = host ? &*host->depth : &*camera.depth;
                const auto emit = [&](std::span<const unsigned> part) {
                    if (host && !(everyHost ? hostDepth(part, shader) : hostFirst(part, shader) != nullptr))
                        return;
                    detail::drawOpaque(part, cutOut, cut, std::optional<const Sides*>{},
                                       [&](auto ids, const Sides* states) {
                                           if (states && !marks)
                                               draw(cmds, ids, *states);
                                           else if (states)
                                               for (const auto id : ids)
                                                   (*marks)[id] = 1;
                                       },
                                       nullptr, &first);
                };
                if (lobed)
                    detail::splitGlass(run, scene, [&](auto part, bool glass) {
                        if (!glass)
                            return emit(part);
                        if (marks) // It writes no depth in the reflection pass either.
                            for (const auto id : part)
                                (*marks)[id] = 1;
                    });
                else
                    emit(run);
            });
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
                                                                     .depthClearValue = reverse ? 0.f : 1.f};
            const wgpu::RenderPassDescriptor desc{.label = "Depth",
                                                  .colorAttachmentCount = colors.size(),
                                                  .colorAttachments = colors.data(),
                                                  .depthStencilAttachment = &depthTarget};
            auto cmds = beginPass(encoder, desc);
            cmds.SetBindGroup(0, shading);
            viewport(cmds);
            depthDraws(cmds, opaqueDraws, everyHost);
            cmds.End();
        };
        const bool rounds = picking || culling;
        bool depthDrawn = rounds; // Its depth is there already, from the clusters or the reflection pass.
        if (rounds) {
            // What stood in front a frame ago goes first. Behind its depth the graphics card looks again
            // for what it held back, so nothing that shows is missing.
            if (picking)
                picks.pick(encoder, outputSlot, clusters::PICTURE);
            view(clusters::Current::Rounds::first);
            depthPass(true, true);
            farthest.cover(encoder, outputSlot, images.depth.view, camera.samples);
            if (picking)
                picks.pickAgain(encoder, outputSlot);
            if (culling)
                hiding.look(encoder);
            view(clusters::Current::Rounds::second);
            if (picking || packet.hidden.looks())
                depthPass(false, true);
            view(clusters::Current::Rounds::both);
        }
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
                    // Surfaces that cannot reflect write their depth alone. The others run a program that
                    // ends before the light. Where their triangles are large, their depth goes first too, so
                    // that only the pixels in front run it.
                    receivers.ahead.assign(scene.draws.size(), 0);
                    depthDraws(cmds, packet.opaque, true, &receivers.ahead);
                    receivers.split(packet.opaque, packet.receivers);
                    const bool twice = tiled || ahead || detail::depthPays(receivers.behind, triangleDraws, packet.temporal.width,
                                                                           packet.temporal.height, detail::SURFACE_PAYS);
                    if (!ahead)
                        depthDraws(cmds, receivers.depth, true);
                    if (twice && !ahead)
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
                const bool same = canDepth && packet.captureFront() && packet.panes.empty() &&
                                  opaqueDraws.size() == packet.opaque.size() && !detail::anySeeing(packet.opaque, scene, seeing);
                pass("Reflection surfaces", sun.surface, images.hdr.view, images.motion.view, images.depth.view,
                     [&](auto& cmds) { front(cmds, 0, rounds); }, {0, 0, 0, 0}, same, rounds);
                // Light points stand for surfaces that have a depth program alone.
                depthDrawn = same && (!points || receivers.whole.empty());
                depthFirst |= depthDrawn;
            }
            if (packet.effectCut)
                reflection.frame = 0;
            const bool usable = reflection.source.usable(packet.effectCut, {viewWidth, viewHeight});
            auto c = detail::reflectionConstants(reflection.source, usable, effects.reflections, effects.screenReflections,
                                                 reflection.frame++,
                                                 {packet.temporal.width, packet.temporal.height,
                                                  viewWidth, viewHeight});
            c.march.w = float(webgpu::ReflectionPass::levels(viewWidth, viewHeight));
            if (wetted)
                detail::reflectWet(c);
            c.currentEye = {packet.camera.eye, packet.camera.orthographic() ? 1.f : 0.f};
            c.currentForward = {packet.camera.forward, accumulate ? 1.f : 0.f};
            if (packet.mirror.index != UINT32_MAX)
                detail::mirrorTrace(c, packet.mirror, uniforms, effects.reflections);
            reflect.reflect(queue, encoder, reflection, c, images.write, packet.temporal.width, packet.temporal.height);
            shading = cachedGroup(reflection.samples[0][readIndex], {}, reflection.reflected,
                                  camera.samples == 1 ? reflection.motion.view : wgpu::TextureView{});
        } else if (ao) {
            shading = occlusion.shading(outputSlot, sceneGeneration,
                                         [&](const wgpu::Buffer& field) { return shadingGroup(sun, field); });
        }
        // Glass shows a copy of the solid scene, and so do the surfaces of host shaders that look behind them.
        const bool blendedSee = detail::anySeeing(packet.transparent, scene, seeing);
        const bool sees = blendedSee || detail::anySeeing(packet.opaque, scene, seeing);
        const bool needColour = sees || (!effects.disableLobes && images.colour &&
                                         (detail::anyTransmissive(packet.opaque, scene, route) ||
                                          detail::anyTransmissive(packet.transparent, scene, route)));
        const bool scatters = images.colour && !effects.disableLobes && detail::anyScattering(packet.opaque, scene);
        const bool blurs = scatters && scatter.ready() && packedLobes && detail::scatterShown(effects) &&
                           scatterFits(outputSlot, viewWidth, viewHeight);
        lastScatter = blurs ? ScatterMode::blur
                      : images.colour && !effects.disableLobes &&
                              (detail::anyScattering(packet.opaque, scene, route) || detail::anyScattering(packet.transparent, scene, route))
                          ? ScatterMode::edge : ScatterMode::none;
        const auto plain = [&](auto& states, const Sides& general, std::span<const unsigned> ids) -> const Sides& {
            return states.lean ? states.lean->pick(parts, sidesOf(ids)) : general;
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
        lastPointBytes = points ? detail::pointLayout(packet.temporal.width, packet.temporal.height).bytes() : 0;
        // Occlusion and contact shadows need the depth of every surface, also of one that cannot shade after
        // it yet.
        if ((points || contact) && !depthDrawn)
            depthPass(true, atPoints.occlusion || contact);
        if (contact)
            contacts.encode(queue, encoder, outputSlot, camera.samples, images.depth.view, localData, contactPlan);
        if (points)
            lightPoints.encode(queue, encoder, outputSlot, camera.samples, images.depth.view, localData,
                               detail::pointFrame(uniforms.vp, glm::vec3(uniforms.eyeTime), packet.temporal.width,
                                                  packet.temporal.height, reverse, atPoints.probes ? diffuseBegin / 4 : 0,
                                                  unsigned(pointsBegin / 4), occlude, packet.shadeOffset),
                               {.probes = atPoints.probes, .occlusion = shadeAtPoints});
        const bool smoky = smoke.any();
        const bool cloudy = opened && pictured && openSky.marched();
        const bool split = needColour || blurs || smoky || cloudy;
        pass(split ? "Opaque" : "Opaque and transparent", shading, images.hdr.view, images.motion.view,
             images.depth.view,
             [&](auto& cmds) {
                 viewport(cmds);
                 if (depthFirst && !points && !contact && !depthDrawn)
                     depthDraws(cmds, opaqueDraws, false);
                 detail::splitShaders(opaqueDraws, scene, custom, route, [&](auto run, int shader) {
                     if (detail::seesBehind(seeing, route.host(shader))) { // What is glass too goes with the glass.
                         detail::holdLobes(run, scene, route.lobed(shader) ? &held : nullptr, nullptr,
                                           [&](auto ids) { heldSeeing.insert(heldSeeing.end(), ids.begin(), ids.end()); });
                         return;
                     }
                     if (shader >= 0) {
                         const auto index = size_t(shader);
                         auto& host = camera.surfaces[index];
                         const bool lobed = route.lobed(shader), own = route.host(shader) >= 0;
                         auto* const skin = blurs && !own ? &heldSkin : nullptr;
                         if (lobed && !inspect) {
                             const auto emit = [&](std::span<const unsigned> ids, bool glass) {
                                 const auto* const after = !depthFirst || glass ? nullptr
                                                           : own ? hostFirst(ids, shader) : host.front->ready(frontParts, sidesOf(ids));
                                 const Sides *const solid = after ? after : &host.opaque,
                                             *const cut = after && camera.holes && !cutouts && !own ? after : &host.opaque;
                                 detail::drawOpaque(ids, cutOut, solid, std::optional<const Sides*>(cut),
                                                    [&](auto some, const Sides* states) { draw(cmds, some, *states, nullptr, opaqueStats, true); });
                             };
                             detail::holdLobes(run, scene, needColour ? &held : nullptr, skin,
                                               [&](auto ids) { detail::splitGlass(ids, scene, emit); });
                             return;
                         }
                         // Where the pair above draws or is on its way, a version of this one would compile in vain.
                         const bool once = !depthFirst || !host.front || std::ranges::any_of(run, cutOut);
                         const auto& chosen = inspect ? hosts[index].layers.value()
                                              : once  ? plain(host, host.opaque, run)
                                                      : host.opaque;
                         const auto* const after = hostFirst(run, shader);
                         if (lobed && split)
                             detail::holdLobes(run, scene, needColour ? &held : nullptr, skin,
                                               [&](auto ids) { draw(cmds, ids, chosen, nullptr, opaqueStats, true); });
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
                     const Sides* const front = depthFirst ? &camera.front->pick(frontParts, sidesOf(run)) : nullptr;
                     detail::drawOpaque(
                         run, cutOut, depthFirst && camera.holes && !cutouts ? *front : solid(run), cutouts,
                         [&](auto ids, const Sides& states) { draw(cmds, ids, states, nullptr, opaqueStats); },
                         effects.jointFiltering ? &integrated.value() : nullptr,
                         front);
                 });
                 if (!thin.remainders.empty())
                     draw(cmds, thin.remainders, solid(thin.remainders), nullptr, opaqueStats, false, thin.background, &splitIndices);
                 if (!thin.features.empty() && packet.temporal.scale == TemporalScale::off) {
                     cmds.SetVertexBuffer(bakedLight ? BAKED + 1 : BAKED, widths);
                     draw(cmds, thin.features, camera.support, nullptr, opaqueStats, false, thin.foreground,
                          &splitIndices);
                 }
                 if (pictured)
                     drawSky(cmds, false);
                 if (fogged) // The background has no surface to carry the fog in front of it.
                     fog.background(cmds, reverse);
                 else if (misty)
                     falling.background(cmds, reverse);
                 if (!split)
                     transparentDraws(cmds);
             },
             {0, 0, 0, 0}, split, points || contact || depthDrawn);
        if (blurs) {
            scatter.reserve(outputSlot, {viewWidth, viewHeight, 1}, [&](wgpu::Extent3D extent, wgpu::TextureFormat format, unsigned levels, unsigned samples) {
                return image(extent, format, ATTACH, "Skin light", levels, samples);
            });
            scatter.encode(queue, encoder, outputSlot, images.hdr, images.motion, images.depth.view, packet.scatter,
                           uniforms.vp, {packet.temporal.width, packet.temporal.height}, [&](auto& cmds) {
                               cmds.SetBindGroup(0, shading);
                               // With light points every one of these has written its depth first.
                               const auto* const front = points ? scatteringFront->ready(frontParts, sidesOf(heldSkin)) : nullptr;
                               draw(cmds, heldSkin, front ? *front : scattering, nullptr, opaqueStats, true);
                           });
            heldSkin.clear();
        }
        if (cloudy) // Glass, blended surfaces and smoke come after it, in front of all clouds.
            openSky.over(encoder, shading, images.hdr.view, images.motion.view, images.depth.view, viewSize, camera.samples, reverse);
        webgpu::VolumePass::Scene behind;
        std::size_t gasDrawn = 0;
        if (smoky) {
            behind = {images.hdr.view, images.depth.view, air.lit() ? air.buffer() : wgpu::Buffer{},
                      {packet.temporal.width, packet.temporal.height}};
            volumes.open(smoke, behind);
            if (needColour && (!held.empty() || sees)) {
                // Fire behind glass must be in the picture that the glass bends.
                float nearest = std::numeric_limits<float>::max();
                const auto reach = [&](unsigned id) {
                    nearest = std::min(nearest, detail::drawDistance(scene, packet.instances, packet.camera, id));
                };
                std::ranges::for_each(held, reach);
                std::ranges::for_each(heldSeeing, reach);
                for (const auto id : packet.transparent)
                    if (detail::anySeeing(std::span(&id, 1), scene, seeing))
                        reach(id);
                while (gasDrawn < smoke.jobs.size() && smoke.jobs[gasDrawn].distance > nearest)
                    ++gasDrawn;
                volumes.draw(encoder, smoke, 0, gasDrawn, gas, behind);
            }
        }
        const auto copyScene = [&] {
            const bool travels = reflections && camera.pair;
            images.colour->encode(encoder, travels ? camera.pair : camera.copy, mipState,
                                  travels ? images.history[images.write].view : wgpu::TextureView{});
            if (sees)
                images.colour->measure(encoder, camera.distance);
        };
        if (needColour)
            copyScene();
        if (needColour || smoky || ((blurs || cloudy) && !packet.transparent.empty())) {
            // Transmissive surfaces see the copied opaque scene. Then blended surfaces draw over them.
            auto bindings = shading;
            wgpu::RenderPassEncoder cmds;
            // Glass and blended surfaces that look behind them see the solid ones that do so too, in a second copy.
            const bool twice = !heldSeeing.empty() && (!held.empty() || blendedSee ||
                                                 (!effects.disableLobes && detail::anyTransmissive(packet.transparent, scene, route)));
            const auto resume = [&] {
                if (cmds)
                    return;
                std::array colors{attachment(images.hdr.view, true), attachment(images.motion.view, true)};
                const wgpu::RenderPassDepthStencilAttachment depthTarget{.view = images.depth.view,
                                                                         .depthLoadOp = wgpu::LoadOp::Load,
                                                                         // Smoke, ambient occlusion and a second copy read it after this pass.
                                                                         .depthStoreOp = occluding || smoky || twice ? wgpu::StoreOp::Store
                                                                                                                     : wgpu::StoreOp::Discard,
                                                                         .depthClearValue = 0}; // Unused, but must be finite.
                const wgpu::RenderPassDescriptor desc{.label = needColour ? "Transmissive and transparent" : "Transparent",
                                                      .colorAttachmentCount = colors.size(),
                                                      .colorAttachments = colors.data(),
                                                      .depthStencilAttachment = &depthTarget};
                cmds = beginPass(encoder, desc);
                if (packet.temporal.scale != TemporalScale::off)
                    cmds.SetViewport(0, 0, float(packet.temporal.width), float(packet.temporal.height), 0, 1);
                cmds.SetBindGroup(0, bindings);
            };
            const auto pause = [&] {
                if (cmds)
                    cmds.End();
                cmds = nullptr;
            };
            if (needColour) {
                // The copy is a scene input. Keep the same AO read field as the opaque pass.
                const auto& copy = images.colour->image.view;
                const auto seeingGroup = [&] {
                    return cachedGroup(images.colour->seen[readIndex], copy, reflections ? reflection.reflected : wgpu::TextureView{},
                                       images.colour->distance.view);
                };
                if (!heldSeeing.empty()) {
                    bindings = seeingGroup();
                    resume();
                    detail::splitShaders(heldSeeing, scene, custom, route, [&](auto run, int shader) {
                        auto& host = camera.surfaces[size_t(shader)];
                        const auto& chosen = inspect ? hosts[size_t(shader)].layers.value() : plain(host, host.opaque, run);
                        layered(cmds, run, shader, [&](auto part) { draw(cmds, part, chosen, nullptr, opaqueStats, route.lobed(shader)); });
                    });
                    heldSeeing.clear();
                    if (twice) {
                        pause();
                        copyScene();
                    }
                }
                if (!held.empty()) {
                    const auto travelled = reflections ? images.history[images.write].view : wgpu::TextureView{};
                    bindings = sees ? cachedGroup(images.colour->glassSeen[images.write][readIndex], copy, travelled, images.colour->distance.view)
                               : reflections ? cachedGroup(images.colour->travel[images.write][readIndex], copy, travelled)
                                             : cachedGroup(images.colour->samples[readIndex], copy, {});
                    if (cmds)
                        cmds.SetBindGroup(0, bindings);
                    resume();
                    detail::splitShaders(held, scene, custom, route, [&](auto run, int shader) {
                        draw(cmds, run, inspect ? hosts[size_t(shader)].layers.value() : camera.surfaces[size_t(shader)].opaque,
                             nullptr, opaqueStats, true);
                    });
                    held.clear();
                }
                if (!packet.transparent.empty())
                    bindings = sees          ? seeingGroup()
                               : reflections ? cachedGroup(reflection.samples[1][readIndex], copy, reflection.reflected)
                                             : cachedGroup(images.colour->samples[readIndex], copy, {});
                if (cmds)
                    cmds.SetBindGroup(0, bindings);
            }
            if (smoky) {
                detail::interleave(packet.transparent, smoke, gasDrawn,
                                   [&](unsigned id) { return detail::drawDistance(scene, packet.instances, packet.camera, id); },
                                   [&](std::span<const unsigned> some) {
                                       resume();
                                       blendedSurfaces(cmds, some);
                                   },
                                   [&](std::size_t from, std::size_t to) {
                                       pause();
                                       volumes.draw(encoder, smoke, from, to, gas, behind);
                                   });
            } else {
                resume();
                transparentDraws(cmds);
            }
            pause();
        }
        if (occluding) {
            auto lens = detail::occlusionFrame(uniforms.vp, glm::vec3(uniforms.eyeTime),
                                               glm::vec2(uniforms.jitter.z, uniforms.jitter.w), packet.temporal.width,
                                               packet.temporal.height, occlude, occlusion.history(), occlusion.history(),
                                               unsigned(uniforms.temporal.y), reverse);
            if (occlude.quality == OcclusionQuality::traced) {
                lens.control.y = packet.lampMoved ? 5.f : 15.f; // The longest memory, as a stored count.
                lens.control.z = float(occlusion.frame());
                lens.depth.w = -uniforms.bounce.w; // The grid, as the camera pass finds it.
                if (raysAtPoints)
                    lens.eye.w = float(pointsBegin / 4);
            }
            occlusion.encode(queue, encoder, outputSlot, images.depth.view, images.motion.view,
                             lens, occlude, localData);
        }
        const auto& bindings = field.program.enabled() ? field.resolve[images.write][fieldRead]
                               : useCustom             ? extension.groups[images.write]
                                                       : images.resolve[images.write];
        pass("Temporal resolve", bindings, linear ? linearTarget : output,
             images.history[images.write].view, {},
             [&](auto& cmds) {
                 cmds.SetPipeline(useCustom ? extension.post : kept ? camera.postKept : linear ? camera.postLinear : camera.post);
                 if (linear)
                     cmds.SetBindGroup(1, mapping.viewState(outputSlot));
                 cmds.Draw(3);
             },
             {0, 0, 0, 0});
        if (!thin.features.empty() && packet.temporal.scale != TemporalScale::off) {
            // Recycle the now unused camera attachments at full output size.
            pass("Thin foreground", shading, images.hdr.view, images.motion.view, images.depth.view,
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
            cmds.SetBindGroup(0, images.resolve[1 - images.write]);
            cmds.Draw(3);
            cmds.End();
        }
        if (raining) {
            auto plan = packet.weather.drops;
            const float gain = uniforms.reserved[1].x;
            plan.frame.ambient = {exposed.ambient * gain, gain * (opened ? uniforms.reserved[0].w : effects.environmentScale)};
            for (unsigned i = 0; hasEnvironment && i < 4; ++i)
                plan.frame.around[i] = {skyAround[i], 0};
            webgpu::WeatherPass::Lights in{.frame = frame, .lights = localData, .pageTable = pageTable, .air = air.buffer(), .normals = sun.normals.view, .pageCompare = pageCompare};
            if (pageTable) {
                const wgpu::TextureViewDescriptor array{.dimension = wgpu::TextureViewDimension::e2DArray};
                in.pageAtlas = pageDepth.texture.CreateView(&array);
            }
            if (opened)
                in.around = openSky.shares();
            falling.drops(queue, encoder, plan, in, images.history[images.write].view, linearTarget);
        }
        if (defocused)
            focus.encode(queue, encoder, outputSlot,
                         detail::focusFrame(viewWidth, viewHeight, effects.finish.focusDistance, effects.finish.defocus,
                                            effects.finish.maxBlurPixels),
                         linearTarget, images.history[images.write].view);
        if (linear)
            mapping.encode(queue, encoder, finalPass, output, !target && hdrActive, track.generation(outputSlot));
        if (packet.outline.active()) {
            leave(); // A shape shows through what hides its object.
            const auto draws = [&](const wgpu::RenderPassEncoder& cmds, const wgpu::Buffer& page) {
                cmds.SetBindGroup(0, group(pageBindings, {bind(0, page), bind(1, instances), bind(2, wrap)}));
                for (const auto& run : packet.outline.runs) {
                    cmds.SetStencilReference(run.outline);
                    // Lobes change nothing in a shape, so their draws keep the stock program.
                    detail::splitShaders(std::span(packet.outline.draws).subspan(run.first, run.count), scene, !hosts.empty(),
                                         [&](auto ids, int shader) {
                                             bindPictures(cmds, shader);
                                             draw(cmds, ids, shader < 0 ? outlined : hosts[size_t(shader)].outlined);
                                         });
                }
            };
            outlines.encode(queue, encoder, packet.outline, uniforms.temporal.z, uniforms.eyeTime.w, {viewWidth, viewHeight},
                            largestView(), images.history[images.write].view, output, !target && hdrActive,
                            [&](wgpu::Extent3D extent, wgpu::TextureFormat format, unsigned samples) {
                                return image(extent, format, ATTACH, "Outline", 1, samples);
                            }, draws);
        }
        if (packet.debug.active())
            debugShapes.encode(queue, encoder, packet.debug, images.history[images.write].view, output, !target && hdrActive);
        if (!target && overlay && !overlay->quads.empty()) {
            if (hdrActive)
                overlay->pass.enableHdr();
            overlay->pass.encode(queue, encoder, output, size, overlay->quads, modes, sceneViews, nullptr,
                                 overlay->sheet, hdrActive);
        }
        if (!target && effects.lastPass) {
            const auto color = attachment(output, true);
            const wgpu::RenderPassDescriptor desc{.label = "Last pass", .colorAttachmentCount = 1, .colorAttachments = &color};
            auto pass = beginPass(encoder, desc);
            effects.lastPass->draw({.width = size.width, .height = size.height, .format = std::uint32_t(hdrActive ? HDR : OUTPUT), .hdr = hdrActive,
                                    .device = gpu.Get(), .queue = queue.Get(), .pass = pass.Get()});
            pass.End();
        }
        if (culling)
            hiding.close(queue, packet.hidden);
        showing = {}; // The shadow pages of the next frame draw every object.
        ScenePass::submit(encoder);
        timed.sent();
        field.read = fieldRead;
        if (snapshot)
            snapshot->submitted(packet.field.copy);
        if (linear)
            mapping.submitted();
        if (picking)
            picks.submitted();
        if (culling)
            hiding.submitted();
        submission.submitted();
        if (reflect.ready() && profile.screenReflections) {
            // The next trace prefilters this history only if it can use it.
            const bool shaded = effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
            reflection.source.store(packet.camera, uniforms.reserved[1].x, {viewWidth, viewHeight},
                                    !shaded || !reflections, packet.mirror);
        }
        if (layer.parts && !layer.missing)
            layersMade.insert(wanted);
        layer = {};
        skin.committed();
        skins.committed();
        lastHistoryBytes = images.temporal.bytes;
        lastSupersampled = images.temporal.supersampled;
        images.write = 1 - images.write;
        if (target) {
            display.rendered[packet.target] = 1;
            ++display.recorded;
        } else {
            display.recorded = 0;
            beside = true;
        }
        return true;
    }
};

Pipeline::Pipeline(render::Scene& scene, const Config& config, Quality quality)
    : impl_([&] {
          if (config.trackMemory)
              webgpu::Watch::followMemory();
          return std::make_unique<Impl>(scene, config, detail::prepareQuality(quality));
      }()),
      renderer(scene), width(config.width),
      height(config.height), bendSize(quality.computeBend ? impl_->skin.bindPose().size() : 0),
      photometric(quality.photometric) {
    outputPass = quality.outputPass;
    outlineSamples = quality.outlineSamples;
    patchesReserved = quality.indirectSurfaces;
    screenReflections = quality.screenReflections;
    bloomPyramid = quality.bloomPyramid;
    focusReserved = quality.focusBlur;
    if (quality.diffuseGrid)
        quality.diffuseDraws = impl_->diffuseDraws;
    initShadows(scene, quality);
    geometryAsked = quality.virtualGeometry != 0;
    geometryReason = impl_->clusterReason;
    if (impl_->clusterStore) {
        clusterStore = &*impl_->clusterStore;
    }
    cullingAsked = impl_->hiding.ready();
    if (!cullingAsked)
        cullingReason = impl_->cullingReason;
    if (quality.diffuseGrid && quality.environment)
        distantLight = detail::environmentLobes(*quality.environment);
    solidWidths = impl_->thin.solidFallback;
    radialWidths = impl_->thin.radialCoverage;
    stripWidths = std::ranges::find(impl_->thin.enabled, 1) != impl_->thin.enabled.end();
    renderer.output().motion.configure(impl_->moving, scene.draws.size());
    lobedHosts = impl_->lobedHosts;
}
Pipeline::~Pipeline() = default;
bool Pipeline::pollField(uint64_t tag, std::span<glm::vec4> destination) {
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
std::optional<std::uint64_t> Pipeline::localMemoryHeadroom() const noexcept {
    return std::nullopt;
}
unsigned Pipeline::compiling() const noexcept {
    return impl_->compiling();
}
bool Pipeline::raysReady() const { return false; }
bool Pipeline::tracing() const {
    return false;
}
void Pipeline::switchRaster() {
    impl_->switchRaster();
}
const clusters::Counts& Pipeline::geometryCounts(unsigned slot) const { return impl_->picks.last(slot); }
std::span<const clusters::Counts> Pipeline::geometryFinished(unsigned) const { return impl_->picks.finished(); }
const char* Pipeline::geometryWaits(unsigned, glm::uvec2, std::uint64_t, std::size_t, bool) { return impl_->wakeClusters(); }
bool Pipeline::geometryBegun() const { return true; } // Its buffers come with its programs.
const clusters::Room& Pipeline::geometryRoom() const { return impl_->picks.lists(); }
unsigned Pipeline::geometryHolds(std::size_t) { return impl_->picks.queue(); }
std::uint64_t Pipeline::geometryBytes() const { return impl_->picks.bytes() + impl_->farthest.bytes(); }
const char* Pipeline::cullingWaits() { return impl_->cullingWaits(); }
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
    detail::checkHud(hud.quads(), impl.modes, declared, impl.formats, impl.sourceFormats());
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
void Pipeline::resizePages(unsigned side) {
    impl_->resizePages(side);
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
    if (index >= items.size())
        return 0;
    return impl_->targetImages(index) + impl_->scatter.bytes(1 + index);
}
void Pipeline::chargeViewStorage(RasterStorage& storage) const noexcept {
    storage.histories += impl_->camera.window.temporal.bytes;
    storage.window += impl_->camera.window.reflect.extraBytes + impl_->scatter.bytes(0) +
                      impl_->outlines.bytes() + impl_->debugShapes.bytes();
    unsigned slot = 0;
    for (const auto& item : impl_->display.items)
        storage.targets += item.scene.temporal.bytes + item.scene.reflect.extraBytes + impl_->scatter.bytes(++slot);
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
bool Pipeline::submit(const Packet& packet, const Lighting& light, const Effects& effects,
                      FrameStats::Totals* stats) {
    if (!impl_->record(packet, light, effects, stats))
        return false;
    activeDiffuse = !packet.diffuseOffset ? DiffuseTechnique::off
                    : packet.diffuseField ? DiffuseTechnique::probes : DiffuseTechnique::surface;
    activePoints = impl_->lastPoints;
    activeContact = impl_->lastContact;
    activeRays = {};
    if (effects.rayShadows.enabled)
        activeRays.reason = "A browser cannot trace rays yet";
    activeContactLamps = impl_->lastContactLamps;
    activeScatter = impl_->lastScatter;
    activeLayer = impl_->lastLayer;
    activeDiffuseBytes = impl_->lastPointBytes;
    if (!impl_->smoke.jobs.empty())
        volumeLayer = impl_->smoke.layerScale;
    volumeStorage = impl_->volumes.ready() ? impl_->volumes.bytes() : 0;
    activeSky.bytes = impl_->openSky.memory();
    activeWeather.bytes = impl_->falling.memory();
    activeSky.lightAge = float(impl_->openSky.age());
    activeSky.cloudsComing = activeSky.asked != render::SkyTier::off && impl_->openSky.waits();
    if (const auto why = impl_->openSky.fault(); activeSky.cloudsComing && !why.empty())
        activeSky.cloudsComing = false, activeSky.reason = "Clouds cannot run here. " + why;
    return true;
}
} // namespace engine::gpu
