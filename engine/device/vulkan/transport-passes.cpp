// SPDX-License-Identifier: MIT
#include "transport-passes.hpp"
#include "debug-draw.hpp"
#include "weather-pass.hpp"
#include "../passes/contact-shadows.hpp"
#include "../passes/diffuse-light.hpp"
#include "../passes/light-buffer.hpp"
#include "../passes/light-points.hpp"
#include "../passes/submission.hpp"
#include "../passes/volume.hpp"
#include "../passes/weather.hpp"
#include "open-sky.hpp"
#include "hud.hpp"
#include "depth-pass.hpp"
#include "ray-shadow-pass.hpp"
#include "../passes/rays.hpp"
#include "ray-transport.hpp"
#include "skins.hpp"
#include "visibility.hpp"
#include "clusters.hpp"
#include "outline.hpp"
#include "../passes/outline.hpp"
#include "output.hpp"
#include "pages.hpp"
#include "instance-upload.hpp"
#include "pass-timing.hpp"
#ifdef ENGINE_STUDIO_BENCHMARK
#include "studio-timer.hpp"
#endif
#include "reflection.hpp"
#include "thin.hpp"
#include "material.hpp"
#include "lobes.hpp"
#include "scatter.hpp"
#include "terrain.hpp"
#include "field.hpp"
#include "../passes/visibility.hpp"
#include "../fog.hpp"
#include "../passes/stream.hpp"
#include "../passes/deform.hpp"
#include "../passes/material.hpp"
#include "../passes/frame-order.hpp"
#include "../passes/reflection.hpp"
#include "../passes/temporal.hpp"
#include "../passes/view-constants.hpp"
#include "../passes/view-plan.hpp"
#include "../passes/sky.hpp"
#include "../passes/sky-picture.hpp"
#include "../passes/ambient-occlusion.hpp"
#include "../passes/fog-volume.hpp"
#include "../passes/upscale-bridge.hpp"
#include "../passes/output.hpp"
#include "../passes/scatter.hpp"
#include "../passes/frame-imports.hpp"
#include "../../materials/sky.hpp"
#include "../../render/atmosphere.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numeric>
#include <optional>
#include <stdexcept>

namespace engine::gpu::vk {
namespace mx = passes::mixed;
namespace fo = passes::frame;
namespace tx = passes::transparency;
namespace mr = passes::material;
namespace po = passes::output;
namespace {
constexpr VkImageUsageFlags sampledTarget = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;

// Every mask writer clamps reactivity to 0.9 and transparency to 1.
// Set that maximum while the mask is attached. Later MAX blending cannot
// erase it. No sampled read, extra pass or per-volume shader is needed.
void reactiveGas(VkCommandBuffer cmd, const detail::VolumeFrame& frame, VkExtent2D extent) {
    VkClearAttachment mask{};
    mask.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    mask.colorAttachment = 2;
    mask.clearValue.color = {{.9f, 1.f, 0.f, 0.f}};
    passes::bridge::reactive(frame, {extent.width, extent.height}, passes::bridge::Coverage::clear,
                             [&](auto rect) {
                                 const VkClearRect area{{{int(rect[0]), int(rect[1])}, {rect[2], rect[3]}}, 0, 1};
                                 vkCmdClearAttachments(cmd, 1, &mask, 1, &area);
                             });
}

struct LightSurfaces {
    Image a, b, depth;
    Framebuffer frame;
    LightSurfaces(Context& context, VkExtent2D extent, VkRenderPass pass, VkFormat depthType,
                  VkSampleCountFlagBits samples, VkImageUsageFlags depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
        : a(context, extent, hdr, sampledTarget, VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, samples),
          b(context, extent, hdr, sampledTarget, VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, samples),
          depth(context, extent, depthType, depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT, 1, 1, samples),
          frame(framebuffer(context.device, pass, extent, std::array{a.view, b.view, depth.view})) {}
};

// Before a first resolve, the previous history still needs a defined sampled
// layout. A monitor material can also be visible before its first renderTo().
void clearSampled(VkCommandBuffer cmd, const Image& image, float alpha) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image.image;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &barrier);
    const VkClearColorValue black{{0, 0, 0, alpha}};
    vkCmdClearColorImage(cmd, image.image, barrier.newLayout, &black, 1, &barrier.subresourceRange);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = sampled;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &barrier);
}

unsigned maxExtent(const Context& context) {
    const auto& limits = context.properties.limits;
    return (std::min)({limits.maxImageDimension2D, limits.maxFramebufferWidth, limits.maxFramebufferHeight,
                       limits.maxViewportDimensions[0], limits.maxViewportDimensions[1]});
}

Buffer drawNumbers(Context& context, size_t count) {
    std::vector<uint32_t> ids((std::max)(count, size_t(1)));
    std::iota(ids.begin(), ids.end(), 0u);
    Buffer buffer(context, ids.size() * sizeof(uint32_t), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    buffer.write(ids.data(), size_t(buffer.size));
    return buffer;
}

// Each field starts with a uint2 lock per output pixel. Larger allocations
// also carry four half4 surface samples per pixel for the settled view.
struct DetailPair {
    std::array<Buffer, 2> fields;
    DetailPair() = default;
    DetailPair(Context& ctx, VkDeviceSize perField) {
        if (perField)
            for (auto& field : fields)
                field = Buffer(ctx, perField, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Placement::local);
    }
    VkDeviceSize bytes() const noexcept { return fields[0].size * 2; }
};
} // namespace

struct TransportPasses::State {
    static constexpr unsigned flights = Context::maxFlights;
    static constexpr uint64_t extraMemoryBudget = 48ull << 20;
    Context& context;
    PassTimer timing{context};
#ifdef ENGINE_STUDIO_BENCHMARK
    std::optional<StudioTimer> studio;
#endif
    Pages* pages;
    RayTransport* trace;
    std::filesystem::path directory;
    VkFormat depthType{};
    VkImageUsageFlags depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    VkSampleCountFlagBits samples;
    bool lit, reversed, split;
    std::array<Buffer, flights> constants, local, pendingStage;
    Buffer extraInstances;
    InstanceUploads uploads;
    Buffer numbers, air;
    Image environment, atmosphere, emptyReflection;
    glm::vec3 distant{0}; // The mean of Quality::environment, and its light from all around.
    std::array<glm::vec3, 4> around{};
    Sampler wrap, clamp;
    Pass sunPass, scenePass, depthPass, depthLoadPass, afterDepth, resumeScene, outputPass, feedPass;
    Pass windowOverlay, feedOverlay;
    mx::ContactPass<EffectContext> contacts;
    bool lastContact = false;
    unsigned lastContactLamps = 0;
    mx::Sequence cameraOrder;
    std::unique_ptr<RayShadowPass> rays;
    SetLayout sunBindings, sceneBindings, resolveBindings;
    Layout sunLayout, sceneLayout, resolveLayout, lobeLayout;
    std::vector<uint8_t> seeing, lobedHosts;
    tx::SceneCopy<EffectContext> copy;
    std::vector<Slot> copiedSlots; // Of the scene set, for a view with that copy.
    [[nodiscard]] std::uint64_t copyBytes(VkExtent2D size) const { return copy.bytes({size.width, size.height}, !seeing.empty()); }
    passes::scatter::ScatterPass<EffectContext> scatter;
    Pass skinPass; // Where the scene draws for it.
    ScatterMode scattering = ScatterMode::none;
    MaterialPass scatterSurface;
    std::vector<unsigned> solidDraws;
    tx::Lists late;
    std::unique_ptr<LightSurfaces> sun;
    Pool pool;
    std::array<VkDescriptorSet, flights> lightSets{}, sceneSets{};
    unsigned nextFlight = 0;
    uint64_t deformSerial = 0;
    passes::deform::Frame posing;
    uint64_t hudSerial = 0;
    uint64_t skySerial = 0;
    uint64_t weatherSerial = 0;
    using Sides = MaterialPass;
    Sides light, solids, blends;
    ClusterDraw gathered, gatheredDepth, gatheredCut, gatheredPoints, gatheredScatter;
    gpu::clusters::Current standing;
    std::vector<unsigned> own, stand; // Memory to sort a list in. See passes::GatheredDraws.
    std::optional<Sides> cutouts, integrated, alternate, invalidated, layers, maskedLayers;
    std::optional<Sides> depth, holes, pointSolids;
    Program resolve;
    passes::sky::PicturePass<EffectContext> skyPicture; // Quality::sky or the atmosphere for FSR.
    ThinGeometry& thin;
    ThinPass support;
    passes::occlusion::FieldPass<EffectContext> occlusion;
    Buffer noOcclusion; // Zeros, for a camera without a field and for rays without clouds.
    passes::lighting::PointPass<EffectContext> points;
    bool canPoint = false; // Quality::diffuseGrid or ambientOcclusion.
    detail::PointDepthCoverage depthCoverage;
    detail::ReceiverDraws receivers; // Of the capture for reflections.
    LightPointState lastPoints{};
    uint64_t lastPointBytes = 0;
    std::unique_ptr<DebugPass> debug;
    po::OutlinePass<EffectContext> outlines;
    std::unique_ptr<OutlineMarks> outlineMarks;
    passes::lighting::LightBuffer<EffectContext> lightBuffer; // Instead of `local` when there is bounce light.
    passes::lighting::BouncePass<EffectContext> bounce;
    Buffer clearSky; // What the solve reads without clouds.
    std::unique_ptr<OpenSkyPass> openSky;
    std::unique_ptr<WeatherPass> weather;
    passes::fog::VolumePass<EffectContext> fog;
    Buffer fogAir; // Its volume without Quality::openSky and Quality::weather.
    std::array<std::uint64_t, flights> boundAir{}; // The number of the air in each set of the scene, without them.
    std::unique_ptr<VolumePass> volumes;
    std::unique_ptr<ReflectionPass> reflections;
    struct UpscaleRecipe {
        Quality quality;
        Graphics base;
        std::string vertex, pixel, host;
    };
    std::optional<UpscaleRecipe> upscaleRecipe;
    bool temporalFallback = false;
    std::unique_ptr<UpscaleCamera> scaled;
    ViewProfile profile;
    DetailPair fallbackLocks;
    VkDeviceSize lastDetail = 0;
    bool lastSupersampled = false;
    bool reconstructs() const noexcept { return fallbackLocks.bytes() != 0; }

    struct Camera {
        RenderTarget shape;
        LightSurfaces scene;
        Framebuffer prepass;
        Image color;
        std::unique_ptr<HdrOutput> high;
        std::unique_ptr<HudPass> hdrHud, hdrOverlay;
        View monitor;
        std::array<Image, 2> history;
        DetailPair locks;
        VkDeviceSize pendingField = 0; // Part of the group budget until the first temporal draw.
        std::unique_ptr<CopySets> copy;
        std::array<Framebuffer, 2> skin; // For the surfaces of the skin light, and for that light over the picture.
        std::unique_ptr<ReflectionPass::Camera> reflection;
        std::array<Framebuffer, 2> frames;
        Framebuffer overlayFrame;
        Pool pool;
        std::array<std::array<VkDescriptorSet, 2>, flights> sets{};
        std::unique_ptr<UpscalePart> upscale;
        passes::FrameImports imports;
        uint64_t lastSerial = 0;
        bool enlarged = false;
        unsigned write = 0;
        passes::view::History last{false, false};

        Camera(State& state, RenderTarget desc, bool display, VkDeviceSize perField = 0,
               bool reserveMirror = false)
            : shape(desc), scene(state.context, {desc.width, desc.height}, state.scenePass, state.depthType,
                                 state.samples, state.depthUsage),
              pendingField(perField) {
            auto& ctx = state.context;
            const auto device = ctx.device;
            const auto extent = scene.a.extent;
            if (state.depthPass)
                prepass = framebuffer(device, state.depthPass, extent, std::array{scene.depth.view});
            const bool show = desc.material != UINT32_MAX;
            color = Image(ctx, extent, output,
                          display ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                                  : sampledTarget | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                          VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, VK_SAMPLE_COUNT_1_BIT,
                          show ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0);
            if (show) {
                VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                info.image = color.image;
                info.viewType = VK_IMAGE_VIEW_TYPE_2D;
                info.format = VK_FORMAT_R8G8B8A8_SRGB;
                info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                monitor = View::make(device, "create monitor view", vkCreateImageView, &info);
            }
            pool = state.reconstructs()
                       ? descriptorPool(device, 2 * flights,
                                        {{uniform, 2 * flights},
                                         {texture, 8 * flights},
                                         {filter, 2 * flights},
                                         {storage, 4 * flights}})
                       : descriptorPool(device, 2 * flights,
                                        {{uniform, 2 * flights},
                                         {texture, 8 * flights},
                                         {filter, 2 * flights}});
            for (auto& h : history)
                h = Image(ctx, extent, hdr, sampledTarget | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            for (unsigned i = 0; i < 2; ++i) {
                frames[i] = framebuffer(device, display ? state.outputPass : state.feedPass, extent,
                                        std::array{color.view, history[i].view});
                for (unsigned k = 0; k < flights; ++k) {
                    const auto set = sets[k][i] = allocate(device, pool, state.resolveBindings);
                    bindBuffer(device, set, 0, uniform, state.constants[k]);
                    bindTexture(device, set, 1, scene.a.view);
                    bindTexture(device, set, 2, scene.b.view);
                    bindTexture(device, set, 3, history[1 - i].view);
                    bindSampler(device, set, 4, state.clamp);
                    if (state.atmosphere.view)
                        bindTexture(device, set, 5, state.atmosphere.view);
                }
            }
            bindDetail(state);
            if (state.profile.screenReflections)
                reflection = makeReflection(state, display || reserveMirror);
        }

        std::unique_ptr<ReflectionPass::Camera> makeReflection(State& state, bool reserveMirror) const {
            return std::make_unique<ReflectionPass::Camera>(state.context, state.shared(), *state.reflections, scene.a.extent,
                                                            reserveMirror);
        }

        bool supersampled() const noexcept {
            return locks.bytes() > uint64_t(shape.width) * shape.height * 16;
        }
        void bindDetail(State& state) {
            if (!state.reconstructs())
                return;
            const auto& pair = locks.bytes() ? locks : state.fallbackLocks;
            for (unsigned k = 0; k < flights; ++k) {
                for (unsigned i = 0; i < 2; ++i) {
                    bindBuffer(state.context.device, sets[k][i], 6, storage, pair.fields[1 - i]);
                    bindBuffer(state.context.device, sets[k][i], 7, storage, pair.fields[i]);
                }
            }
        }
    };
    std::unique_ptr<Camera> window;
    struct Feeds {
        std::vector<std::unique_ptr<Camera>> cameras;
        std::vector<VkImageView> sources;
        std::vector<uint8_t> drawn;
        Geometry::Bindings monitors;

        std::vector<VkImageView> monitorViews(size_t materialCount) const {
            std::vector<VkImageView> views;
            for (const auto& camera : cameras) {
                const auto slot = camera->shape.material;
                if (slot == UINT32_MAX)
                    continue;
                if (slot >= materialCount)
                    throw std::invalid_argument("Vulkan scene edit removes a render target material");
                if (views.empty())
                    views.resize(materialCount);
                views[slot] = camera->monitor;
            }
            return views;
        }
        Geometry::Bindings bind(Context& ctx, const Geometry& geometry,
                                std::span<const render::MaterialMaps> maps,
                                const TextureSet& textures) const {
            const auto views = monitorViews(maps.size());
            return views.empty() ? Geometry::Bindings{}
                                 : geometry.bind(ctx, maps, textures, nullptr, {}, views);
        }
        Geometry::Bindings bind(Context& ctx, const Geometry& geometry) const {
            return bind(ctx, geometry, geometry.maps, geometry.textures);
        }
        void update(Context& ctx, const Geometry& geometry, std::span<const unsigned> dirty,
                    std::span<const VkImageView> views) const {
            if (monitors.sets.empty() || dirty.empty())
                return;
            geometry.updateBindings(ctx, monitors, dirty, views);
        }
    } feeds;
    EffectContext* effectContext; // For what is written once for every graphics API.
    EffectContext& shared() { return *effectContext; }
    DepthPyramid& farthest; // Of the pipeline, for clusters and hidden objects.
    HiddenObjects& hiding;  // Of the pipeline, for Quality::occlusionCulling.
    Skins& skins;           // Likewise, for Quality::skinning.
    std::unique_ptr<OutputPass> mapping;
    std::unique_ptr<HudPass> hud, overlayHud;

    State(Context& ctx, EffectContext& effects, DepthPyramid& depths, HiddenObjects& hidden, Skins& poses, const Config& config,
          const Quality& quality, const Geometry& geometry, ThinGeometry& widths, Pages* shadows, RayTransport* tracing)
        : context(ctx), effectContext(&effects), farthest(depths), hiding(hidden), skins(poses), pages(shadows), trace(tracing), directory(config.shaderDirectory),
          samples(quality.sceneSamples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT),
          lit(quality.photometric), reversed(quality.reversedDepth), split(!ctx.features.independentBlend),
          wrap(sampler(ctx.device, VK_SAMPLER_ADDRESS_MODE_REPEAT,
                       quality.photometric && ctx.features.samplerAnisotropy
                           ? (std::min)(8.f, ctx.properties.limits.maxSamplerAnisotropy)
                           : 1.f)),
          clamp(sampler(ctx.device, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE)), thin(widths) {
        for (auto& c : constants)
            c = Buffer(ctx, sizeof(detail::Constants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
#ifdef ENGINE_STUDIO_BENCHMARK
        if (quality.benchmark)
            studio.emplace(ctx);
#endif
        if (!trace && quality.shadowResolution > maxExtent(ctx))
            throw std::invalid_argument("Sun map exceeds Vulkan framebuffer limits");
        if (quality.sampleCutouts && !ctx.features.sampleRateShading)
            throw std::invalid_argument("Quality::sampleCutouts requires Vulkan sampleRateShading");
        if (bool(quality.shadowPages) != bool(pages))
            throw std::logic_error("Missing or unexpected Vulkan shadow pages");
        profile = {quality.temporalScale, quality.temporalHistory, quality.screenReflections};
        const auto d = ctx.device;
        const auto sunDepth = trace ? VK_FORMAT_UNDEFINED : depthFormat(ctx);
        if (!trace)
            sunPass = colorPass(d, sunDepth, sampled, hdr, true);
        seeing = detail::seeingShaders(directory, quality);
        lobedHosts = detail::lobedShaders(directory, quality);
        const bool copies = quality.lobes || !seeing.empty();
        const bool readDepth = quality.ambientOcclusion || quality.volumes || copies || quality.openSky ||
                               (quality.upscale && samples == VK_SAMPLE_COUNT_1_BIT);
        const auto airPrefix = quality.openSky ? (quality.weather ? "weather-" : "sky-") : "";
        if (quality.openSky && split)
            throw std::invalid_argument("Vulkan open sky requires independentBlend");
        if (copies && split)
            throw std::invalid_argument("Vulkan scene copies require independentBlend");
        if (copies && quality.atmosphere)
            throw std::invalid_argument(
                "Vulkan scene copies require the photometric camera without an atmosphere atlas");
        if (quality.occlusionCulling && !hiding.ready())
            hiding.add(shared(), 1 + unsigned(maxTargets), false);
        if (hiding.ready() || quality.virtualGeometry)
            farthest.add(shared(), 1 + unsigned(maxTargets), unsigned(quality.sceneSamples), false);
        if (quality.shadowPages && (quality.diffuseGrid || quality.ambientOcclusion) &&
            !quality.differentialMotion) {
            canPoint = true;
            points.add(shared(), 1 + unsigned(maxTargets), unsigned(quality.sceneSamples), quality.diffuseGrid,
                       quality.ambientOcclusion);
        }
        if (quality.rayShadows)
            rays = std::make_unique<RayShadowPass>(ctx, config, quality, ctx.rayQueries);
        const bool queries = rays && rays->available();
        const bool early = hiding.ready() || quality.contactShadows || canPoint || queries || quality.virtualGeometry;
        // A prepass samples the same image even if the final camera discards depth.
        if (readDepth || early)
            depthUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
        depthType = depthFormat(ctx, {depthUsage, samples, reversed});
        scenePass = colorPass(d, depthType, sampled, hdr, true, samples, split, split && lit, readDepth);
        if (quality.volumes || copies || quality.openSky)
            resumeScene = colorPass(d, depthType, sampled, hdr, true, samples, split, split && lit, readDepth,
                                    false, {.resume = true});
        if (early) {
            depthPass = depthOnlyPass(d, depthType, samples);
            if (hiding.ready())
                depthLoadPass = depthOnlyPass(d, depthType, samples, true);
        }
        if (quality.contactShadows)
            contacts.add(shared(), 1 + unsigned(maxTargets), unsigned(quality.sceneSamples));
        if (hiding.ready() || quality.contactShadows || canPoint || queries)
            afterDepth =
                colorPass(d, depthType, sampled, hdr, true, samples, split, split && lit, readDepth, true);
        outputPass = colorPass(d, VK_FORMAT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, output, true,
                               VK_SAMPLE_COUNT_1_BIT, split, false, false, false, {.reused = true});
        feedPass = colorPass(d, VK_FORMAT_UNDEFINED, sampled, output, true, VK_SAMPLE_COUNT_1_BIT, split,
                             false, false, false, {.reused = true});
        if (!trace) {
            const VkExtent2D size{quality.shadowResolution, quality.shadowResolution};
            sun = std::make_unique<LightSurfaces>(ctx, size, sunPass, sunDepth, VK_SAMPLE_COUNT_1_BIT);
        }
        numbers = drawNumbers(ctx, geometry.draws.size());

        std::vector<Slot> sunSlots{{0, uniform}, {1, storage}, {2, filter, fragment}};
        auto sceneSlots = sunSlots;
        sceneSlots.reserve(16);
        if (!trace)
            sceneSlots.insert(sceneSlots.end(), {{3, texture, fragment}, {4, texture, fragment}});
        std::vector<Slot> resolveSlots{{0, uniform, fragment},
                                       {1, texture, fragment},
                                       {2, texture, fragment},
                                       {3, texture, fragment},
                                       {4, filter, fragment}};
        temporalFallback = lit && quality.upscale.has_value();
        if (ctx.features.fragmentStoresAndAtomics &&
            (temporalFallback || profile.temporalScale != TemporalScale::off)) {
            // The same resolve program handles single samples and views too large for locks.
            // The two unused descriptors must still name valid storage in those cases.
            fallbackLocks = DetailPair(ctx, 16);
            resolveSlots.reserve(8);
            resolveSlots.push_back({6, storage, fragment});
            resolveSlots.push_back({7, storage, fragment});
        }
        if (lit) {
            std::vector<uint16_t> stacked;
            const auto atlas = detail::environmentUpload(quality, stacked);
            environment =
                uploadedImage(ctx, {atlas.width, atlas.height}, 1, hdr, std::as_bytes(atlas.pixels));
            sceneSlots.insert(sceneSlots.end(), {{5, storage, fragment}, {6, texture, fragment}});
            if (quality.ambientOcclusion || quality.lobes) {
                if (pages && !quality.atmosphere &&
                    ctx.properties.limits.maxPerStageDescriptorStorageBuffers < 5)
                    throw std::invalid_argument(
                        "Vulkan page shadows with ambient occlusion need five fragment storage buffers");
                if (quality.ambientOcclusion) {
                    occlusion.create(shared(), 1 + unsigned(maxTargets), quality.sceneSamples, quality.diffuseGrid, airPrefix, false);
                    constexpr std::array<uint32_t, 16> zeros{};
                    noOcclusion = Buffer(ctx, sizeof(zeros), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                    noOcclusion.write(zeros.data(), sizeof(zeros));
                }
                sceneSlots.push_back({13, storage, fragment});
            }
            if (pages)
                sceneSlots.insert(sceneSlots.end(), {{7, storage, fragment},
                                                     {8, texture, fragment},
                                                     {9, filter, fragment},
                                                     {10, filter, fragment}});
            if (const auto* data = quality.atmosphere) {
                atmosphere = uploadedImage(ctx, {data->width, data->height}, 1, hdr,
                                           std::as_bytes(std::span(data->rgba16f)));
                sunSlots.push_back({11, texture, fragment});
                sceneSlots.push_back({11, texture, fragment});
                resolveSlots.push_back({5, texture, fragment});
            } else if (!trace) {
                constexpr std::array<uint32_t, detail::fogHeaderWords> empty{};
                air = Buffer(ctx, sizeof(empty), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                air.write(empty.data(), sizeof(empty));
                constexpr std::array<std::byte, 8> black{};
                emptyReflection = uploadedImage(ctx, {1, 1}, 1, hdr, black);
                sceneSlots.insert(
                    sceneSlots.end(),
                    {{12, storage, fragment}, {14, texture, fragment}, {19, texture, fragment}});
            }
        }
        if (copies)
            sceneSlots.push_back({18, texture, fragment});
        // Storage and sampled descriptors across all three fragment sets
        // count towards the device limits, even when a shader ignores some.
        unsigned storageCount = geometry.terrain ? 1u : 0u;
        unsigned imageCount = 3u + std::max(quality.lobes ? 6u : 0u,
                                            (geometry.terrain ? 4u : 0u) + (geometry.pictures ? 2u : 0u));
        for (const auto& slot : sceneSlots) {
            storageCount += slot.type == storage;
            imageCount += slot.type == texture;
        }
        if (storageCount > ctx.properties.limits.maxPerStageDescriptorStorageBuffers ||
            imageCount > ctx.properties.limits.maxPerStageDescriptorSampledImages)
            throw std::invalid_argument(
                "Vulkan camera materials exceed the device fragment descriptor limits");
        sunBindings = descriptorLayout(d, sunSlots);
        sceneBindings = descriptorLayout(d, sceneSlots);
        resolveBindings = descriptorLayout(d, resolveSlots);
        sunLayout = materialLayout(d, sunBindings, geometry);
        sceneLayout = trace ? pipelineLayout(d, {sceneBindings, geometry.materials, trace->layout()})
                            : materialLayout(d, sceneBindings, geometry);
        if (quality.lobes)
            lobeLayout = pipelineLayout(d, {sceneBindings, geometry.materials, geometry.lobes->layout});
        resolveLayout = pipelineLayout(d, {resolveBindings});
        pool = descriptorPool(d, 2 * flights,
                              {{uniform, 2 * flights},
                               {texture, 8 * flights},
                               {filter, 4 * flights},
                               {storage, 6 * flights}});
        for (unsigned k = 0; k < flights; ++k) {
            lightSets[k] = allocate(d, pool, sunBindings);
            sceneSets[k] = allocate(d, pool, sceneBindings);
            for (auto set : {lightSets[k], sceneSets[k]}) {
                bindBuffer(d, set, 0, uniform, constants[k]);
                bindBuffer(d, set, 1, storage, geometry.instances);
                bindSampler(d, set, 2, wrap);
            }
            if (sun) {
                bindTexture(d, sceneSets[k], 3, sun->a.view);
                bindTexture(d, sceneSets[k], 4, sun->b.view);
            }
            if (lit)
                bindTexture(d, sceneSets[k], 6, environment.view);
            if (pages)
                pages->bind(sceneSets[k], k);
            if (atmosphere.view) {
                bindTexture(d, lightSets[k], 11, atmosphere.view);
                bindTexture(d, sceneSets[k], 11, atmosphere.view);
            } else if (lit && !trace) {
                bindBuffer(d, sceneSets[k], 12, storage, air);
                bindTexture(d, sceneSets[k], 14, emptyReflection.view);
                bindTexture(d, sceneSets[k], 19, emptyReflection.view);
                if (copies)
                    bindTexture(d, sceneSets[k], 18, emptyReflection.view);
                if (quality.lobes && !occlusion.ready())
                    bindBuffer(d, sceneSets[k], 13, storage, air);
            }
        }
        if (quality.debugDraw || quality.outlineSamples ||
            (thin.enabled && (reconstructs() || quality.upscale))) {
            windowOverlay = overlayPass(d, output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            feedOverlay = overlayPass(d, output);
            if (quality.debugDraw)
                debug = std::make_unique<DebugPass>(ctx, directory, windowOverlay);
            if (quality.outlineSamples) {
                outlines.create(shared(), 1 + unsigned(maxTargets), unsigned(quality.outlineSamples));
                outlineMarks = std::make_unique<OutlineMarks>(ctx, config, quality, geometry, wrap,
                                                              shared().marks(unsigned(quality.outlineSamples)));
            }
        }
        if (thin.enabled && quality.upscale)
            support.foreground = std::make_unique<ThinForeground>(ctx, sceneBindings, sceneSets[0], sceneSlots,
                                                                  resolveBindings, resolveSlots);
        if (copies) {
            copiedSlots = sceneSlots;
            copy.add(shared(), 1 + unsigned(maxTargets), unsigned(quality.sceneSamples), quality.lobes && quality.screenReflections,
                     false, !seeing.empty());
        }
        if (quality.scatterBlur) {
            scatter.create(shared(), 1 + unsigned(maxTargets), unsigned(samples));
            skinPass = scatterPass(ctx.device, depthType, samples);
        }
        programs(quality, geometry);
        if (quality.diffuseGrid && !trace)
            bounceLight(airPrefix);
        if (quality.environment && (quality.volumes || quality.weather || quality.fogTile)) {
            distant = detail::environmentMean(*quality.environment);
            around = detail::environmentLobes(*quality.environment);
        }
        if (quality.volumes)
            volumes = std::make_unique<VolumePass>(ctx, config, quality, pages, constants, sun->a);
        if (quality.openSky)
            openSky = std::make_unique<OpenSkyPass>(ctx, shared(), quality, EffectContext::SceneLayout{scenePass, sceneLayout, sceneBindings, samples, reversed});
        if (quality.weather || quality.openSky) {
            if (quality.weather && pages && ctx.properties.limits.maxPerStageDescriptorStorageBuffers < 5)
                throw std::invalid_argument("Vulkan paged weather needs five compute storage buffers");
            weather = std::make_unique<WeatherPass>(ctx, config, quality, geometry, scenePass, sceneLayout,
                                                    constants[0], sun->a, pages);
        }
        if (quality.fogTile)
            fog.create(shared(), {scenePass, sceneLayout, sceneBindings, samples}, 1 + unsigned(maxTargets),
                       quality.weather ? "weather-" : airPrefix, pages != nullptr, quality.fogTile, quality.fogSlices);
        if (quality.screenReflections)
            reflections = std::make_unique<ReflectionPass>(ctx, shared(), quality, emptyReflection.view, sceneBindings, sceneSets,
                                                           sceneSlots, scenePass, depthType, depthUsage);
        if (quality.outputPass)
            mapping = std::make_unique<OutputPass>(ctx, shared(), config, quality, resolveBindings, reconstructs());
    }

    void programs(const Quality& quality, const Geometry& geometry) {
        MaterialShaders load(context, directory, quality);
        const std::string prefix = atmosphere.view ? "atmosphere-" : lit ? "physical-" : "";
        auto variant = MaterialPass::camera(quality, rays && rays->available());
        if (trace)
            variant.light = {};
        const auto surface = variant.name(prefix);
        const auto camera = std::string(occlusion.ready() ? "occlusion-" : "") +
                            (trace   ? "ray"
                             : pages ? detail::pageProgram(quality)
                                     : "scene") +
                            "-ps";
        const auto vertex = quality.bakedLight              ? "baked-scene-vs"
                            : quality.differentialMotion    ? "physical-motion-scene-vs"
                            : quality.directionalRefinement ? "pages-scene-vs"
                                                            : "scene-vs";
        const auto cameraVS = load(vertex);
        const auto stock = surface + (quality.indirectSurfaces ? "indirect-" : "");
        const auto pixel =
            stock + (quality.differentialMotion ? (trace ? "motion-ray-ps" : "motion-scene-ps") : camera);
        const auto cameraPS = load(pixel);
        const auto pair = [&](Graphics g) {
            Sides sides;
            const bool sunView = g.pass == sunPass;
            sides.build(load, g, sunView ? "light" : "scene",
                        sunView       ? "light-ps"
                        : g.depthOnly ? "cut-depth-ps"
                                      : camera,
                        lobeLayout);
            return sides;
        };
        if (!trace) {
            const auto sunVS = load("light-vs"), sunPS = load(prefix + "light-ps");
            light = pair({.pass = sunPass,
                          .layout = sunLayout,
                          .vs = sunVS,
                          .ps = sunPS,
                          .dual = true,
                          .compare = VK_COMPARE_OP_LESS_OR_EQUAL});
        }
        Graphics program{.pass = scenePass,
                         .layout = sceneLayout,
                         .vs = cameraVS,
                         .ps = cameraPS,
                         .numbered = true,
                         .dual = true,
                         .samples = samples,
                         .compare = reversed ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL,
                         .bakedLight = quality.bakedLight,
                         .rayShadows = variant.rays};
        if (quality.openSky || quality.weather)
            program.cameraParts = detail::PART_ALL | detail::wholeAir(quality.openSky, quality.weather);
        // Change only the material draw pipelines. Clusters and derived passes
        // use their own depth state, even when they share these shaders.
        auto opaqueCamera = [&](Graphics cameraProgram) {
#ifdef VK_EXT_extended_dynamic_state
            cameraProgram.dynamicDepthWrite = depthPass && !quality.sampleCutouts && context.setDepthWrite;
#endif
            return pair(cameraProgram);
        };
        solids = opaqueCamera(program);
        if (quality.upscale && samples == VK_SAMPLE_COUNT_1_BIT) {
            // No optional program is loaded until a view requests FSR.
            auto base = program;
            base.vs = base.ps = VK_NULL_HANDLE;
            upscaleRecipe.emplace(UpscaleRecipe{quality, base, vertex, pixel, camera});
        }
        gathered.configure(program, sceneBindings, quality, pixel, camera);
        if (skinPass) {
            const auto scatteringCamera = variant.name(pages ? "lobes-packed-scatter-center-pages-ps"
                                                             : "lobes-packed-scatter-scene-ps");
            const auto ps = load(scatteringCamera);
            auto skin = program;
            skin.pass = skinPass;
            skin.scatterSurface = true;
            skin.layout = lobeLayout;
            skin.ps = ps;
            gatheredScatter.configure(skin, sceneBindings, quality, scatteringCamera, {});
            scatterSurface.stock.build(load, skin);
        }
        if (thin.enabled)
            support.prepare(load, program, resolveLayout, windowOverlay, reconstructs() || quality.upscale);
        if (canPoint && quality.diffuseGrid) {
            auto front = program;
            front.cameraParts = (program.cameraParts ? program.cameraParts : unsigned(detail::PART_ALL)) &
                                ~detail::PART_PROBES;
            pointSolids = opaqueCamera(front);
            gatheredPoints.configure(front, sceneBindings, quality, pixel, camera);
        }
        if (depthPass) {
            auto first = program;
            first.pass = depthPass;
            first.ps = VK_NULL_HANDLE;
            first.dual = false;
            first.depthOnly = true;
            depth = pair(first);
            gatheredDepth.configure(first, sceneBindings, quality, "", "cut-depth-ps");
            if (!quality.sampleCutouts) {
                const auto cut = load("cut-depth-ps");
                first.ps = cut;
                holes = pair(first);
                gatheredCut.configure(first, sceneBindings, quality, "cut-depth-ps", "cut-depth-ps");
            }
        }
        const auto inspect = [&](Graphics count) {
            count.depthWrite = false;
            count.compare = VK_COMPARE_OP_ALWAYS;
            count.countLayers = true;
            return pair(count);
        };
        if (quality.layerInspection)
            layers = inspect(program);
        if (quality.jointFiltering) {
            const auto ps = load(surface + "joint-ps");
            auto joint = program;
            joint.ps = ps;
            integrated = pair(joint);
        }
        if (quality.sampleCutouts) {
            const auto ps = load(surface + "coverage-" + camera);
            auto coverage = program;
            coverage.ps = ps;
            coverage.perSample = true;
            cutouts = pair(coverage);
            if (quality.layerInspection)
                maskedLayers = inspect(coverage);
        }
        program.blended = true;
        program.emitter = lit;
        program.dual = !split;
        program.subpass = split ? 1 : 0;
        if (quality.separateCoverage) {
            program.invalidateMotion = !split;
            program.mask = 0xau;
            alternate = pair(program);
            program.mask = 0x5u;
        }
        blends = pair(program);
        if (quality.fixedMaterials) {
            const bool packed = geometry.lobes && geometry.lobes->packed;
            solids.warm(geometry.source, packed, false, quality.screenReflections);
            blends.warm(geometry.source, packed, true);
        }
        if (lit && (split || !alternate)) {
            program.subpass = split ? 2 : 0;
            program.invalidateMotion = true;
            program.mask = ~0u;
            invalidated = pair(program);
        }
        if (quality.sky)
            skyPicture.create(shared(), {scenePass, sceneLayout, sceneBindings, samples}, *quality.sky);
        const auto vs = load("resolve-vs");
        const auto ps = load((quality.openSky ? "open-sky-" : prefix) + (reconstructs() ? "temporal-" : "") +
                             (samples == VK_SAMPLE_COUNT_4_BIT ? "resolve4-ps" : "resolve-ps"));
        resolve = graphics(context, {.pass = outputPass,
                               .layout = resolveLayout,
                               .vs = vs,
                               .ps = ps,
                               .mesh = false,
                               .twoSided = true,
                               .depth = false,
                               .dual = true});
    }

    // The window in slot 0, then every target.
    const Camera* camera(unsigned slot) const noexcept {
        return !slot ? window.get() : slot <= feeds.cameras.size() ? feeds.cameras[slot - 1].get() : nullptr;
    }

    // Bytes of one history buffer that a shader can read.
    uint64_t detailLimit() const {
        return (std::min)(context.properties.limits.maxStorageBufferRange, 1u << 27);
    }

    uint64_t pending(const Camera& camera) const noexcept {
        return 2 * camera.pendingField + (copy.ready() && !camera.copy ? copyBytes(camera.scene.a.extent) : 0);
    }

    struct Budget {
        VkDeviceSize locks = 0;
        bool mirror = false;
    };
    std::vector<Budget> detailBudget(std::span<const RenderTarget> targets, const ViewProfile& views) const {
        auto available = passes::temporal::targetRoom(targets, unsigned(samples), views.screenReflections);
        std::vector<Budget> result(targets.size());
        if (reconstructs() && (temporalFallback || views.temporalScale != TemporalScale::off)) {
            const auto shares = passes::temporal::shareTargets(targets, available, views.temporalHistory, detailLimit());
            for (size_t i = 0; i < targets.size(); ++i)
                result[i].locks = shares[i];
        }
        // Mirrors are optional. A view without room for all attachments,
        // histories and mip levels still has its ordinary screen-space trace.
        if (views.screenReflections && reflections) {
            for (size_t i = 0; i < targets.size(); ++i)
                result[i].mirror =
                    passes::temporal::take(available, reflections->mirrorBytes(targets[i].width, targets[i].height));
        }
        return result;
    }

    uint64_t extraMemoryBytes(const Geometry& geometry) const noexcept {
        uint64_t sum = extraInstances.size;
        for (const auto& s : pendingStage)
            sum += s.size;
        for (unsigned k = 1; k < flights; ++k)
            sum += local[k].size;
        sum += effectContext->extraBytes();
        sum += (flights - 1) * hiding.written();
        if (volumes)
            sum += volumes->extraBytes();
        if (geometry.pictures)
            sum += geometry.pictures->extraBytes();
        return sum;
    }

    void bounceLight(const std::string& airPrefix) {
        const bool clouds = !airPrefix.empty();
        if (clouds) {
            constexpr std::array<uint32_t, 16> empty{};
            clearSky = Buffer(context, sizeof(empty), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            clearSky.write(empty.data(), sizeof(empty));
        }
        bounce.create(shared(), airPrefix, clouds);
        bounce.add(shared(), false), bounce.add(shared(), true);
    }
    void reserveLights(VkDeviceSize required, unsigned flight) {
        if (!lit)
            return;
        const auto maxBytes = context.properties.limits.maxStorageBufferRange;
        detail::requireBuffer(required, maxBytes, "Vulkan light lists");
        auto& buffer = local[flight];
        if (required > buffer.size) {
            const auto bytes = (std::min)(std::bit_ceil(required), VkDeviceSize(maxBytes));
            buffer = Buffer(context, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            bindBuffer(context.device, sceneSets[flight], 5, storage, buffer);
        }
    }
    void writeLights(std::span<const uint32_t> words, VkDeviceSize required, unsigned flight) {
        if (!lit)
            return;
        constexpr std::array<uint32_t, 4> none{};
        if (words.empty())
            words = none;
        reserveLights((std::max)(VkDeviceSize(words.size_bytes()), required), flight);
        local[flight].write(words.data(), words.size_bytes());
    }

    HudPass* prepareHud(const Hud& overlay, const Geometry& geometry, bool shapes = false) {
        if (const auto& high = window->high) {
            auto& pass = shapes ? window->hdrOverlay : window->hdrHud;
            if (!pass)
                pass = std::make_unique<HudPass>(context, directory, geometry.textures,
                                                 shapes ? high->overlay : high->pass);
            pass->prepare(overlay, window->color.extent, feeds.sources, feeds.drawn, high->white, true);
            return pass.get();
        }
        auto& pass = shapes ? overlayHud : hud;
        if (!pass)
            pass = std::make_unique<HudPass>(context, directory, geometry.textures, shapes ? windowOverlay : outputPass,
                                             !shapes && !split, !shapes && split ? 1 : 0);
        pass->prepare(overlay, window->color.extent, feeds.sources, feeds.drawn, 0.f, true);
        return pass.get();
    }
};

TransportPasses::TransportPasses(Context& context, EffectContext& effects, DepthPyramid& farthest, HiddenObjects& hiding, Skins& skins,
                                 const Config& config, const Quality& quality, const Geometry& geometry, ThinGeometry& thin, Pages* pages,
                                 RayTransport* trace)
    : state(std::make_unique<State>(context, effects, farthest, hiding, skins, config, quality, geometry, thin, pages, trace)) {
    resize({config.width, config.height});
}

TransportPasses::~TransportPasses() = default;

#ifdef ENGINE_STUDIO_BENCHMARK
BenchmarkSample TransportPasses::benchmarkSample() const {
    if (!state->studio)
        throw std::logic_error("Enable Quality::benchmark before reading Vulkan studio timestamps");
    return state->studio->sample();
}
#endif

void TransportPasses::replacePages(Pages& pages) {
    auto& p = *state;
    if (!p.pages)
        throw std::logic_error("Cannot resize unreserved Vulkan shadow pages");
    for (unsigned k = 0; k < State::flights; ++k)
        pages.bind(p.sceneSets[k], k);
    if (p.extraInstances.buffer)
        pages.rebind(p.extraInstances, 1);
    if (p.volumes)
        p.volumes->replacePages(pages);
    if (p.weather)
        p.weather->replacePages(pages);
    p.pages = &pages;
}

void TransportPasses::retainLights(TransportPasses& previous) {
    if (state->mapping && previous.state->mapping)
        state->mapping->retainWindow(*previous.state->mapping);
    if (state->bounce.ready())
        state->lightBuffer = std::move(previous.state->lightBuffer); // The scene and its probes are the same.
    // Transfer ownership only after all fallible work on the candidate.
    if (state->openSky && previous.state->openSky) {
        std::swap(state->openSky, previous.state->openSky);
        state->openSky->adopt(*previous.state->openSky);
    }
}

const Image& TransportPasses::display() const {
    const auto& window = *state->window;
    return window.high ? window.high->color : window.color;
}

std::uint64_t TransportPasses::displaySerial() const noexcept {
    return state->window->lastSerial;
}

void TransportPasses::configureOutput(const OutputState& display) {
    auto& p = *state;
    auto& window = *p.window;
    if (!display.hdr) {
        window.hdrHud.reset();
        window.hdrOverlay.reset();
        window.high.reset();
        return;
    }
    if (!p.mapping)
        throw std::invalid_argument("Vulkan HDR requires Quality::outputPass");
    if (!window.high) {
        auto next = std::make_unique<HdrOutput>(p.context, window.color.extent);
        p.mapping->enableHdr();
        if (p.debug)
            p.debug->enableHdr(p.context, p.directory, next->overlay);
        if (p.outlines.ready())
            p.outlines.enableHdr(p.shared());
        window.high = std::move(next);
    }
    window.high->white = display.paperWhite / detail::scRgbWhite;
    window.high->headroom = display.peak / display.paperWhite;
}

void TransportPasses::resize(VkExtent2D extent) {
    auto& p = *state;
    const auto limit = maxExtent(p.context);
    if (!extent.width || !extent.height || extent.width > limit || extent.height > limit)
        throw std::invalid_argument("Invalid Vulkan camera size");
    const RenderTarget shape{extent.width, extent.height};
    if (p.window && p.window->shape == shape)
        return;
    p.fog.validate({extent.width, extent.height}, p.context.properties.limits.maxStorageBufferRange, "Vulkan");
    p.context.wait();
    auto next = std::make_unique<State::Camera>(p, shape, true);
    if (p.window && p.window->high) {
        next->high = std::make_unique<HdrOutput>(p.context, extent);
        next->high->white = p.window->high->white;
        next->high->headroom = p.window->high->headroom;
    }
    p.context.resize(extent.width, extent.height);
    if (p.mapping && p.window)
        p.mapping->forget(0);
    if (p.weather)
        p.weather->forget(0);
    passes::released(0, p.fog, p.occlusion, p.farthest, p.hiding, p.copy, p.scatter);
    // The window keeps its sky sequence across resizes. CloudWork resizes
    // the per-view images and decides which histories can still contribute.
    p.window = std::move(next);
}

void TransportPasses::setTargets(std::span<const RenderTarget> targets, const Geometry& geometry) {
    auto& p = *state;
#ifdef ENGINE_STUDIO_BENCHMARK
    if (p.studio && !targets.empty())
        throw std::invalid_argument("Vulkan studio timing needs a single camera. Disable Quality::benchmark for render targets");
#endif
    detail::validateTargets(targets, geometry.maps.size(), maxExtent(p.context));
    for (const auto& target : targets)
        p.fog.validate({target.width, target.height}, p.context.properties.limits.maxStorageBufferRange, "Vulkan");
    if (std::ranges::equal(targets, p.feeds.cameras, {}, {}, &State::Camera::shape))
        return;
    const auto budget = p.detailBudget(targets, p.profile);
    p.context.wait();
    State::Feeds next;
    next.drawn.resize(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) {
        auto& camera = next.cameras.emplace_back(
            std::make_unique<State::Camera>(p, targets[i], false, budget[i].locks, budget[i].mirror));
        next.sources.push_back(camera->color.view);
    }
    next.monitors = next.bind(p.context, geometry);
    if (!next.cameras.empty()) {
        const auto cmd = p.context.begin();
        for (const auto& camera : next.cameras)
            clearSampled(cmd, camera->color, 1);
        p.context.submit();
        p.context.wait();
    }
    for (unsigned i = 1; i <= p.feeds.cameras.size(); ++i) {
        if (p.mapping)
            p.mapping->forget(i);
        if (p.weather)
            p.weather->forget(i);
        passes::released(i, p.openSky, p.fog, p.occlusion, p.points, p.contacts, p.outlines, p.farthest, p.hiding, p.copy, p.scatter);
    }
    p.feeds = std::move(next);
}

void TransportPasses::configureViews(const ViewProfile& profile) {
    auto& p = *state;
    if (profile == p.profile)
        return;
    p.context.wait();
    const auto& cameras = p.feeds.cameras;
    std::vector<RenderTarget> shapes;
    for (const auto& camera : cameras)
        shapes.push_back(camera->shape);
    const auto budget = p.detailBudget(shapes, profile);
    const bool switched = profile.screenReflections != p.profile.screenReflections;
    std::unique_ptr<ReflectionPass::Camera> window;
    std::vector<std::unique_ptr<ReflectionPass::Camera>> feeds(cameras.size());
    if (profile.screenReflections) {
        if (!p.reflections)
            throw std::invalid_argument("Vulkan reflection profile requires Quality::screenReflections");
        if (switched)
            window = p.window->makeReflection(p, true);
        for (size_t i = 0; i < cameras.size(); ++i) {
            const auto& current = cameras[i]->reflection;
            if (!current || current->hasMirror() != budget[i].mirror)
                feeds[i] = cameras[i]->makeReflection(p, budget[i].mirror);
        }
    }
    if (p.reflections) {
        for (unsigned k = 0; k < State::flights; ++k) {
            bindTexture(p.context.device, p.sceneSets[k], 14, p.emptyReflection.view);
            bindTexture(p.context.device, p.sceneSets[k], 19, p.emptyReflection.view);
        }
    }
    if (switched)
        p.window->reflection = std::move(window);
    for (size_t i = 0; i < cameras.size(); ++i) {
        if (switched || feeds[i])
            cameras[i]->reflection = std::move(feeds[i]);
        // A profile change cuts history. Keep the last colour and monitors,
        // and commit the new reservations only after all reflections succeeded.
        cameras[i]->pendingField = budget[i].locks;
        if (cameras[i]->locks.bytes()) {
            cameras[i]->locks = {};
            cameras[i]->bindDetail(p);
        }
        cameras[i]->last.picture = false;
    }
    p.window->locks = {};
    p.window->bindDetail(p);
    p.window->last.picture = false;
    p.profile = profile;
}

bool TransportPasses::prepareDetail(unsigned target) {
    const auto& p = *state;
    if (!p.reconstructs() || p.profile.temporalScale == TemporalScale::off)
        return false;
    const bool window = target == UINT32_MAX;
    if (!window && target >= p.feeds.cameras.size())
        return false;
    const unsigned slot = window ? 0 : target + 1;
    if (hasDetail(slot))
        return true;
    const auto& shape = p.window->shape;
    const auto bytes = window ? detail::temporalBytes(p.profile.temporalHistory, shape.width, shape.height,
                                                      p.detailLimit(), passes::temporal::windowBudget)
                              : detailShare(slot);
    if (!bytes)
        return false;
    try {
        makeDetail(slot, bytes);
    } catch (const OutOfMemory&) {
        if (window)
            throw;
        // A target refused even the compact pair keeps stock resolve until reconfigured.
        p.feeds.cameras[target]->pendingField = 0;
        return false;
    }
    return true;
}
bool TransportPasses::hasDetail(unsigned slot) const noexcept {
    const auto* camera = state->camera(slot);
    return camera && camera->locks.bytes();
}
uint64_t TransportPasses::detailLimit() const noexcept {
    return state->detailLimit();
}
uint64_t TransportPasses::detailShare(unsigned slot) const noexcept {
    const auto* camera = state->camera(slot);
    return camera ? camera->pendingField : 0;
}
uint64_t TransportPasses::stockBytes(unsigned slot) const noexcept {
    const auto* camera = state->camera(slot);
    return camera ? uint64_t(camera->shape.width) * camera->shape.height * 16 + camera->locks.bytes() +
                        2 * camera->pendingField
                  : 0;
}
void TransportPasses::makeDetail(unsigned slot, uint64_t perField) {
    auto& p = *state;
    auto& camera = slot ? *p.feeds.cameras.at(slot - 1) : *p.window;
    const auto compact = uint64_t(camera.shape.width) * camera.shape.height * 8;
    p.context.wait();
    // Both buffers exist before a descriptor names one.
    try {
        camera.locks = DetailPair(p.context, perField);
    } catch (const OutOfMemory&) {
        if (!slot || perField <= compact)
            throw;
        camera.locks = DetailPair(p.context, compact);
    }
    camera.pendingField = 0;
    camera.bindDetail(p);
    camera.last.picture = false;
}

bool TransportPasses::supportsUpscale() const noexcept {
    return !state->split && state->depthType == VK_FORMAT_D32_SFLOAT;
}

uint64_t TransportPasses::prepareUpscale(unsigned slot, upscaling::Extent render,
                                         upscaling::Extent displaySize, UpscaleFormatTier tier,
                                         uint64_t budgetBytes, bool snapshot) {
    auto& p = *state;
    auto& camera = slot ? *p.feeds.cameras.at(slot - 1) : *p.window;
    const bool fsr = tier != UpscaleFormatTier::none;
    if (!p.lit || !p.upscaleRecipe || !render.width || !render.height ||
        displaySize.width != camera.shape.width || displaySize.height != camera.shape.height ||
        render.width > displaySize.width || render.height > displaySize.height)
        throw std::invalid_argument("Vulkan upscaling requires a current single-sample photometric view");
    if (fsr && (p.split || p.depthType != VK_FORMAT_D32_SFLOAT || !upscaling::fsrSize(render, displaySize)))
        throw std::invalid_argument("Vulkan FSR requires independentBlend, D32 depth and a supported render size");
    snapshot &= fsr;
    const auto required = fsr ? upscaling::memory(render, displaySize, tier, snapshot).totalBytes : 0;
    if (required > budgetBytes)
        throw OutOfMemory("Vulkan upscaling exceeds this view's budget");
    if (camera.upscale && camera.upscale->matches(render, displaySize, tier, snapshot))
        return camera.upscale->bytes();
    p.context.wait();
    // The single submission has retired. Release the old history before
    // charging the replacement, including when falling back to spatial.
    camera.upscale.reset();
    if (fsr && p.atmosphere.view)
        p.skyPicture.createAtmosphere(p.shared(), {p.scenePass, p.sceneLayout, p.sceneBindings});
    if (fsr && !p.scaled) {
        const auto& recipe = *p.upscaleRecipe;
        p.scaled = std::make_unique<UpscaleCamera>(p.context, p.directory, recipe.quality, recipe.base,
                                                   recipe.vertex, recipe.pixel, recipe.host,
                                                   p.holes ? p.depthPass.value : VK_NULL_HANDLE, p.lobeLayout,
                                                   p.skinPass);
    }
    camera.upscale = std::make_unique<UpscalePart>(
        p.context, p.directory, p.constants[0], camera.scene.a, camera.scene.b, camera.scene.depth,
        slot ? p.feedPass : p.outputPass, p.mapping ? p.mapping->linearPass() : VK_NULL_HANDLE,
        p.scaled.get(), render, displaySize, tier, snapshot);
    return camera.upscale->bytes();
}

void TransportPasses::releaseUpscale(unsigned slot, bool keepSpatial) {
    auto& p = *state;
    auto& camera = slot ? *p.feeds.cameras.at(slot - 1) : *p.window;
    if (camera.upscale && !(keepSpatial && !camera.upscale->active())) {
        p.context.wait();
        camera.upscale.reset();
    }
}

uint64_t TransportPasses::upscaleBytes(unsigned slot) const noexcept {
    const auto* camera = state->camera(slot);
    return camera && camera->upscale ? camera->upscale->bytes() : 0;
}

detail::ViewState TransportPasses::viewState(unsigned slot, const TemporalState& temporal, bool enlarged) const {
    const auto& p = *state;
    const auto& camera = slot ? *p.feeds.cameras.at(slot - 1) : *p.window;
    if (temporal.scale != TemporalScale::off && !camera.locks.bytes())
        throw std::logic_error("Vulkan temporal resolve requires a prepared history");
    return {.samples = unsigned(p.samples),
            .output = {camera.shape.width, camera.shape.height},
            .supersampled = camera.supersampled(),
            .history = camera.last.color() && camera.enlarged == enlarged,
            .alternate = p.alternate.has_value(),
            .thin = p.thin.enabled,
            .atmosphere = p.atmosphere.view != VK_NULL_HANDLE,
            .pages = p.pages != nullptr,
            .reversed = p.reversed};
}

void TransportPasses::reportTemporal(TemporalState& temporal) const noexcept {
    temporal.splitCoverage &= !state->thin.draws.features.empty();
    temporal.radialCoverage &= !state->thin.draws.features.empty();
    temporal.historyBytes = state->lastDetail;
    if (state->lastSupersampled)
        temporal.technique = TemporalTechnique::supersampled;
}

void TransportPasses::chargeViewStorage(RasterStorage& totals) const noexcept {
    totals.histories += state->window->locks.bytes();
    const auto extra = [&](unsigned view, const State::Camera& eye) {
        return (eye.copy ? state->copyBytes(eye.scene.a.extent) : 0) + state->scatter.bytes(view);
    };
    totals.window += extra(0, *state->window) + state->outlines.bytes();
    for (unsigned view = 0; const auto& camera : state->feeds.cameras)
        totals.targets += camera->locks.bytes() + extra(++view, *camera);
}

std::uint64_t TransportPasses::extraTargetBytes(unsigned index) const noexcept {
    const auto& cameras = state->feeds.cameras;
    if (index >= cameras.size())
        return 0;
    const auto& camera = *cameras[index];
    const auto& shape = camera.shape;
    return camera.locks.bytes() + (camera.copy ? state->copyBytes(camera.scene.a.extent) : 0) +
           state->scatter.bytes(1 + index) +
           (camera.reflection ? detail::reflectionBytes(shape.width, shape.height) : 0) +
           (mirrorAvailable(index) ? state->reflections->mirrorBytes(shape.width, shape.height) : 0);
}

std::uint64_t TransportPasses::pendingViewBytes(unsigned slot) const noexcept {
    const auto* camera = state->camera(slot);
    return camera ? state->pending(*camera) : 0;
}

bool TransportPasses::mirrorAvailable(unsigned target) const noexcept {
    const auto& feeds = state->feeds.cameras;
    const auto* camera = target == UINT32_MAX    ? state->window.get()
                         : target < feeds.size() ? feeds[target].get()
                                                 : nullptr;
    return camera && camera->reflection && camera->reflection->hasMirror();
}

void TransportPasses::edit(Geometry& geometry, const SceneEditSummary& summary,
                           const std::function<void(bool)>& commit) {
    auto& p = *state;
    const bool growNumbers = summary.drawCount > p.numbers.size / sizeof(uint32_t);
    const bool wait = summary.waitRequired || p.rays != nullptr || growNumbers;
    if (wait)
        p.context.wait();
    Buffer larger;
    if (growNumbers) {
        const auto wanted = std::bit_ceil((std::max)(summary.drawCount, size_t(256)));
        const auto count = wanted > summary.drawCount + summary.drawCount / 2 ? summary.drawCount : wanted;
        larger = drawNumbers(p.context, count);
    }
    Geometry::Bindings monitors;
    std::vector<VkImageView> monitorViews;
    if (summary.materialsGrew)
        monitors = p.feeds.bind(p.context, geometry, summary.maps, *summary.textures);
    else if (!summary.dirtyMaterials.empty() && !p.feeds.monitors.sets.empty())
        monitorViews = p.feeds.monitorViews(summary.maps.size());
    commit(wait);
    if (p.rays)
        p.rays->edited();
    if (summary.instancesGrew) {
        p.extraInstances = {};
        const VkDescriptorBufferInfo instances{geometry.instances.buffer, 0, geometry.instances.size};
        std::array<VkWriteDescriptorSet, State::flights * 2> sets{};
        for (unsigned k = 0; k < State::flights; ++k) {
            auto& lightWrite = sets[k * 2];
            lightWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            lightWrite.dstSet = p.lightSets[k];
            lightWrite.dstBinding = 1;
            lightWrite.descriptorCount = 1;
            lightWrite.descriptorType = storage;
            lightWrite.pBufferInfo = &instances;
            sets[k * 2 + 1] = lightWrite;
            sets[k * 2 + 1].dstSet = p.sceneSets[k];
        }
        vkUpdateDescriptorSets(p.context.device, uint32_t(sets.size()), sets.data(), 0, nullptr);
        if (p.pages)
            for (unsigned k = 0; k < State::flights; ++k)
                p.pages->rebind(geometry.instances, k);
    }
    if (larger.buffer)
        p.numbers = std::move(larger);
    if (summary.materialsGrew)
        p.feeds.monitors = std::move(monitors);
    else if (!summary.dirtyMaterials.empty())
        p.feeds.update(p.context, geometry, summary.dirtyMaterials, monitorViews);
}

float TransportPasses::beginExposure(unsigned view, float gain, bool cut, const Effects& effects) {
    return state->mapping ? state->mapping->begin(view, gain, cut, effects) : gain;
}

std::optional<ExposureReading> TransportPasses::reading(unsigned view) const {
    return state->mapping ? state->mapping->reading(view) : std::nullopt;
}

LightPointState TransportPasses::points() const {
    return state->lastPoints;
}
uint64_t TransportPasses::pointBytes() const {
    return state->lastPointBytes;
}

bool TransportPasses::raysReady() const {
    return state->rays && state->rays->ready();
}

RayShadowState TransportPasses::rayShadows() const {
    return state->rays ? state->rays->result() : RayShadowState{};
}

bool TransportPasses::contactShadows() const {
    return state->lastContact;
}

unsigned TransportPasses::contactLamps() const {
    return state->lastContactLamps;
}


ScatterMode TransportPasses::scatterMode() const noexcept {
    return state->scattering;
}

unsigned TransportPasses::volumeLayer() const noexcept {
    return state->volumes ? state->volumes->frame().layerScale : 1;
}

const OpenSkyPass* TransportPasses::sky() const noexcept {
    return state->openSky.get();
}

uint64_t TransportPasses::weatherBytes() const noexcept {
    return state->weather ? state->weather->memory() : 0;
}

uint64_t TransportPasses::volumeBytes() const noexcept {
    return state->volumes ? state->volumes->bytes() : 0;
}

passes::deform::View TransportPasses::beginPose(std::uint64_t windowFrame, bool target, bool cut,
                                                 const detail::SkinUpload& skin) noexcept {
    return state->posing.begin(windowFrame, target, cut, skin);
}

TransportPasses::FlightPlan TransportPasses::beginFlight(const Geometry& geometry,
                                                         const FlightRequest& req) {
    auto& p = *state;
    auto& camera = req.view ? *p.feeds.cameras.at(req.view - 1) : *p.window;
    bool studioBench = false;
#ifdef ENGINE_STUDIO_BENCHMARK
    studioBench = p.studio.has_value();
#endif
    const auto drainedPlan = [&]() -> FlightPlan {
        if (!req.hasTrace && !p.rays && geometry.skin.ranges().empty() && !geometry.pending.empty() &&
            geometry.pendingBytes && !geometry.vertices.hostMapped()) {
            const uint64_t needStage0 = p.pendingStage[0].size < geometry.pendingBytes
                                            ? geometry.pendingBytes - p.pendingStage[0].size
                                            : 0;
            if (!needStage0 || p.extraMemoryBytes(geometry) + needStage0 <= State::extraMemoryBudget) {
                try {
                    if (p.pendingStage[0].size < geometry.pendingBytes) {
                        p.pendingStage[0] = {};
                        p.pendingStage[0] =
                            Buffer(p.context, geometry.pendingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
                    }
                    return {.flight = 0, .stagePending = true, .waitedAll = true, .ownsDeform = req.ownsDeform};
                } catch (const OutOfMemory&) {
                }
            }
        }
        return {.flight = 0, .stagePending = false, .waitedAll = true, .ownsDeform = req.ownsDeform};
    };
    const bool needsFullWait = studioBench || !geometry.skin.ranges().empty() || req.hasTrace ||
                               (p.rays && p.rays->ready() && req.rayShadowsEnabled) || req.hasPicks || req.hasFeed ||
                               req.enlarged || (p.weather && req.hasDrops) || req.hasDebug ||
                               req.hasExtension || req.hasLastPass ||
                               (geometry.pictures && geometry.pictures->needsInit());
    if (needsFullWait) {
        p.context.wait();
        return drainedPlan();
    }
    if (!p.context.inFlight())
        return drainedPlan();

    const unsigned flight = p.nextFlight;
    const uint64_t needInstances =
        flight && p.extraInstances.size < geometry.instances.size
            ? geometry.instances.size - p.extraInstances.size
            : 0;
    const uint64_t needStage =
        !geometry.pending.empty() && p.pendingStage[flight].size < geometry.pendingBytes
            ? geometry.pendingBytes - p.pendingStage[flight].size
            : 0;
    const uint64_t needPictures =
        flight && geometry.pictures && geometry.pictures->pending()
            ? geometry.pictures->pendingBytes(flight)
            : 0;
    if (p.extraMemoryBytes(geometry) + needInstances + needStage + needPictures > State::extraMemoryBudget) {
        p.context.wait();
        return drainedPlan();
    }

    p.context.waitSlot(flight);
    p.context.wait(camera.lastSerial);
    if ((geometry.deformation || p.skins.active()) && req.ownsDeform)
        p.context.wait(p.deformSerial);
    if (req.hasHud)
        p.context.wait(p.hudSerial);
    if (p.openSky && req.openSkyEnabled)
        p.context.wait(p.skySerial);
    if (p.weather && p.weather->activeWeather() && req.hasShelter)
        p.context.wait(p.weatherSerial);

    if (!p.context.inFlight())
        return drainedPlan();

    bool stagePending = false;
    bool grewInstances = false;
    try {
        if (flight && p.extraInstances.size < geometry.instances.size) {
            p.extraInstances =
                Buffer(p.context, geometry.instances.size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            bindBuffer(p.context.device, p.lightSets[flight], 1, storage, p.extraInstances);
            bindBuffer(p.context.device, p.sceneSets[flight], 1, storage, p.extraInstances);
            if (p.pages)
                p.pages->rebind(p.extraInstances, flight);
            grewInstances = true;
        }
        if (!geometry.pending.empty()) {
            if (geometry.pendingBytes && p.pendingStage[flight].size < geometry.pendingBytes) {
                p.pendingStage[flight] = {};
                p.pendingStage[flight] =
                    Buffer(p.context, geometry.pendingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            }
            stagePending = geometry.pendingBytes != 0;
        }
        if (geometry.pictures && geometry.pictures->pending())
            geometry.pictures->reserve(p.context, flight);
    } catch (const OutOfMemory&) {
        p.context.wait();
        if (grewInstances) {
            p.extraInstances = {};
            bindBuffer(p.context.device, p.lightSets[flight], 1, storage, geometry.instances);
            bindBuffer(p.context.device, p.sceneSets[flight], 1, storage, geometry.instances);
            if (p.pages)
                p.pages->rebind(geometry.instances, flight);
        }
        if (flight) {
            p.pendingStage[flight] = {};
            if (geometry.pictures)
                geometry.pictures->releaseExtra();
        }
        return drainedPlan();
    }
    return {.flight = flight, .stagePending = stagePending, .waitedAll = false, .ownsDeform = req.ownsDeform};
}

void TransportPasses::render(const detail::ViewPacket& packet, const detail::Constants& constants, const Lighting& light,
                             const Effects& effects, Geometry& geometry, unsigned view, const Hud* hud,
                             std::uint64_t mostLights, HostResolve* extension, ClusterPass* pool,
                             const UpscaleFrame* scale, FrameStats::Totals* stats, FlightPlan flightPlan) {
    auto& p = *state;
    auto* const picks = packet.picked.active() ? pool : nullptr; // Otherwise it only brings pages in.
    const unsigned flight = flightPlan.flight;
    const auto lightSet = p.lightSets[flight];
    const auto sceneSet = p.sceneSets[flight];
    auto& activeInstances = flight ? p.extraInstances : geometry.instances;
    const passes::stream::Frame stream(geometry.skin, packet.instances, geometry.draws.size(),
                                       geometry.vertices.size, activeInstances.size);
    // Keep skin staging on the existing drained path. Otherwise recording
    // only needs the buffer handle and can overlap a large coherent write.
    if (flight && !stream.skin.empty())
        throw std::logic_error("A Vulkan skin upload requires a drained scene");
    const auto bytes = std::as_bytes(stream.instances);
    const auto writable = stream.skin.empty() ? activeInstances.coherentWriteRange(bytes.size())
                                               : std::span<std::byte>{};
    InstanceUploads::Copy upload(p.uploads, writable, bytes);
    if (!upload.started()) {
        if (stream.skin.empty())
            activeInstances.write(bytes.data(), bytes.size());
        else
            geometry.upload(stream.instances);
    }
    auto& camera = view ? *p.feeds.cameras.at(view - 1) : *p.window;
    auto& flightImports = camera.imports;
    flightImports.retire([&](auto serial) { return p.context.finished(serial); });
    passes::FrameImports::Recording recording{flightImports};
    const auto extent = camera.color.extent;
    auto* upscale = scale ? camera.upscale.get() : nullptr;
    const bool fsr = scale && scale->fsr;
    if (scale && (!upscale || upscale->active() != fsr))
        throw std::logic_error("Prepare the Vulkan upscaling bridge before drawing");
    const bool temporal = !upscale && constants.finishBloom.w >= 4;
    const auto viewport = upscale ? upscale->viewport()
                        : temporal ? VkExtent2D{packet.temporal.width, packet.temporal.height}
                                   : extent;
    if (!viewport.width || !viewport.height || viewport.width > extent.width || viewport.height > extent.height)
        throw std::invalid_argument("Vulkan render viewport exceeds its camera");
    if (packet.view.screen.x != float(viewport.width) || packet.view.screen.y != float(viewport.height))
        throw std::invalid_argument("Prepare the Vulkan frame at the current camera size");
    auto frame = constants;
    auto* opened = p.openSky && effects.openSky.enabled() ? p.openSky.get() : nullptr;
    SkyMedia media{};
    if (opened) {
        opened->plan(view, effects.openSky, packet.camera,
                     passes::sky::inputs(frame, light, effects, packet.camera, {viewport.width, viewport.height}, packet.effectCut,
                                         p.samples),
                     camera.scene.a, camera.scene.b, camera.scene.depth);
        frame.reserved[0].w = passes::sky::atlasScale(effects, opened->scale());
        media = {&opened->shares(), opened->shadow(), opened->carried(), opened->lightning(),
                 opened->strike()};
    }
    if (p.openSky)
        bindTexture(p.context.device, sceneSet, 6, opened ? opened->atlas().view : p.environment.view);
    const bool pictured = passes::sky::pictured({.opened = opened != nullptr, .panorama = p.skyPicture.isPanorama(),
                                                 .atmosphere = p.skyPicture.isAtmosphere(), .fsr = fsr},
                                                packet.camera, effects);
    const bool cloudy = opened && pictured && opened->marched();
    auto opaque = p.thin.draws.partition(packet.opaque, effects.finish.debug == Finish::layers, p.thin.scene);
    const auto& source = geometry.source;
    const auto scatterFits = [&] {
        return passes::scatter::fits(view, p.scatter.fits(view, extent.width, extent.height),
                                     {extent.width, extent.height}, unsigned(p.samples), p.feeds.cameras.size(), passes::temporal::targetBudget, [&](unsigned index, bool) {
            const auto& feed = *p.feeds.cameras[index];
            return passes::temporal::targetBytes(feed.shape, unsigned(p.samples), false) + extraTargetBytes(index) -
                   (feed.copy ? p.copyBytes(feed.scene.a.extent) : 0) + 2 * feed.pendingField;
        });
    };
    const auto surfacePlan = passes::view::surfaces(source, opaque, packet, effects,
        {geometry.lobes ? int(p.solids.hosts.size()) : -1, p.lobedHosts, p.seeing, p.scatter.ready() && geometry.lobes && geometry.lobes->packed},
        scatterFits);
    const auto& [route, inspect, copies, scatterMode] = surfacePlan;
    p.scattering = scatterMode;
    const bool lobes = route.stock >= 0, copy = copies.first, blur = scatterMode == ScatterMode::blur;
    const auto behind = [&](const render::Material& m) { return detail::seesBehind(p.seeing, m.shader); };
    const auto glass = [&](const render::Material& m) { return lobes && detail::transmissive(m, route); };
    // A view without visible glass or a behind-reading surface needs no
    // scene pyramid. Keep it once requested, including across material edits.
    if (copy && !camera.copy) {
        const auto [w, h] = camera.scene.a.extent;
        camera.copy = std::make_unique<CopySets>(p.context, p.sceneBindings, p.copiedSlots,
                                                 p.copy.picture(p.shared(), {w, h}, !p.seeing.empty()),
                                                 p.copy.pairs() ? &camera.history : nullptr);
    }
    if (blur && !camera.skin[0]) {
        const auto size = camera.scene.a.extent;
        p.scatter.reserve(p.shared(), view, {size.width, size.height});
        const auto over = p.shared().over(hdr, p.samples);
        camera.skin = {framebuffer(p.context.device, p.skinPass, size,
                                   std::array{camera.scene.a.view, camera.scene.b.view, p.scatter.lit(view).view,
                                              p.scatter.pigment(view).view, camera.scene.depth.view}),
                       framebuffer(p.context.device, over, size, std::array{camera.scene.a.view})};
    }
    p.late.begin();
    opaque = p.late.partition(opaque, p.solidDraws, source, route, p.seeing, lobes, copy, blur);
    const bool foreground = po::foreground(!p.thin.draws.features.empty(), temporal, fsr);
    const detail::Holes cutOut(packet.instances, frame);
    const auto depthHolds = [&] {
        using Status = detail::PointDepthSupport;
        const auto asked = std::span<const unsigned>(packet.opaque).first(p.holes ? 0 : packet.opaque.size());
        return p.depthCoverage.complete(view != 0, p.thin.enabled, asked, source, route, p.seeing, cutOut,
                                        [&](const render::Material&, bool cut) { return cut ? Status::missing : Status::ready; });
    };
    const bool bounced = p.bounce.ready();
    // Decide at full capacity, so that a later edit of the scene cannot disable light points or contact shadows.
    const passes::lighting::Room room{bounced ? packet.pointsBegin() : render::lights::MAX_BYTES, mostLights,
                                      p.context.properties.limits.maxStorageBufferRange};
    const auto lightPlan = passes::view::lights(packet, effects, frame, room,
        {.points = p.canPoint, .contacts = p.contacts.ready(unsigned(p.samples)), .occlusion = p.occlusion.ready()}, depthHolds,
        mx::CoverageAddress::bounded32);
    const auto& [occlude, pointPlan, occluder, touching, pointsBegin, contactBegin] = lightPlan;
    const auto pointBytes = pointPlan.bytes;
    const auto pointFrame = detail::pointFrame(frame.vp, glm::vec3(frame.eyeTime), viewport.width, viewport.height, p.reversed,
                                               bounced && packet.diffuseField ? packet.diffuseBegin() / 4 : 0, unsigned(pointsBegin / 4), occlude,
                                               unsigned(frame.direction.w));
    const auto points = pointPlan.selected;
    const auto rayBytes = p.rays ? p.rays->prepare(geometry, packet.instances,
                                                   {packet.casters, packet.rayLevels, packet.choices}, effects, frame,
                                                   viewport, p.reversed, packet.lightWords, packet.shadowWords,
                                                   unsigned(contactBegin),
                                                   [&](VkDeviceSize end) {
                                                       if (bounced)
                                                           p.lightBuffer.reserve(p.shared(), end);
                                                       else
                                                           p.reserveLights(end, flight);
                                                   })
                                 : 0;
    const bool contact = passes::rays::contact(touching.any(), rayShadows());
    const auto contactPlan = contact ? lightPlan.contact(frame, packet, effects, p.reversed) : detail::ContactPlan{};
    p.lastContact = contact;
    p.lastContactLamps = contactPlan.count - unsigned(contactPlan.sun);
    const passes::lighting::Bounce bounceWork(packet.diffuseCells, packet.diffuseField, packet.diffuseWide,
                                              p.context.properties.limits.maxComputeWorkGroupCount[0]);
    const auto required = std::max<VkDeviceSize>(lightPlan.bytes(packet, contact, bounceWork), rayBytes);
    const Buffer* lights = &p.local[flight];
    if (bounced) {
        p.lightBuffer.reserve(p.shared(), std::max(required, passes::lighting::Upload(packet).prefixBytes()));
        lights = &p.lightBuffer.buffer();
        bindBuffer(p.context.device, sceneSet, 5, storage, *lights);
    } else
        p.writeLights(packet.lightWords, required, flight);
    if (pointBytes && pointsBegin + pointBytes > lights->size)
        throw std::logic_error("Vulkan light points require a reserved light buffer tail");
    detail::OcclusionFrame lens;
    if (p.occlusion.ready()) {
        frame.occlusion = p.occlusion.prepare(*p.effectContext, view, passes::view::seen(packet, camera.last), occlude, occluder, pointsBegin);
        const Buffer* const field = p.occlusion.field(view);
        bindBuffer(p.context.device, sceneSet, 13, storage, field ? *field : p.noOcclusion);
        if (p.occlusion.running())
            lens = p.occlusion.pending().lens(frame, p.reversed, packet.lampMoved, pointsBegin, lights->size);
    }
    // Targets with a monitor material never read their own output. A later
    // camera without a monitor material can see all earlier completed feeds.
    const bool monitors = view && camera.shape.material == UINT32_MAX && !p.feeds.monitors.sets.empty();
    const auto& materials = monitors ? p.feeds.monitors.sets : geometry.current();
    if (rayBytes)
        p.rays->bind(camera.scene.depth, *lights, materials);
    const auto& feedback = *mx::feedback(
        mx::resolve(fsr, upscale && !fsr),
        [&]() -> const Image* { return &camera.history[camera.write]; },
        [&]() -> const Image* { return &camera.scene.a; },
        [&] { return &upscale->feedback(); });
    const auto airView = passes::view::air(packet, effects, frame,
        opened ? passes::view::Sky{true, media.carried, media.lightning, media.shadow != nullptr} : passes::view::Sky{},
        light.ambient, p.distant, p.around, p.weather && p.weather->activeWeather(),
        p.fog.ready() ? p.fog.froxelBytes({viewport.width, viewport.height}) : 0);
    const auto& airPlan = airView.camera;
    if (p.weather)
        p.weather->prepare(view, airView, effects, frame, activeInstances, *lights, sceneSet, feedback, media);
    const bool drops = airPlan.work.drops.count;
    const auto* high = camera.high.get();
    const float white = high ? high->white : 0.f;
    const bool linear = p.mapping && p.mapping->prepare(view, effects, frame, camera.color, camera.history,
                                                       drops, high);
    const auto imageId = [](const Image& image) { return std::bit_cast<std::uint64_t>(image.image); };
    const auto shape = [](const Image& image) -> mx::Attachment {
        return {{image.extent.width, image.extent.height}, unsigned(image.sampleCount)};
    };
    mx::checkAttachments({viewport.width, viewport.height}, unsigned(p.samples), shape(camera.scene.depth),
                         shape(camera.scene.a), shape(camera.scene.b));
    const auto cameraInputs = [&] {
        return mx::Inputs{imageId(camera.scene.depth), imageId(camera.scene.a), imageId(camera.scene.b),
                          {imageId(camera.history[1 - camera.write]), imageId(camera.history[camera.write])},
                          fsr ? imageId(upscale->feedback()) : 0};
    };
    const auto contactBinding = [&]() -> mx::Binding {
        if (!contact) return {};
        const auto& z = camera.scene.depth;
        return {imageId(z), std::bit_cast<std::uint64_t>(z.view), {z.extent.width, z.extent.height},
                unsigned(z.sampleCount), std::bit_cast<std::uint64_t>(lights->buffer), lights->size, contactBegin, frame.contact};
    };
    const mx::Camera mixed(
        {.slot = view, .samples = unsigned(p.samples), .raster = {viewport.width, viewport.height},
         .output = {extent.width, extent.height}, .reverse = p.reversed, .points = bool(pointBytes),
         .traced = bool(rayBytes), .occlusion = p.occlusion.running(), .current = p.occlusion.current(),
         .upscale = fsr, .spatial = upscale && !fsr, .linear = linear},
        cameraInputs(), contact ? &contactPlan : nullptr, lights->size);
    mx::Recording cameraWork(p.cameraOrder, mixed, contactBinding());
    const auto meshBinding = [&] {
        return mr::Binding{cameraInputs(), {std::bit_cast<std::uint64_t>(geometry.vertices.buffer),
                                          std::bit_cast<std::uint64_t>(geometry.indices.buffer),
                                          std::bit_cast<std::uint64_t>(activeInstances.buffer)}};
    };
    // MaterialPass selects host and lobe programs inside the indexed
    // batch. The retained lists above already contain every late draw.
    const mr::Surfaces materialPass(cameraWork, meshBinding().mesh, source, 0, route, p.seeing);
    const auto& picture = view ? camera.color : display();
    const auto destination = imageId(picture);
    const auto planned = mixed.output(destination); // Known at preflight, before recording the scene.
    const po::Composition composition(
        {destination, {extent.width, extent.height}, std::uint32_t(picture.format), high != nullptr, white},
        planned.presents(), planned.bind(imageId(feedback)), linear ? imageId(p.mapping->picture(view)) : 0,
        {foreground, drops, linear && p.mapping->defocused(), planned.linear});
    const bool fogged = airPlan.fogged;
    if (fogged && !p.weather && p.fogAir.size < airView.table.bytes) {
        p.context.wait();
        p.fogAir = Buffer(p.context, airView.table.bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Placement::local);
    }
    const auto& air = p.weather ? p.weather->volume() : fogged ? p.fogAir : p.air;
    if (p.fog.ready() && !p.weather && std::exchange(p.boundAir[flight], air.serial) != air.serial)
        bindBuffer(p.context.device, sceneSet, 12, storage, air);
    passes::fog::Pending fogWork; // An abandoned list drops it.
    decltype(p.fog)::Loans fogLoans;
    decltype(p.fog)::Work fogSteps{};
    if (fogged) {
        auto& effect = *p.effectContext;
        fogLoans = {.frame = effect.source(p.constants[flight]), .lights = {effect.source(*lights)}, .normals = {effect.source(p.sun->a)},
                    .volume = {effect.source(air), true}};
        if (p.pages) {
            const auto [layers, serial] = p.pages->layers();
            fogLoans.pageTable = effect.source(p.pages->table(flight)), fogLoans.pageDepth = {{.view = layers, .serial = serial}};
        }
        if (airPlan.clear)
            fogLoans.sky = EffectContext::Lent{effect.source(*media.shares)}, fogLoans.skyAt = AirVolume::fog;
        fogSteps = p.fog.prepare(effect, view, passes::view::fogOf(packet, effects, frame, airView), fogLoans, fogWork);
    } else if (p.fog.ready())
        p.fog.disable(view, fogWork);
    if (p.volumes)
        p.volumes->prepare(packet, effects, frame, airView, camera.scene.a, camera.scene.depth, *lights, air, media.shadow,
                           media.shares, flight);
    const bool smoke = p.volumes && p.volumes->frame().any();
    const auto previous = fsr ? upscale->previous() : VK_NULL_HANDLE;
    const bool reflectionCut = passes::reflection::cut(
        packet.effectCut, fsr, packet.view.reset, {.valid = camera.last.color(), .previous = bool(previous),
                                           .wasEnlarged = camera.enlarged, .enlarged = bool(upscale)});
    const bool reflecting =
        camera.reflection &&
        camera.reflection->prepare(*p.reflections, packet.camera, effects, frame, reflectionCut,
                                   packet.view.sampling == render::Sampling::temporal,
                                   airPlan.work.ground, viewport, packet.mirror, sceneSet, flight);
    if (copy)
        camera.copy->prepare(sceneSet, camera.write, reflecting);
    const po::Overlays overlays(view, packet.outline.active(), packet.debug.active(), hud && !hud->empty(), effects.lastPass != nullptr);
    if (overlays.debug) {
        if (!p.debug)
            throw std::invalid_argument("Effects::debugDraw requires Quality::debugDraw");
        p.debug->prepare(p.context, packet.debug, feedback.view, white);
    }
    if (overlays.outline) {
        if (!p.outlines.ready())
            throw std::invalid_argument("Effects::outlines requires Quality::outlineSamples");
        glm::uvec2 largest(p.window->shape.width, p.window->shape.height);
        for (const auto& feed : p.feeds.cameras)
            largest = glm::max(largest, glm::uvec2(feed->shape.width, feed->shape.height));
        p.outlines.prepare(p.shared(), view, packet.outline, {extent.width, extent.height}, largest, high != nullptr);
    }
    const bool last = overlays.last;
    // The host gets one colour target, including when ordinary resolve
    // writes a second attachment for history.
    const bool shapes = overlays.separate(foreground, linear);
    if (shapes && !high && !p.windowOverlay)
        p.windowOverlay = overlayPass(p.context.device, output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    const VkFramebuffer mapped = drops                  ? p.mapping->foreground(view, p.weather->overlay())
                                 : foreground && linear ? p.mapping->foreground(view, p.support.linearPass)
                                                        : VK_NULL_HANDLE;
    const auto& overlayTarget = high ? high->overlay : view ? p.feedOverlay : p.windowOverlay;
    if (shapes && !high && !camera.overlayFrame)
        camera.overlayFrame =
            framebuffer(p.context.device, overlayTarget, extent, std::array{camera.color.view});
    auto* overlay = overlays.hud ? p.prepareHud(*hud, geometry, shapes) : nullptr;
    p.constants[flight].write(&frame, sizeof(frame));
    const auto shadeThin = foreground && fsr ? p.support.foreground.get() : nullptr;
    if (shadeThin)
        shadeThin->prepare(p.context.device, frame, extent,
                           !p.thin.draws.radialCoverage && !effects.continuousLighting, sceneSet,
                           camera.sets[flight][1 - camera.write], feedback.view);
    const auto thinResolve = shadeThin ? shadeThin->resolve : camera.sets[flight][1 - camera.write];

    const auto& ranges = packet.ranges.empty() ? geometry.draws : packet.ranges;
    auto* const plan = &packet.hidden;
    const bool test = plan->active();
    const bool custom =
        extension && extension->prepare(frame, light.ambient, effects.resolve, packet.field, camera.scene.a.view,
                                        camera.scene.b.view, camera.history[1 - camera.write].view, flightImports.field);
    auto cmd = flightPlan.waitedAll ? p.timing.begin() : p.timing.beginSlot(flight);
    p.shared().open();
    Pages::Recording pageRecording(p.context, picks || last ? nullptr : p.pages, constants, geometry, lobes);
#ifdef ENGINE_STUDIO_BENCHMARK
    if (p.studio)
        p.studio->begin(cmd);
#endif
    // What the host changed, before the first step.
    if (geometry.pictures)
        geometry.pictures->upload(p.context, cmd, flight);
    if (geometry.terrain)
        geometry.terrain->record(p.shared(), EffectContext::Recorder(cmd));
    if (overlay)
        overlay->upload(cmd);
    if (pool)
        pool->record(cmd);
    if (custom) {
        p.timing.pass("Field and resolve inputs");
        extension->encode(cmd);
    }
    if (!camera.last.color()) {
        p.timing.pass("Clear history");
        clearSampled(cmd, camera.history[1 - camera.write], 0);
    }
    const bool advance = p.volumes && p.volumes->advancing();
    passes::volume::Pending gasWork; // An abandoned list drops it.
    const bool indirect = bounced && packet.diffuseOffset && !packet.diffuseReuse && packet.diffuseCells;
    const bool reuseEarlyDepth = test && !picks && !p.trace && p.depthLoadPass.value != VK_NULL_HANDLE;
    const bool reuseOpaqueDepth = mr::separateDepth(
        reuseEarlyDepth && !mixed.prepass && p.afterDepth.value != VK_NULL_HANDLE, inspect, effects.jointFiltering);
    const passes::visibility::Recovery recovery{picks && picks->again(), test,
                                                reuseEarlyDepth && (mixed.prepass || reuseOpaqueDepth)};
    passes::visibility::Rounds rounds(p.standing, picks ? &packet.picked : nullptr, *plan, geometry.draws.size(), recovery);
    const passes::GatheredDraws gathered{p.standing, unsigned(packet.picked.parts[gpu::clusters::PICTURE].bins.size()),
                                         picks ? picks->argumentBytes() : 0, p.own, p.stand};
    bool copied = false;
    DrawSources drawSources{.triangles = geometry.indices.buffer};
    if (test) {
        const auto [listed, objects, commands] = p.hiding.drawn(*p.effectContext, view);
        drawSources.expected = listed.buffer, drawSources.listed = listed.offset;
        drawSources.counted = objects.buffer, drawSources.tested = commands.buffer;
    }
    if (picks)
        picks->lend(drawSources);
    using Recorder = SceneRecorder<>;
    const auto drawWith = [&](Recorder& to, std::span<const unsigned> ids, VkPipelineLayout layout, const MaterialPass& programs,
                              FrameStats::Pass* counts, bool prepassed = false, std::span<const render::Draw> split = {}) {
        const auto& solids = fsr ? p.scaled->solids : p.solids;
        const auto& scatter = fsr ? p.scaled->scatter : p.scatterSurface;
        const auto& probes = fsr ? p.scaled->pointSolids : p.pointSolids;
        const auto* holes = p.holes ? (fsr ? &p.scaled->holes : &*p.holes) : nullptr;
        auto* const clusters = &programs == &solids                ? &p.gathered
                               : &programs == &scatter             ? &p.gatheredScatter
                               : probes && &programs == &*probes   ? &p.gatheredPoints
                               : p.depth && &programs == &*p.depth ? &p.gatheredDepth
                               : &programs == holes                ? &p.gatheredCut
                                                                   : nullptr;
        const ClusterDraw::Selection selection{programs, lobes, effects.finish.debug == int(PictureLayer::clusters),
                                               copied ? camera.copy.get() : nullptr, p.seeing,
                                               fsr && clusters != &p.gatheredDepth};
        passes::record(to, {split.empty() ? std::span<const render::Draw>(ranges) : split, geometry.runs,
                            test ? plan : nullptr, counts, clusters ? &gathered : nullptr}, ids,
                       [&](unsigned material, bool collected) {
            if (collected)
                return clusters->surface(*picks, geometry, materials, material, selection);
            auto bound = surface(programs, layout, geometry, materials, material, lobes, prepassed);
            const auto& m = source.materials.at(material);
            if (copied)
                bound.table.scene = camera.copy->set(glass(m), behind(m));
            if (&programs == &scatter)
                bound.table.more = geometry.lobes->sets.at(material);
            return bound;
        });
    };
    // A list with a recorder of its own, for a pass that has no other.
    const auto draw = [&](std::span<const unsigned> ids, VkPipelineLayout layout, const MaterialPass& programs,
                          FrameStats::Pass* counts, std::span<const render::Draw> split = {}) {
        Recorder to(p.context, cmd, drawSources);
        drawWith(to, ids, layout, programs, counts, false, split);
    };

    const auto drawSky = [&](bool mirrored = false) {
        if (!pictured)
            return;
        if (opened) {
            opened->draw(cmd, mirrored);
        } else {
            EffectContext::Scene behind{cmd};
            p.skyPicture.draw(behind, p.reversed);
        }
    };
    const auto bindScene = [&] {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.sceneLayout, 0, 1, &sceneSet, 0, nullptr);
    };
    // Whatever draws the camera's surfaces starts with this. The capture for reflections puts sets of its own in the place.
    bool started = false;
    const auto startScene = [&] {
        if (std::exchange(started, true))
            return;
        p.context.bindVertex(cmd, 1, p.numbers.buffer, 0, sizeof(uint32_t));
        geometry.bindLight(cmd);
        bindScene();
        if (p.trace)
            p.trace->bind(cmd, p.sceneLayout);
    };
    const auto drawDepth = [&](bool load = false) {
        startScene();
        beginDepth(cmd, load ? p.depthLoadPass : p.depthPass, camera.prepass, viewport, p.reversed, load);
        // Thin draws and per-sample cutouts write depth in the full camera pass.
        // They still cast shadows. A fragment without a matching ray depth uses maps.
        const mr::DepthPrograms<State::Sides> alone{&p.depth.value(), p.holes ? (fsr ? &p.scaled->holes : &*p.holes) : nullptr};
        Recorder to(p.context, cmd, drawSources);
        // Skin shades in a pass of its own, but its surface belongs to this
        // depth. Shadow masks, light points and occlusion all read it.
        for (const std::span<const unsigned> surfaces : {opaque, std::span<const unsigned>(p.late.skin)})
            materialPass.depth(meshBinding(), surfaces, cutOut, nullptr, [&](auto, mr::Program) { return alone; },
                               [&](auto ids, const auto& pair, mr::Program) { drawWith(to, ids, p.sceneLayout, pair, nullptr); });
        vkCmdEndRenderPass(cmd);
    };
    const auto drawOcclusion = [&] {
        auto& effect = *p.effectContext;
        EffectContext::Recorder recorder(cmd);
        p.occlusion.record(effect, recorder, view, {.depth = {effect.source(camera.scene.depth)}, .motion = {effect.source(camera.scene.b)},
                                                    .light = {effect.source(*lights)},
                                                    .clouds = effect.source(media.shadow ? *media.shadow : p.noOcclusion)}, lens);
    };
    const auto drawThin = [&](bool marked) {
        p.thin.draw(cmd, geometry, marked, [&](auto ids, auto splitRanges) {
            draw(ids, p.sceneLayout,
                 marked ? p.support.sides
                 : fsr  ? p.scaled->solids
                        : p.solids,
                 stats ? &stats->opaque : nullptr, splitRanges);
        });
    };
    const auto blended = [&](std::span<const unsigned> ids, const State::Sides& pair) {
        draw(ids, p.sceneLayout, pair, stats ? &stats->transparent : nullptr);
    };
    const auto shading = [&]([[maybe_unused]] bool ends) {
#ifdef ENGINE_STUDIO_BENCHMARK
        if (p.studio)
            p.studio->mark(cmd, ends ? StudioTimer::shaded : StudioTimer::shade);
#endif
    };
    auto maskPlan = passes::bridge::masks(fsr, bool(copy), cloudy, smoke, reflecting);
    const auto reflected = [&] { return reflecting ? camera.reflection->reflected() : VK_NULL_HANDLE; };
    bool inside = false; // A pass over the scene is open.
    const auto leave = [&] {
        if (std::exchange(inside, false))
            vkCmdEndRenderPass(cmd);
    };
    // With an upscaler blended surfaces also mark what they cover.
    const auto enter = [&](bool marks) {
        if (std::exchange(inside, true))
            return;
        if (marks)
            upscale->beginMasks(cmd, true);
        else
            beginPass(cmd, p.resumeScene, camera.scene.frame, viewport, {}, true);
        bindScene();
    };
    const bool posing = p.skins.posing(), deforms = posing || (geometry.deformation && geometry.deformation->active());
    const auto recordStep = [&](fo::Step step) {
        switch (step) {
        case fo::sky:
            p.timing.pass("Sky light");
            opened->encode(cmd);
            break;
        case fo::lights: {
            p.timing.pass("Light uploads");
            auto& effect = p.shared();
            EffectContext::Recorder recorder(cmd);
            const auto shares = media.shares ? effect.source(*media.shares) : EffectContext::Source{};
            p.lightBuffer.record(effect, recorder, packet, lights->size,
                                 {.sky = media.shares ? &shares : nullptr, .skyScale = frame.reserved[0].w, .clouds = media.shadow && p.clearSky.buffer});
            break;
        }
        case fo::smoke:
            if (advance) {
                p.timing.pass("Fire and smoke");
                p.volumes->step(cmd, *packet.volumes, gasWork);
            }
            break;
        case fo::edits:
#ifdef ENGINE_STUDIO_BENCHMARK
            if (p.studio)
                p.studio->mark(cmd, StudioTimer::light);
#endif
            if (flightPlan.stagePending && !geometry.pending.empty()) {
                p.timing.pass("Geometry edits");
                auto& stage = p.pendingStage[flight];
                geometry.stageEdits(stage);
                VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                before.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                before.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd,
                                     VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &before, 0, nullptr, 0, nullptr);
                geometry.copyEdits(cmd, stage);
                VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                after.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                after.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
                                      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                      VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     0, 1, &after, 0, nullptr, 0, nullptr);
            }
            break;
        case fo::pose:
            if (deforms) {
                p.timing.pass("Deformation");
                if (p.context.inFlight()) {
                    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                    ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                    ready.dstAccessMask =
                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                    VkPipelineStageFlags prior = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                                 VK_PIPELINE_STAGE_TRANSFER_BIT;
                    if (p.context.rayQueries)
                        prior |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
                    vkCmdPipelineBarrier(cmd, prior,
                                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1,
                                         &ready, 0, nullptr, 0, nullptr);
                }
            }
            if (posing) {
                EffectContext::Recorder recorder(cmd);
                p.skins.record(p.shared(), recorder, Skins::tail(p.shared(), geometry.vertices, geometry.skin.offset(), geometry.skin.bindPose().size()));
                // Vertex fetch, ray inputs, the next pose and a scene copy can all read these bytes.
                VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                ready.srcAccessMask = p.skins.direct() ? VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
                ready.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
                vkCmdPipelineBarrier(cmd, p.skins.direct() ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &ready, 0, nullptr, 0, nullptr);
            }
            geometry.use(cmd);
            break;
        case fo::trees:
            if (p.trace) {
                p.timing.pass("Ray tracing structures");
                p.trace->encode(cmd);
            }
            if (p.rays && p.rays->pending()) {
                p.timing.pass("Ray acceleration structures");
#ifdef ENGINE_STUDIO_BENCHMARK
                if (p.studio)
                    p.studio->mark(cmd, StudioTimer::trees);
#endif
                p.rays->build(cmd);
#ifdef ENGINE_STUDIO_BENCHMARK
                if (p.studio)
                    p.studio->mark(cmd, StudioTimer::built);
#endif
            }
            break;
        case fo::bounce: {
            p.timing.pass("Bounce light");
            auto& effect = p.shared();
            EffectContext::Recorder recorder(cmd);
            p.bounce.record(effect, recorder, {.frame = effect.source(p.constants[flight]), .light = {effect.source(*lights), true},
                                               .clouds = effect.source(media.shadow ? *media.shadow : p.clearSky)},
                            passes::lighting::Bounce(packet.diffuseCells, packet.diffuseField, packet.diffuseWide));
            break;
        }
        case fo::pages:
            p.timing.pass("Shadow pages");
            if (const auto middle = pageRecording.commands()) {
                cmd = p.timing.split(middle);
                geometry.bindMesh(cmd);
            } else {
                const Pages::Clusters taken{picks, rounds, gathered};
                p.pages->encode(cmd, frame, geometry, lobes, picks ? &taken : nullptr);
                rounds.leave();
            }
            break;
        case fo::sun:
            p.timing.pass("Reflective shadow map");
            beginPass(cmd, p.sunPass, p.sun->frame, p.sun->a.extent, {}, true);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.sunLayout, 0, 1, &lightSet, 0,
                                    nullptr);
            draw(packet.shadows[0], p.sunLayout, p.light, nullptr);
            vkCmdEndRenderPass(cmd);
            break;
        case fo::air:
            if (p.weather) {
                p.timing.pass("Weather");
                p.weather->encode(cmd, geometry);
            }
            break;
        case fo::fog:
            if (fogged) {
                p.timing.pass("Fog");
                EffectContext::Recorder recorder(cmd);
                p.fog.record(recorder, fogSteps, fogLoans);
            }
            if (airPlan.clear)
                opened->farAir(cmd, p.weather->volume(), p.weather->table());
            break;
        case fo::smokeLight:
            if (smoke) {
                p.timing.pass("Light on smoke");
                p.volumes->shine(cmd);
            }
#ifdef ENGINE_STUDIO_BENCHMARK
            if (p.studio)
                p.studio->mark(cmd, StudioTimer::scene);
#endif
            break;
        case fo::clusters:
            p.timing.pass("Pick clusters");
            picks->camera(cmd);
            break;
        case fo::surfaces: {
            const auto capture = [&](VkCommandBuffer, std::span<const unsigned> ids, mr::Capture) {
                Recorder to(p.context, cmd, drawSources);
                detail::drawOpaque(
                    ids, cutOut, fsr ? p.scaled->solids : p.solids, p.cutouts,
                    [&](auto part, const State::Sides& pair) {
                        drawWith(to, part, p.sceneLayout, pair, nullptr);
                    },
                    effects.jointFiltering ? &p.integrated.value() : nullptr);
            };
            // Later steps never read this depth. A whole one replaces it, or the solid surfaces start with none.
            (void)materialPass.capture(packet, opaque, ranges, p.receivers, rounds, {},
                [&](mr::Target target, const auto& emit, const auto&) {
                    if (target == mr::Target::mirror) {
                        p.timing.pass("Mirrored view");
                        camera.reflection->beginMirror(*p.reflections, cmd, packet.mirror);
                    } else {
                        p.timing.pass("Reflection surfaces");
                        beginPass(cmd, p.scenePass, camera.scene.frame, viewport, {}, true, p.reversed ? 0.f : 1.f);
                    }
                    emit(cmd);
                    if (p.split) {
                        vkCmdNextSubpass(cmd, VK_SUBPASS_CONTENTS_INLINE);
                        vkCmdNextSubpass(cmd, VK_SUBPASS_CONTENTS_INLINE);
                    }
                    vkCmdEndRenderPass(cmd);
                },
                [&](VkCommandBuffer, mr::Target target) {
                    const bool mirror = target == mr::Target::mirror;
                    startScene();
                    if (!mirror && !recovery.clusters) { // The object test of this view has not run yet. See fo::captureLeads.
                        rounds.camera(gpu::clusters::Current::Rounds::first);
                        rounds.untested();
                    }
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.sceneLayout, 0, 1,
                                            &(mirror ? p.reflections->mirrorSets : p.reflections->surfaceSets)[flight], 0, nullptr);
                },
                [](VkCommandBuffer, auto, auto) {}, capture, [&](VkCommandBuffer) { drawSky(true); });
            started = false;
            break;
        }
        case fo::reflections: {
            p.timing.pass("Trace reflections");
            auto& effect = *p.effectContext;
            // FSR returns exposed colour and physical receiver depth in its result, apart from the ordinary pair.
            const auto& before = previous ? upscale->feedback() : camera.history[1 - camera.write];
            camera.reflection->encode(effect, *p.reflections, cmd,
                                      {{effect.source(camera.scene.a)}, {effect.source(camera.scene.b)}, {effect.source(before)}}, camera.write);
            break;
        }
        case fo::visibility:
            rounds.recover([&] {
                p.timing.pass("Visibility depth");
                if (test)
                    drawSources.numbers = p.numbers.buffer;
                drawDepth(false);
            }, [&] {
                p.timing.pass("Depth pyramid");
                auto& effect = *p.effectContext;
                EffectContext::Recorder recorder(cmd);
                p.farthest.record(effect, recorder, view, unsigned(p.samples), {effect.source(camera.scene.depth)});
            }, [&] {
                p.timing.pass("Recover clusters");
                picks->recover(cmd);
            }, [&] {
                p.timing.pass("Occlusion culling");
                EffectContext::Recorder recorder(cmd);
                p.hiding.record(*p.effectContext, recorder, p.farthest.texels(view));
            }, [&](bool missing) {
                if (missing) {
                    p.timing.pass("Depth");
                    drawDepth(true);
                }
                if (recovery.reload)
                    cameraWork.stored(cameraInputs(), mx::Producer::visibility);
            });
            break;
        case fo::depth:
            if (cameraWork.needsDepth()) {
                p.timing.pass("Depth");
                drawDepth(false);
                cameraWork.stored(cameraInputs(), mx::Producer::fill);
            }
            break;
        case fo::contacts:
            shading(false);
            cameraWork.shade(contactBinding(), [&](const auto& work) {
                p.timing.pass("Contact shadows");
                auto& effect = *p.effectContext;
                EffectContext::Recorder recorder(cmd);
                p.contacts.record(effect, recorder, view, unsigned(p.samples), {effect.source(camera.scene.depth)},
                                  {effect.source(*lights), true}, work);
            });
            shading(true);
            break;
        case fo::rays:
            shading(false);
            p.timing.pass("Ray shadows");
            cameraWork.sample(cameraInputs(), mx::Reader::rays, [&] { p.rays->encode(cmd); });
            shading(true);
            break;
        case fo::points:
            p.timing.pass("Light points");
            cameraWork.sample(cameraInputs(), mx::Reader::points, [&] {
                auto& effect = *p.effectContext;
                const auto& z = camera.scene.depth;
                EffectContext::Recorder recorder(cmd);
                p.points.record(effect, recorder, view, unsigned(p.samples), {effect.source(z)}, {effect.source(*lights), true},
                                pointFrame, passes::lighting::draws(pointPlan));
            });
            break;
        case fo::ambient:
            p.timing.pass("Ambient occlusion");
            cameraWork.sample(cameraInputs(), mx::Reader::ambient, drawOcclusion);
            break;
        case fo::opaque: {
            const bool matchingCoverage = mr::separateDepth(
                p.context.setDepthWrite && p.holes && !test && !picks, inspect, effects.jointFiltering);
            const auto opaqueDepth = cameraWork.opaque(cameraInputs(), contactBinding(),
                                                       copy || smoke || blur || cloudy, matchingCoverage);
            if (opaqueDepth.load == graph::Load::load)
                restoreDepth(cmd, camera.scene.depth);
            startScene();
            p.timing.pass("Opaque");
            beginPass(cmd, opaqueDepth.load == graph::Load::load ? p.afterDepth : p.scenePass, camera.scene.frame,
                      viewport, {}, true, opaqueDepth.clear);
            inside = true;
            mr::solids(p.thin.draws, foreground, fogged, airPlan.work.misty,
                [&] {
                    // Only a complete, unfiltered depth pass covers both solid and alpha-tested
                    // draws. Keep the same depth comparison and preserve all partial paths.
                    const bool prepassed = opaqueDepth.solid == graph::Access::depthRead;
                    Recorder to(p.context, cmd, drawSources);
                    materialPass.opaque(meshBinding(), opaque, p.late, copy, blur, [&](auto run, mr::Program) {
                        detail::drawOpaque(
                            run, cutOut,
                            inspect         ? p.layers.value()
                            : fsr           ? (points.probes ? p.scaled->pointSolids.value() : p.scaled->solids)
                            : points.probes ? p.pointSolids.value()
                                            : p.solids,
                            inspect ? p.maskedLayers : p.cutouts,
                            [&](auto ids, const State::Sides& pair) {
                                drawWith(to, ids, p.sceneLayout, pair, stats ? &stats->opaque : nullptr, prepassed);
                            },
                            effects.jointFiltering && !inspect ? &p.integrated.value() : nullptr);
                    });
                    if (test) {
                        drawSources.numbers = VK_NULL_HANDLE;
                        rounds.untested();
                        p.context.bindVertex(cmd, 1, p.numbers.buffer, 0, sizeof(uint32_t));
                        p.hiding.close(*p.effectContext, *plan);
                    }
                },
                drawThin,
                [&] {
                    drawSky();
                    if (inspect && !packet.transparent.empty())
                        p.timing.pass("Transparent");
                    if (inspect)
                        blended(packet.transparent, p.layers.value());
                    if (p.split)
                        vkCmdNextSubpass(cmd, VK_SUBPASS_CONTENTS_INLINE);
                },
                [&] { p.fog.background({cmd}, p.reversed); }, [&] { p.weather->background(cmd, p.reversed); });
            break;
        }
        case fo::skin: {
            leave();
            p.timing.pass("Subsurface scattering");
            beginScatter(cmd, p.skinPass, camera.skin[0], viewport);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.lobeLayout, 0, 1, &sceneSet, 0,
                                    nullptr);
            draw(p.late.skin, p.lobeLayout, fsr ? p.scaled->scatter : p.scatterSurface,
                 stats ? &stats->opaque : nullptr);
            vkCmdEndRenderPass(cmd);
            auto& effect = *p.effectContext;
            EffectContext::Recorder recorder(cmd);
            p.scatter.record(effect, recorder, view, packet.scatter, frame.vp, {viewport.width, viewport.height},
                             {effect.source(camera.scene.b)}, {.pass = effect.over(hdr, p.samples), .frame = camera.skin[1]});
            break;
        }
        case fo::snapshot:
            if (fsr)
                leave();
            // The attachment clear and cloud reset also run on cold frames.
            maskPlan.begin(true, true,
                           [&] { upscale->masks(cmd, reflected(), reflecting && camera.reflection->reusesHistory()); },
                           [&] { upscale->clouds(cmd, pictured ? opened : nullptr, packet.view.reset || !camera.last.color()); },
                           [&] { upscale->snapshot(cmd); });
            break;
        case fo::clouds:
            leave();
            p.timing.pass("Clouds");
            opened->over(cmd, sceneSet);
            break;
        case fo::front: {
            if (copy)
                leave();
            const auto distance = [&](unsigned id) {
                return detail::drawDistance(source, packet.instances, packet.camera, id);
            };
            const auto drawGas = [&](size_t from, size_t to) {
                p.timing.pass("Smoke over the scene");
                p.volumes->draw(cmd, from, to);
            };
            const auto transparent = [&](std::span<const unsigned> ids) {
                if (ids.empty())
                    return;
                p.timing.pass("Transparent");
                Recorder to(p.context, cmd, drawSources);
                const auto emitBlend = [&](std::span<const unsigned> part, const State::Sides& pair) {
                    drawWith(to, part, p.sceneLayout, pair, stats ? &stats->transparent : nullptr);
                };
                const bool apart = !p.split && p.invalidated;
                materialPass.blended(ids, std::span(std::as_const(packet.instances)), apart,
                                     [&](auto part) { emitBlend(part, fsr ? p.scaled->emitters : *p.invalidated); },
                                     [&](auto part, mr::Program) { emitBlend(part, apart && fsr ? p.scaled->blends : p.blends); });
                if (!apart && p.alternate)
                    emitBlend(ids, *p.alternate);
            };
            const auto currentCopy = [&] {
                return tx::Binding{view, imageId(camera.scene.a), imageId(camera.copy->picture.colour),
                                   imageId(camera.copy->picture.distance)};
            };
            const auto copyScene = [&](tx::Version version, bool measured) {
                leave();
                if (version == tx::Version::opaque)
                    p.timing.pass("Opaque copy");
                auto& effect = p.shared();
                const auto& picture = camera.copy->picture;
                decltype(p.copy)::Loans lent{.frame = effect.source(p.constants[flight]), .colour = {effect.source(camera.scene.a)},
                                             .motion = {effect.source(camera.scene.b)}, .depth = {effect.source(camera.scene.depth)}};
                if (camera.copy->paired()) {
                    const auto& travel = camera.history[camera.write];
                    lent.travel = {effect.source(travel)}, lent.beside = effect.second(travel);
                }
                EffectContext::Recorder recorder(cmd);
                p.copy.record(effect, recorder, view, unsigned(p.samples), picture,
                              tx::Pyramid(picture.size, {viewport.width, viewport.height}, picture.levels,
                                          lent.travel ? picture.size : rhi::Extent{}),
                              lent, measured);
                copied = true;
                if (version == tx::Version::opaque && p.late.writesDepth())
                    p.timing.pass("Transmission");
            };
            const auto transmit = [&](tx::Draws ids, tx::Version) {
                enter(false);
                draw(ids, p.sceneLayout, fsr ? p.scaled->solids : p.solids, stats ? &stats->opaque : nullptr);
            };
            const bool layered = inspect && !smoke; // solids() has drawn the blended surfaces.
            // Smoke must sample opaque depth. End the scene pass for each layer,
            // then reload the scene only when another blended surface follows.
            tx::Sequence(copies, p.late).layers(mixed, {source, packet.instances, frame.vp, {viewport.width, viewport.height}},
                layered ? tx::Draws{} : tx::Draws(packet.transparent), smoke ? &p.volumes->frame() : nullptr, p.seeing, route, distance,
                currentCopy, copyScene, transmit, transmit,
                [&](auto ids) { enter(fsr), transparent(ids); },
                [&](size_t from, size_t to) { leave(), drawGas(from, to); }, [&] { p.volumes->depthChanged(); },
                [&] {
                    if (p.split) // Its other subpasses follow.
                        enter(false);
                    if (!fsr)
                        return;
                    leave();
                    upscale->beginMasks(cmd);
                    if (maskPlan.volumes)
                        reactiveGas(cmd, p.volumes->frame(), viewport);
                    bindScene();
                    inside = true;
                });
            if (p.split && p.lit && layered)
                vkCmdNextSubpass(cmd, VK_SUBPASS_CONTENTS_INLINE);
            if (!inspect && p.split && p.lit) {
                // Devices without independentBlend replay only the motion invalidation.
                // The zero/zero blend keeps the depth lane and drops the stale velocity.
                vkCmdNextSubpass(cmd, VK_SUBPASS_CONTENTS_INLINE);
                if (p.alternate)
                    blended(packet.transparent, *p.invalidated);
                else
                    detail::splitEmitters(packet.transparent, std::span(packet.instances),
                                          [&](auto ids, bool emitter) {
                                              if (emitter)
                                                  blended(ids, *p.invalidated);
                                          });
            }
            leave();
            copied = false;
            break;
        }
        case fo::masks:
            maskPlan.finish([&] { upscale->composite(cmd); }, [&] { upscale->save(cmd, reflected()); }, [] {});
            break;
        case fo::nextAmbient:
            p.timing.pass("Ambient occlusion");
            drawOcclusion();
            break;
        }
        return true;
    };
    const fo::Has has{.sky = opened != nullptr, .lights = bounced, .bounce = indirect, .pages = p.pages && p.pages->changed(),
                      .sun = !p.trace, .clusters = picks != nullptr, .reflections = reflecting, .skin = blur, .clouds = cloudy};
    if (recovery.clusters) // Neither ends early.
        (void)fo::record<fo::vulkanAgain>(has, mixed, recordStep);
    else
        (void)fo::record<fo::vulkan>(has, mixed, recordStep);
#ifdef ENGINE_STUDIO_BENCHMARK
    if (p.studio)
        p.studio->mark(cmd, StudioTimer::resolve);
#endif
    const auto delivery = cameraWork.output(cameraInputs(), destination);
    const auto drawResolve = [&] {
        if (fsr) {
            p.timing.pass("FSR 3.1");
            upscale->encode(cmd, *scale, frame, packet.camera, p.reversed, packet.view.reset || !camera.last.color());
        }
        if (upscale)
            p.timing.pass(fsr ? render::ProfileName("Upscale finish") : render::ProfileName("Spatial upscale"));
        else if (linear)
            p.timing.pass("Resolve and output");
        else if (temporal)
            p.timing.pass("Temporal resolve");
        else
            p.timing.pass("Resolve");
        if (temporal && camera.last.color()) {
            // A queue fence protects descriptor reuse. Make the previous resolve's
            // storage writes visible to this resolve as it exchanges the two fields.
            VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &memory, 0, nullptr, 0, nullptr);
        }
        if (delivery.linear && delivery.resolve != mx::Resolve::stock) {
            upscale->finish(cmd, p.mapping->beginLinear(cmd, view, camera.write));
            vkCmdEndRenderPass(cmd);
        } else if (delivery.linear)
            p.mapping->resolve(cmd, view, camera.write, camera.sets[flight][camera.write]);
        else {
            beginPass(cmd, delivery.presents() ? p.outputPass : p.feedPass, camera.frames[camera.write], extent, {}, true, -1.f);
            if (delivery.resolve != mx::Resolve::stock)
                upscale->finish(cmd);
            else if (custom)
                extension->draw(cmd);
            else {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.resolve);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.resolveLayout, 0, 1,
                                        &camera.sets[flight][camera.write], 0, nullptr);
                vkCmdDraw(cmd, 3, 1, 0, 0);
            }
            if (p.split)
                vkCmdNextSubpass(cmd, VK_SUBPASS_CONTENTS_INLINE);
        }
        if (!linear && shapes)
            vkCmdEndRenderPass(cmd);
    };
    const auto drawForeground = [&] {
        // Reuse the two camera attachments at display size. The other
        // resolve set now reads the opaque history written just above.
        p.timing.pass("Thin foreground");
        beginPass(cmd, p.scenePass, camera.scene.frame, extent, {}, true, p.reversed ? 0.f : 1.f);
        const auto shading = shadeThin ? shadeThin->scene : sceneSet;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.sceneLayout, 0, 1, &shading, 0,
                                nullptr);
        if (p.trace)
            p.trace->bind(cmd, p.sceneLayout);
        drawThin(true);
        vkCmdEndRenderPass(cmd);
        if (linear) {
            beginPass(cmd, p.support.linearPass, mapped, extent, {}, false, -1.f);
            p.support.composite(cmd, p.resolveLayout, thinResolve, true);
            vkCmdEndRenderPass(cmd);
        }
    };
    const auto drawDrops = [&] { p.weather->drops(cmd, mapped); };
    const auto drawFocus = [&] { p.mapping->defocus(cmd, view, camera.write, effects.finish, feedback); };
    composition.record(drawResolve, drawForeground, drawDrops, drawFocus, [&] { p.mapping->map(cmd, view, high); });
    bool overlaid = !linear; // The pass of what lies over the picture is open.
    if (shapes) {
        // Sample distance from the finished resolve while blending only
        // into display colour so history stays clean.
        const EffectContext::Target shown{overlayTarget, high ? high->over : camera.overlayFrame};
        const auto open = [&] {
            beginPass(cmd, shown.pass, shown.frame, extent, {}, false, -1.f);
        };
        bool composed = !foreground || linear;
        const auto compose = [&] {
            if (!std::exchange(composed, true))
                p.support.composite(cmd, p.resolveLayout, thinResolve, false);
        };
        if (overlays.outline) { // It has passes of its own, and lies over the foreground.
            if (!composed) {
                open();
                compose();
                vkCmdEndRenderPass(cmd);
            }
            p.timing.pass("Outlines");
            auto& effect = *p.effectContext;
            EffectContext::Recorder recorder(cmd);
            Recorder to(p.context, cmd, drawSources);
            const auto& marks = *p.outlineMarks;
            p.outlines.record(
                effect, recorder, view, packet.outline, {frame.temporal.z, frame.eyeTime.w}, effect.source(feedback), shown, white,
                [&](auto&, const EffectContext::Source& page) { marks.bind(p.context.device, cmd, flight, page, activeInstances); },
                [&](auto&, auto ids) { drawWith(to, ids, marks.layout, marks.programs, nullptr); });
        }
        overlaid = !composed || overlays.debug || overlays.hud || overlays.last;
        if (overlaid)
            open();
        compose();
    }
    po::borrowedPass([&] {
        overlays.record(
            [] {},
            [&] {
                p.timing.pass("Debug shapes");
                p.debug->draw(cmd);
            },
            [&] {
                p.timing.pass("HUD");
                overlay->draw(cmd, *hud);
            },
            [&] {
                p.timing.pass("Last pass");
                effects.lastPass->draw(composition.target.host(
                    LastPass::Frame{.instance = p.context.instanceHandle(),
                                    .physical = p.context.physical,
                                    .device = p.context.device,
                                    .family = p.context.family,
                                    .queue = p.context.queue,
                                    .commands = cmd,
                                    .pass = overlayTarget}));
            });
    }, [&] {
        if (overlaid)
            vkCmdEndRenderPass(cmd);
    });
#ifdef ENGINE_STUDIO_BENCHMARK
    if (p.studio)
        p.studio->mark(cmd, StudioTimer::end);
#endif
    pageRecording.finish();
    // Both command buffers read instances. Complete host writes before
    // queue submission, also joining on any earlier exception via RAII.
    upload.finish();
    const auto accepted = [&](std::uint64_t serial, bool returned) {
        flightImports.submitted(serial);
        p.effectContext->submitted(serial);
        p.lightBuffer.submitted(p.shared());
        camera.lastSerial = serial;
        if (flightPlan.stagePending)
            geometry.acceptedEdits(); // Accepted copies survive presentation failure.
        // History, acceleration structures and borrowed overlay resources
        // belong to the queue even if the subsequent presentation fails.
        passes::submitted(serial, upscale, p.trace, p.rays, overlay, fogWork, p.volumes, gasWork, custom ? extension : nullptr,
                          opened, p.weather, geometry.pictures, geometry.terrain, pool, camera.reflection);
        if (!upscale && camera.upscale)
            camera.upscale->reset();
        camera.enlarged = upscale != nullptr;
        if (overlay)
            p.hudSerial = serial;
#ifdef ENGINE_STUDIO_BENCHMARK
        if (p.studio)
            p.studio->submitted();
#endif
        if (opened)
            p.skySerial = serial;
        if (p.weather && p.weather->activeWeather() && packet.weather.shelter != nullptr)
            p.weatherSerial = serial;
        if (p.mapping)
            p.mapping->submitted(); // Manual views count even without a linear pass.
        if (p.occlusion.ready())
            p.occlusion.submitted(view, occluder);
        if (deforms)
            p.deformSerial = serial;
        if (geometry.deformation)
            geometry.deformation->committed();
        passes::deform::submitted(p.posing, view != 0, geometry.skin, flightPlan.ownsDeform && p.skins.active() ? &p.skins : nullptr);
        p.nextFlight = (flight + 1) % State::flights;
        // An accepted list owns the write side. A failed presentation
        // still needs a cut because the caller never committed this view.
        camera.write ^= 1;
        camera.last = {returned, returned};
    };
    cameraWork.seal(true);
    flightImports.submitting();
    p.timing.submitChecked(delivery.presents() ? display().image : VK_NULL_HANDLE, extent, accepted,
                           [&] { flightImports.rejected(); });
    p.lastPoints = points;
    p.lastPointBytes = pointBytes;
    p.lastDetail = camera.locks.bytes();
    p.lastSupersampled = camera.supersampled();
    if (view)
        p.feeds.drawn[view - 1] = 1;
}

void TransportPasses::present(const Hud& hud, glm::vec4 clear, const Geometry& geometry) {
    auto& p = *state;
    auto& window = *p.window;
#ifdef ENGINE_STUDIO_BENCHMARK
    if (p.studio)
        throw std::logic_error("Vulkan studio timing measures a camera draw. Disable Quality::benchmark for HUD-only composition");
#endif
    p.context.wait();
    auto* overlay = hud.empty() ? nullptr : p.prepareHud(hud, geometry);
    const auto& picture = display();
    const po::Surface target{std::bit_cast<std::uint64_t>(picture.image),
                             {picture.extent.width, picture.extent.height}, std::uint32_t(picture.format),
                             bool(window.high), window.high ? window.high->white : 0.f};
    clear = target.clear(clear);
    const auto cmd = p.timing.begin();
    if (overlay)
        overlay->upload(cmd);
    p.timing.pass(hud.empty() ? render::ProfileName("Clear") : render::ProfileName("HUD"));
    if (const auto& high = window.high) {
        beginPass(cmd, high->pass, high->frame, high->color.extent, clear, false, -1.f);
    } else {
        // The unused history on the write side can be cleared here. The last
        // resolved picture stays on the read side until the next camera draw.
        beginPass(cmd, p.outputPass, window.frames[window.write], window.color.extent, clear, true, -1.f);
        if (p.split)
            vkCmdNextSubpass(cmd, VK_SUBPASS_CONTENTS_INLINE);
    }
    if (overlay)
        overlay->draw(cmd, hud);
    vkCmdEndRenderPass(cmd);
    // Presentation may fail after the queue has started reading the HUD.
    p.timing.submitChecked(display().image, window.color.extent,
        [&](std::uint64_t serial, bool) {
            window.lastSerial = serial;
            p.posing.presented();
            if (overlay) {
                overlay->submitted();
                p.hudSerial = serial;
            }
            p.nextFlight = 1 % State::flights;
        },
        [] {});
}
} // namespace engine::gpu::vk
