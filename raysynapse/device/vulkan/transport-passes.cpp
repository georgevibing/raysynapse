// SPDX-License-Identifier: MIT
#include "transport-passes.hpp"
#include "../passes/effect-plan.hpp"
#include "../passes/effect-set.hpp"
#include "../passes/falling.hpp"
#include "../passes/submission.hpp"
#include "../passes/weather.hpp"
#include "open-sky.hpp"
#include "depth-pass.hpp"
#include "ray-shadow-pass.hpp"
#include "../passes/rays.hpp"
#include "ray-transport.hpp"
#include "scene-effects.hpp"
#include "clusters.hpp"
#include "page-marks.hpp"
#include "output.hpp"
#include "pages.hpp"
#include "instance-upload.hpp"
#include "pass-timing.hpp"
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
#include "studio-timer.hpp"
#endif
#include "light-surfaces.hpp"
#include "reflection.hpp"
#include "scene-table.hpp"
#include "thin.hpp"
#include "lobes.hpp"
#include "scatter.hpp"
#include "scene-programs.hpp"
#include "scene-view.hpp"
#include "pictures.hpp"
#include "terrain.hpp"
#include "../fog.hpp"
#include "../passes/stream.hpp"
#include "../passes/deform.hpp"
#include "../passes/material.hpp"
#include "../passes/frame-order.hpp"
#include "../passes/reflection.hpp"
#include "../passes/temporal.hpp"
#include "../passes/view-constants.hpp"
#include "../passes/view-images.hpp"
#include "../passes/view-plan.hpp"
#include "../passes/sky.hpp"
#include "../passes/upscale.hpp"
#include "../passes/output.hpp"
#include "../passes/resolve.hpp"
#include "../passes/frame-steps.hpp"
#include "../passes/page-steps.hpp"
#include "../passes/picture-steps.hpp"
#include "../passes/scene-steps.hpp"
#include "../passes/world-steps.hpp"
#include "../passes/capture-steps.hpp"
#include "../../materials/sky.hpp"
#include "../../render/atmosphere.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numeric>
#include <optional>
#include <stdexcept>

namespace raysynapse::gpu::vk {
namespace mx = passes::mixed;
namespace fo = passes::frame;
namespace tx = passes::transparency;
namespace mr = passes::material;
namespace po = passes::output;
namespace {
constexpr VkImageUsageFlags sampledTarget = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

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

// Before a first resolve, the previous history still needs a defined sampled
// layout. A monitor material can also be visible before its first renderTo().
// An upscaler leaves the history clear, which copies of the scene can have drawn.
void clearSampled(VkCommandBuffer cmd, const Image& image, float alpha) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image.image;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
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

struct TransportPasses::State : passes::ViewEffects<EffectContext> {
    static constexpr unsigned flights = Context::maxFlights;
    static constexpr uint64_t extraMemoryBudget = 48ull << 20;
    Context& context;
    PassTimer timing{context};
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    std::optional<StudioTimer> studio;
#endif
    Pages* pages;
    RayTransport* trace;
    std::filesystem::path directory;
    VkFormat depthType{};
    VkImageUsageFlags depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    VkSampleCountFlagBits samples;
    bool lit, reversed;
    std::array<Buffer, flights> constants, pendingStage;
    std::array<JoinedDraws, flights> joinedDraws;
    Buffer extraInstances;
    passes::visibility::MemoryWait overlapWait; // After a refused allocation of the two above, views do not overlap for a while.
    InstanceUploads uploads;
    Buffer numbers;
    Image environment, atmosphere, emptyReflection;
    Sampler wrap, clamp;
    Pass sunPass, scenePass, depthPass, depthLoadPass, afterDepth, resumeScene, outputPass, feedPass;
    // Only without independentBlend, where all targets of a pass share one blend state. What blends over the colour, and
    // what replaces the motion behind an emitter, then each draw in this pass with a single target. The `Kept` passes
    // store depth for the next pass.
    Pass apartPass, apartKept, sceneKept, afterKept;
    Pass windowOverlay, feedOverlay;
    Pass windowClear; // windowOverlay for a present with its own background, which it clears to.
    bool lastContact = false;
    unsigned lastContactLamps = 0;
    bool lastOutlined = false;
    mx::Sequence cameraOrder;
    std::unique_ptr<RayShadowPass> rays;
    SetLayout sunBindings, sceneBindings;
    Layout sunLayout, sceneLayout, lobeLayout, gatheredLayout, gatheredLobes; // The last two are for collected clusters.
    std::vector<uint8_t> seeing, lobedHosts;
    SceneTable table; // Contents of the scene sets.
    [[nodiscard]] std::uint64_t copyBytes(VkExtent2D size) const { return sceneCopy.bytes({size.width, size.height}, !seeing.empty()); }
    Pass skinPass; // Scene pass for scattering.
    ScatterMode scattering = ScatterMode::none;
    std::vector<unsigned> solidDraws;
    tx::Lists late;
    std::unique_ptr<LightSurfaces> sun;
    Pool pool;
    std::array<VkDescriptorSet, flights> lightSets{}, sceneSets{};
    unsigned nextFlight = 0;
    uint64_t deformSerial = 0;
    passes::deform::Frame posing;
    uint64_t skySerial = 0;
    ScenePrograms programs;
    gpu::clusters::Current standing;
    std::vector<unsigned> own, stand; // Scratch storage for sorting a list. See passes::GatheredDraws.
    passes::DrawOrder order;
    passes::resolve::ResolvePass<EffectContext> post;
    ThinGeometry& thin;
    std::unique_ptr<ThinForeground> thinForeground;
    Buffer noOcclusion; // Zero-filled, for a camera without an occlusion field.
    bool canPoint = false; // With Quality::diffuseGrid or ambientOcclusion.
    detail::PointDepthCoverage depthCoverage;
    detail::ReceiverDraws receivers; // For the capture of the reflections.
    LightPointState lastPoints{};
    uint64_t lastDiffuseTail = 0;
    std::unique_ptr<PageMarks> outlineMarks, shelterMarks;
    std::array<std::uint64_t, flights> boundLights{}; // Serial of the light buffer in each scene set.
    Buffer clearSky; // Zero-filled cloud input for bounce light without clouds.
    std::unique_ptr<OpenSkyPass> openSky;
    passes::weather::Falling<EffectContext> falling; // Quality::weather.
    std::array<std::uint64_t, flights> boundAir{}; // Serial of the air buffer in each scene set.
    bool airUnsent = false; // The last prepared view was not submitted.
    detail::VolumeFrame smoke;                        // Volumes of the view being recorded.
    std::unique_ptr<ReflectionPass> reflections;
    std::vector<ScenePrograms::Entry> scaledPrograms; // Variants for FSR, compiled when a view first requests it.
    passes::upscale::Shared<EffectContext> upscaling;
    bool temporalFallback = false;
    Pass masks;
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
        View monitor;
        std::array<Image, 2> history;
        std::array<bool, 2> filled{true, true}; // False once an image contains only zeros.
        DetailPair locks;
        VkDeviceSize pendingField = 0; // Reserved in the group budget until the first temporal draw.
        passes::view::HistoryWait detailWait;
        passes::view::MirrorWait mirrorWait;
        std::unique_ptr<CopySets> copy;
        Framebuffer blending, moving; // Colour and motion targets for apartPass.
        Framebuffer skin, over; // For the scattering pass, and for effects that blend into the picture.
        std::unique_ptr<ReflectionPass::Camera> reflection;
        std::array<Framebuffer, 2> frames;
        Framebuffer overlayFrame;
        std::unique_ptr<UpscalePart> upscale;
        std::optional<passes::temporal::Sample> upscaled; // Last frame of the upscaler. Its history continues from here.
        uint64_t lastSerial = 0;
        bool enlarged = false;
        unsigned write = 0;
        passes::view::History last{false, false};

        using Images = std::array<rhi::ImageDesc, passes::view::Picture::count>;
        static LightSurfaces drawn(State& state, const Images& list) {
            using passes::view::Picture;
            return {state.context, {list[Picture::light], list[Picture::motion], list[Picture::depth]}, state.scenePass, state.depthType, state.depthUsage};
        }

        Camera(State& state, RenderTarget desc, bool display, const passes::view::Share& share)
            : Camera(state, desc, display, share, passes::view::pictures({desc.width, desc.height}, unsigned(state.samples))) {}
        Camera(State& state, RenderTarget desc, bool display, const passes::view::Share& share, const Images& list)
            : shape(desc), scene(drawn(state, list)), pendingField(share.history) {
            using passes::view::Picture;
            auto& ctx = state.context;
            const auto device = ctx.device;
            const auto extent = scene.a.extent;
            if (state.depthPass)
                prepass = framebuffer(device, state.depthPass, extent, std::array{scene.depth.view});
            if (state.apartPass) {
                blending = framebuffer(device, state.apartPass, extent, std::array{scene.a.view, scene.depth.view});
                moving = framebuffer(device, state.apartPass, extent, std::array{scene.b.view, scene.depth.view});
            }
            const bool show = desc.material != UINT32_MAX;
            color = drawnImage(ctx, list[Picture::shown], VK_FORMAT_UNDEFINED,
                               display ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                                       : sampledTarget | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                               show ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0);
            if (show) {
                VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                info.image = color.image;
                info.viewType = VK_IMAGE_VIEW_TYPE_2D;
                info.format = VK_FORMAT_R8G8B8A8_SRGB;
                info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                monitor = View::make(device, "create monitor view", vkCreateImageView, &info);
            }
            for (unsigned i = 0; i < 2; ++i)
                history[i] = drawnImage(ctx, list[Picture::history + i], VK_FORMAT_UNDEFINED, sampledTarget | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            for (unsigned i = 0; i < 2; ++i)
                frames[i] = framebuffer(device, display ? state.outputPass : state.feedPass, extent,
                                        std::array{color.view, history[i].view});
            overlayFrame = framebuffer(device, display ? state.windowOverlay : state.feedOverlay, extent, std::array{color.view});
            if (state.profile.screenReflections)
                reflection = makeReflection(state, share.mirror);
        }

        // Without the mirrored camera if the device refuses it.
        std::unique_ptr<ReflectionPass::Camera> makeReflection(State& state, bool mirror) const {
            const auto make = [&](bool mirrored) {
                return std::make_unique<ReflectionPass::Camera>(state.context, state.shared(), *state.reflections, scene.a.extent, mirrored);
            };
            try {
                return make(mirror);
            } catch (const OutOfMemory&) {
                if (!mirror)
                    throw;
            }
            return make(false);
        }

        EffectContext::Target picture(State& state) {
            const auto pass = state.shared().over(hdr, state.samples);
            if (!over)
                over = framebuffer(state.context.device, pass, scene.a.extent, std::array{scene.a.view});
            return {.pass = pass, .frame = over};
        }

        bool supersampled() const noexcept {
            return passes::temporal::finer(locks.bytes() / 2, shape);
        }
    };
    std::unique_ptr<Camera> window;
    struct Feeds {
        std::vector<std::unique_ptr<Camera>> cameras;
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
    EffectContext* effectContext; // For the effects that all graphics APIs share.
    EffectContext& shared() { return *effectContext; }
    // Owned by the pipeline. They persist when another raster profile creates a new State.
    SceneEffects& kept;
    decltype(SceneEffects::farthest)& farthest = kept.farthest;
    decltype(SceneEffects::hiding)& hiding = kept.hiding;
    decltype(SceneEffects::bends)& bends = kept.bends;
    decltype(SceneEffects::skins)& skins = kept.skins;
    std::unique_ptr<OutputPass> finishing; // References `mapping` and `focus`.

    State(Context& ctx, EffectContext& effects, SceneEffects& held,
          const Config& config, const Quality& quality, const Geometry& geometry, ThinGeometry& widths, Pages* shadows, RayTransport* tracing)
        : context(ctx), effectContext(&effects), kept(held), pages(shadows), trace(tracing),
          directory(config.shaderDirectory), programs(ctx, directory, quality),
          samples(quality.sceneSamples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT),
          lit(quality.photometric), reversed(quality.reversedDepth),
          wrap(sampler(ctx.device, VK_SAMPLER_ADDRESS_MODE_REPEAT, ctx.anisotropy)),
          clamp(sampler(ctx.device, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE)), thin(widths) {
        for (auto& c : constants)
            c = Buffer(ctx, sizeof(detail::Constants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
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
        if (quality.rayShadows)
            rays = std::make_unique<RayShadowPass>(ctx, config, quality, ctx.rayQueries);
        const bool queries = rays && rays->available();
        // The pipeline has already disabled what the device, the scene or the staged files do not support.
        const auto plan = passes::effects::plan(quality, {.traces = trace != nullptr, .pointsAlone = false, .seeing = !seeing.empty(), .rayShadows = queries,
                                                          .upscales = quality.upscale && samples == VK_SAMPLE_COUNT_1_BIT});
        const bool copies = plan.sceneCopy, readDepth = plan.depthAfter || plan.resumes; // A resumed pass tests against the stored depth.
        const bool split = !ctx.features.independentBlend;
        const auto airPrefix = quality.openSky ? (quality.weather ? "weather-" : "sky-") : "";
        if (quality.openSky && split)
            throw std::invalid_argument("Vulkan open sky requires independentBlend");
        if (copies && split)
            throw std::invalid_argument("Vulkan scene copies require independentBlend");
        if (plan.hiding && !hiding.ready())
            hiding.add(shared(), 1 + unsigned(maxTargets), false);
        if (plan.farthest)
            farthest.add(shared(), 1 + unsigned(maxTargets), unsigned(quality.sceneSamples), false);
        canPoint = plan.lightPoints;
        if (canPoint)
            lightPoints.add(shared(), 1 + unsigned(maxTargets), unsigned(quality.sceneSamples), quality.diffuseGrid,
                            quality.ambientOcclusion);
        // A prepass samples the same image even if the final camera discards depth.
        if (readDepth || plan.depthFirst)
            depthUsage |= VK_IMAGE_USAGE_SAMPLED_BIT;
        depthType = depthFormat(ctx, {depthUsage, samples, reversed});
        scenePass = colorPass(d, depthType, sampled, hdr, true, samples, readDepth);
        if (split) {
            apartPass = colorPass(d, depthType, sampled, hdr, false, samples, readDepth, true, {.resume = true});
            if (!readDepth) { // With readDepth every pass stores its depth.
                apartKept = colorPass(d, depthType, sampled, hdr, false, samples, false, true, {.resume = true, .keepDepth = true});
                sceneKept = colorPass(d, depthType, sampled, hdr, true, samples, false, false, {.keepDepth = true});
            }
        }
        if (plan.resumes)
            resumeScene = colorPass(d, depthType, sampled, hdr, true, samples, readDepth, false, {.resume = true});
        if (plan.depthFirst) {
            depthPass = depthOnlyPass(d, depthType, samples);
            if (hiding.ready())
                depthLoadPass = depthOnlyPass(d, depthType, samples, true);
        }
        if (plan.contacts)
            contacts.add(shared(), 1 + unsigned(maxTargets), unsigned(quality.sceneSamples));
        if (plan.depthBefore) {
            afterDepth = colorPass(d, depthType, sampled, hdr, true, samples, readDepth, true);
            if (sceneKept)
                afterKept = colorPass(d, depthType, sampled, hdr, true, samples, false, true, {.keepDepth = true});
        }
        const auto shows = [&](VkImageLayout layout) {
            return colorPass(d, VK_FORMAT_UNDEFINED, layout, output, true);
        };
        outputPass = shows(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL), feedPass = shows(sampled);
        windowOverlay = overlayPass(d, output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL), feedOverlay = overlayPass(d, output);
        windowClear = overlayPass(d, output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_SAMPLE_COUNT_1_BIT, true);
        if (!trace) {
            const VkExtent2D size{quality.shadowResolution, quality.shadowResolution};
            using passes::view::Picture;
            const auto list = passes::view::pictures({size.width, size.height}, 1); // The sun map uses the same three attachments as a view.
            sun = std::make_unique<LightSurfaces>(ctx, std::array{list[Picture::light], list[Picture::motion], list[Picture::depth]}, sunPass, sunDepth);
        }
        numbers = drawNumbers(ctx, geometry.draws.size());

        const auto sunTable = passes::scene::sunTable(quality);
        table = passes::scene::cameraTable(quality, {.rays = trace != nullptr, .behind = !seeing.empty()});
        temporalFallback = lit && quality.upscale.has_value();
        if (ctx.features.fragmentStoresAndAtomics &&
            (temporalFallback || profile.temporalScale != TemporalScale::off)) {
            // The same resolve program handles single samples and views too large for locks.
            // The two unused descriptors must still name valid storage in those cases.
            fallbackLocks = DetailPair(ctx, 16);
        }
        if (lit) {
            std::vector<uint16_t> stacked;
            const auto atlas = detail::environmentUpload(quality, stacked);
            environment =
                uploadedImage(ctx, {atlas.width, atlas.height}, 1, hdr, std::as_bytes(atlas.pixels));
            if (quality.ambientOcclusion || quality.lobes) {
                if (pages && !quality.atmosphere &&
                    ctx.properties.limits.maxPerStageDescriptorStorageBuffers < 5)
                    throw std::invalid_argument(
                        "Vulkan page shadows with ambient occlusion need five fragment storage buffers");
                if (quality.ambientOcclusion)
                    occlusion.create(shared(), 1 + unsigned(maxTargets), quality.sceneSamples, quality.diffuseGrid, airPrefix, false);
                constexpr std::array<uint32_t, 16> zeros{};
                noOcclusion = Buffer(ctx, sizeof(zeros), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                noOcclusion.write(zeros.data(), sizeof(zeros));
            }
            if (const auto* data = quality.atmosphere) {
                atmosphere = uploadedImage(ctx, {data->width, data->height}, 1, hdr,
                                           std::as_bytes(std::span(data->rgba16f)));
            } else if (plan.air) {
                air.create(shared());
                constexpr std::array<std::byte, 8> black{};
                emptyReflection = uploadedImage(ctx, {1, 1}, 1, hdr, black);
            }
        }
        // Storage and sampled descriptors across all three fragment sets
        // count towards the device limits, even when a shader ignores some.
        const unsigned storageCount = table.count(rhi::BindingAccess::storageRead) + (geometry.terrain ? 1u : 0u);
        const unsigned imageCount = table.count(rhi::BindingAccess::sample) + 3u +
                                    std::max(quality.lobes ? 6u : 0u, (geometry.terrain ? 4u : 0u) + (geometry.pictures ? 2u : 0u));
        if (storageCount > ctx.properties.limits.maxPerStageDescriptorStorageBuffers ||
            imageCount > ctx.properties.limits.maxPerStageDescriptorSampledImages)
            throw std::invalid_argument(
                "Vulkan camera materials exceed the device fragment descriptor limits");
        sunBindings = descriptorLayout(d, sunTable);
        sceneBindings = descriptorLayout(d, table);
        sunLayout = materialLayout(d, sunBindings, geometry);
        sceneLayout = trace ? pipelineLayout(d, {sceneBindings, geometry.materials, trace->layout()})
                            : materialLayout(d, sceneBindings, geometry);
        if (quality.lobes)
            lobeLayout = materialLayout(d, sceneBindings, geometry, true);
        if (quality.virtualGeometry) {
            gatheredLayout = materialLayout(d, sceneBindings, geometry, false, true);
            if (quality.lobes)
                gatheredLobes = materialLayout(d, sceneBindings, geometry, true, true);
        }
        pool = descriptorPool(d, {sunTable, table}, flights);
        for (unsigned k = 0; k < flights; ++k) {
            lightSets[k] = allocate(d, pool, sunBindings);
            sceneSets[k] = allocate(d, pool, sceneBindings);
            for (auto set : {lightSets[k], sceneSets[k]}) {
                bindTo<Reads::frame>(d, set, constants[k]);
                bindTo<Reads::instances>(d, set, geometry.instances);
                bindTo<Reads::wrap>(d, set, wrap);
            }
            if (sun) {
                bindTo<Reads::normalDepth>(d, sceneSets[k], sun->a.view);
                bindTo<Reads::radianceMap>(d, sceneSets[k], sun->b.view);
            }
            if (lit)
                bindTo<Reads::irradianceAtlas>(d, sceneSets[k], environment.view);
            if (pages)
                pages->bind(sceneSets[k], k);
            if (atmosphere.view) {
                bindTo<Reads::atmosphereAtlas>(d, lightSets[k], atmosphere.view);
                bindTo<Reads::atmosphereAtlas>(d, sceneSets[k], atmosphere.view);
            } else if (lit && !trace) {
                bindTo<Reads::fogVolume>(d, sceneSets[k], air.buffer());
                boundAir[k] = air.buffer().serial;
                bindTo<Reads::reflectionImage>(d, sceneSets[k], emptyReflection.view);
                bindTo<Reads::reflectedMotion>(d, sceneSets[k], emptyReflection.view);
                if (copies)
                    bindTo<Reads::sceneColour>(d, sceneSets[k], emptyReflection.view);
                if (quality.lobes && !occlusion.ready())
                    bindTo<Reads::occlusionField>(d, sceneSets[k], noOcclusion);
            }
        }
        if (quality.debugDraw)
            debugShapes.create(shared(), po::viewSlots);
        if (quality.outlineSamples) {
            outlines.create(shared(), 1 + unsigned(maxTargets), unsigned(quality.outlineSamples));
            auto whole = quality;
            whole.lobes = false; // Transmissive surfaces light a shadow page, but their outline is complete.
            outlineMarks = std::make_unique<PageMarks>(ctx, config, whole, geometry, wrap, shared().marks(unsigned(quality.outlineSamples)),
                                                       rhi::Look::marks);
        }
        if (thin.draws.active && quality.upscale)
            thinForeground = std::make_unique<ThinForeground>(ctx, sceneBindings, sceneSets[0], table);
        if (copies) {
            sceneCopy.add(shared(), 1 + unsigned(maxTargets), unsigned(quality.sceneSamples), quality.lobes && quality.screenReflections,
                     false, !seeing.empty());
        }
        if (quality.scatterBlur) {
            scatter.create(shared(), 1 + unsigned(maxTargets), unsigned(samples));
            skinPass = scatterPass(ctx.device, depthType, samples);
        }
        makePrograms(quality, geometry, queries);
        if (plan.bounce)
            bounceLight(airPrefix);
        if (quality.volumes) {
            if (!ctx.features.shaderStorageImageExtendedFormats || !ctx.features.independentBlend || (samples != VK_SAMPLE_COUNT_1_BIT && !ctx.features.sampleRateShading))
                throw std::invalid_argument("Vulkan volumes require shaderStorageImageExtendedFormats, independentBlend and sampleRateShading at 4x");
            VkFormatProperties exact{};
            vkGetPhysicalDeviceFormatProperties(ctx.physical, VK_FORMAT_R32G32_SFLOAT, &exact);
            if (!(exact.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))
                throw std::invalid_argument("Vulkan volumes require RG32F storage images");
            volumes.create(shared(), po::viewSlots, quality.volumes, quality.weather ? "weather-" : airPrefix, pages != nullptr, unsigned(samples));
        }
        if (quality.openSky)
            openSky = std::make_unique<OpenSkyPass>(ctx, shared(), quality, EffectContext::SceneLayout{scenePass, sceneLayout, sceneBindings, samples, reversed});
        if (quality.weather) {
            if (pages && ctx.properties.limits.maxPerStageDescriptorStorageBuffers < 5)
                throw std::invalid_argument("Vulkan paged weather needs five compute storage buffers");
            const EffectContext::SceneLayout scene{scenePass, sceneLayout, sceneBindings, samples, reversed, apartPass};
            falling.create(shared(), {&scene, 1}, po::viewSlots, pages != nullptr); // A change of sample count recreates all passes.
            shelterMarks = std::make_unique<PageMarks>(ctx, config, quality, geometry, wrap, shared().marks(1, false), rhi::Look::page);
        }
        if (quality.fogTile)
            fog.create(shared(), {scenePass, sceneLayout, sceneBindings, samples, reversed, apartPass}, 1 + unsigned(maxTargets),
                       quality.weather ? "weather-" : airPrefix, pages != nullptr, quality.fogTile, quality.fogSlices);
        if (quality.screenReflections)
            reflections = std::make_unique<ReflectionPass>(ctx, shared(), quality, emptyReflection.view, sceneBindings, sceneSets,
                                                           table, scenePass, depthType, depthUsage);
        if (quality.outputPass)
            finishing = std::make_unique<OutputPass>(ctx, shared(), mapping, focus, quality);
    }

    // Render pass and layouts for the programs of the camera and the sun map. PageMarks and Pages have their own. `marks`
    // is the pass of blended surfaces for an upscaler.
    ScenePrograms::Place place(const ScenePrograms::Entry& entry, bool setsDepth, VkRenderPass marks = VK_NULL_HANDLE) const {
        using rhi::Look;
        const bool lobes = entry.surface.lobes != passes::programs::Lobes::none, list = entry.version.corners == passes::programs::Corners::list;
        const VkPipelineLayout layout = list ? (lobes ? lobeLayout : sceneLayout) : lobes ? gatheredLobes : gatheredLayout;
        const auto in = [&](VkRenderPass pass) {
            return ScenePrograms::Place{pass, layout, list && entry.look != Look::skin ? sceneLayout.value : layout};
        };
        switch (entry.look) {
        case Look::sun: return {sunPass, sunLayout, sunLayout};
        case Look::page: case Look::solidPage: case Look::marks: return {};
        case Look::depth: case Look::cutDepth: return in(depthPass);
        case Look::skin: return in(skinPass);
        case Look::blended: case Look::emitter: case Look::coverage: return in(entry.version.scaled ? marks : apartPass ? apartPass.value : scenePass.value);
        default: break;
        }
        auto drawn = in(scenePass);
        drawn.setsDepth = setsDepth && entry.look == Look::whole && list;
        return drawn;
    }
    void makePrograms(const Quality& quality, const Geometry& geometry, bool queries) {
        auto all = sceneProgramList(context, directory, {.quality = quality, .depth = depthPass.value != VK_NULL_HANDLE, .traced = trace != nullptr, .rays = queries,
                                                         .thin = thin.draws.active, .clusters = quality.virtualGeometry != 0});
        const auto later = std::ranges::stable_partition(all, [](const auto& entry) { return !entry.version.scaled; });
        scaledPrograms.assign(std::make_move_iterator(later.begin()), std::make_move_iterator(later.end()));
        const bool setsDepth = depthPass && !quality.sampleCutouts && context.setDepthWrite;
        programs.add({all.begin(), later.begin()}, [&](const auto& entry) { return place(entry, setsDepth); });
        if (quality.fixedMaterials)
            programs.warm(geometry.source, geometry.lobes && geometry.lobes->plan.packed, quality.screenReflections);
        if (quality.sky)
            sky.create(shared(), {scenePass, sceneLayout, sceneBindings, samples}, *quality.sky);
        post.create(shared(), 1 + unsigned(maxTargets),
                    {.light = atmosphere.view ? "atmosphere-" : lit ? "physical-" : "", .samples = unsigned(samples), .openSky = quality.openSky, .atmosphere = bool(atmosphere.view),
                     .temporal = reconstructs()},
                    quality.outputPass, thin.draws.active && (reconstructs() || quality.upscale));
    }

    // Slot 0 is the window. The render targets follow.
    const Camera* camera(unsigned slot) const noexcept {
        return !slot ? window.get() : slot <= feeds.cameras.size() ? feeds.cameras[slot - 1].get() : nullptr;
    }

    // Bytes of one history buffer that a shader can read.
    // Every Vulkan device accepts an allocation of 1 GiB (maxMemoryAllocationSize).
    uint64_t detailLimit() const {
        return (std::min)(uint64_t(context.properties.limits.maxStorageBufferRange), uint64_t(1) << 30);
    }

    // Whether the views copy the scene for glass and water, each with its first picture.
    bool copiesScene() const {
        if (!sceneCopy.ready() || !seeing.empty())
            return sceneCopy.ready();
        const detail::LobeRoute route{programs.shaders(), lobedHosts};
        return std::ranges::any_of(thin.scene.materials, [&](const render::Material& material) { return detail::transmissive(material, route); });
    }
    // Required images of a view, without its copy of the scene.
    uint64_t pictureBytes(const Camera& view) const noexcept {
        return passes::temporal::targetBytes(view.shape, unsigned(samples), view.reflection != nullptr);
    }
    uint64_t mirrorBytes(const Camera& view) const noexcept {
        return view.reflection && view.reflection->hasMirror() ? reflections->mirrorBytes(view.shape.width, view.shape.height) : 0;
    }
    // Of a render target that creates its history later, this includes the promised pair.
    static uint64_t historyBytes(const Camera& view) noexcept { return view.locks.bytes() + 2 * view.pendingField; }
    // Optional images that a view creates on first use. The blur of the window is required.
    uint64_t laterBytes(unsigned slot) const noexcept {
        const auto& view = *camera(slot);
        return (slot ? scatter.bytes(slot) : 0) + (view.upscale ? view.upscale->bytes() : 0);
    }

    // GPU memory with the optional parts of all views, also those that are created on first use. Empty if the driver does not
    // report it.
    std::optional<passes::view::Card> card() const {
        const auto local = context.localMemory();
        if (!local)
            return {};
        passes::view::Card all{.budget = local->budget, .used = local->used};
        const bool copies = copiesScene();
        for (unsigned slot = 0; slot <= feeds.cameras.size(); ++slot)
            if (const auto* const view = camera(slot)) {
                all.promised += 2 * view->pendingField + (copies && !view->copy ? copyBytes(view->scene.a.extent) : 0);
                all.histories += historyBytes(*view);
                all.optional += mirrorBytes(*view) + laterBytes(slot);
            }
        all.optional += all.histories + (rays ? rays->bytes() : 0) + (volumes.ready() ? volumes.bytes() : 0);
        return all;
    }
    // The change replaces this view.
    void drop(std::optional<passes::view::Card>& known, unsigned slot) const {
        if (!known)
            return;
        const auto& view = *camera(slot);
        known->leaving += pictureBytes(view) + (view.copy || copiesScene() ? copyBytes(view.scene.a.extent) : 0) + (slot ? 0 : scatter.bytes(0));
        known->drop(historyBytes(view) + mirrorBytes(view) + laterBytes(slot), historyBytes(view));
    }

    // Memory demand of the views. The share of an upscaled view stays reserved, because it can return to its finer
    // history.
    passes::view::Room viewRoom(const ViewProfile& views) const {
        return {.samples = unsigned(samples),
                .reflections = views.screenReflections,
                .mirrors = reflections && reflections->mirrors(),
                .blends = reflections && reflections->blends(),
                .finer = reconstructs() && (temporalFallback || views.temporalScale != TemporalScale::off),
                .history = views.temporalHistory,
                .limit = detailLimit(),
                .card = card()};
    }
    // The share of a view in a new plan, for a part that it does not have: its history, or its mirror. `again`: the part was
    // refused before. Targets that create their history on first use take part.
    passes::view::Share shareAgain(unsigned slot, bool mirror, bool again) const {
        auto room = viewRoom(profile);
        room.again = again;
        if (!slot)
            return passes::view::windowShare({window->shape.width, window->shape.height}, room, {}, {.bare = mirror, .mirrored = !mirror});
        std::vector<RenderTarget> shapes;
        std::vector<passes::view::Share> shares;
        for (const auto& view : feeds.cameras) {
            const auto pair = 2 * view->pendingField, resident = pictureBytes(*view) + view->locks.bytes() + mirrorBytes(*view);
            shapes.push_back(view->shape);
            shares.push_back({.pictures = resident, .bare = !pair, .mirrored = true});
            if (room.card) {
                room.card->leaving += resident; // The plan charges these images, which exist already.
                room.card->drop(pair, pair);
            }
        }
        auto& share = shares[slot - 1];
        (mirror ? share.mirrored : share.bare) = false;
        passes::view::divide(shapes, shares, room);
        return share;
    }
    // Call before the reflections of a view are replaced, when no submitted work reads them.
    void unbindReflections() const {
        for (const auto set : sceneSets) {
            bindTo<Reads::reflectionImage>(context.device, set, emptyReflection.view);
            bindTo<Reads::reflectedMotion>(context.device, set, emptyReflection.view);
        }
    }

    uint64_t extraMemoryBytes() const noexcept {
        uint64_t sum = extraInstances.size;
        for (const auto& s : pendingStage)
            sum += s.size;
        sum += effectContext->extraBytes();
        sum += (flights - 1) * hiding.written();
        for (unsigned k = 1; k < flights; ++k)
            sum += joinedDraws[k].size();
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

    void prepareHud(const Hud& overlay, const Geometry& geometry) {
        if (!overlay.empty() && !hudPass.ready())
            hudPass.create(shared(), 1);
        const auto& high = window->high;
        const auto size = window->color.extent;
        hudPass.prepare(shared(), 0, overlay, {size.width, size.height}, bool(high), high ? high->white : 0.f, geometry.textures.formats, [&](std::uint32_t key) {
            return shared().source(key & HudQuad::feed ? feeds.cameras.at(key & ~HudQuad::feed)->color : *geometry.textures.images.at(key).texture);
        });
    }
};

TransportPasses::TransportPasses(Context& context, EffectContext& effects, SceneEffects& kept,
                                 const Config& config, const Quality& quality, const Geometry& geometry, ThinGeometry& thin, Pages* pages,
                                 RayTransport* trace)
    : state(std::make_unique<State>(context, effects, kept, config, quality, geometry, thin, pages, trace)) {
    resize({config.width, config.height});
}

TransportPasses::~TransportPasses() = default;

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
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
    p.pages = &pages;
}

void TransportPasses::retainLights(TransportPasses& previous) {
    if (state->finishing && previous.state->finishing)
        state->finishing->retainWindow(*previous.state->finishing);
    if (state->lit)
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
        window.high.reset();
        return;
    }
    if (!p.finishing)
        throw std::invalid_argument("Vulkan HDR requires Quality::outputPass");
    if (!window.high) {
        auto next = std::make_unique<HdrOutput>(p.context, window.color.extent);
        p.finishing->enableHdr();
        if (p.debugShapes.ready())
            p.debugShapes.enableHdr(p.shared());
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
    const auto make = [&] {
        p.context.wait(); // Frees what earlier frames retired.
        auto room = p.viewRoom(p.profile);
        if (p.window)
            p.drop(room.card, 0);
        if (room.card)
            room.card->promised += (p.copiesScene() ? p.copyBytes(extent) : 0) +
                                   (p.scatter.bytes(0) ? detail::scatterBytes(extent.width, extent.height, unsigned(p.samples)) : 0);
        auto share = passes::view::windowShare(
            {extent.width, extent.height}, room, {},
            {.pictures = passes::temporal::targetBytes(shape, unsigned(p.samples), p.profile.screenReflections),
             .bare = p.profile.temporalScale == TemporalScale::off});
        share.history = 0; // prepareDetail() creates it.
        auto next = std::make_unique<State::Camera>(p, shape, true, share);
        if (p.window && p.window->high) {
            next->high = std::make_unique<HdrOutput>(p.context, extent);
            next->high->white = p.window->high->white;
            next->high->headroom = p.window->high->headroom;
        }
        return next;
    };
    const auto settle = [&] { p.context.resize(extent.width, extent.height); };
    const auto forget = [&] {
        if (p.finishing && p.window)
            p.finishing->forget(0);
        // The window keeps its sky sequence across resizes. CloudWork resizes
        // the per-view images and decides which histories can still contribute.
        passes::releaseView(0, p, p.falling, p.farthest, p.hiding, p.post);
    };
    passes::view::replace(make, settle, forget, [&](std::unique_ptr<State::Camera> next) { p.window = std::move(next); });
}

void TransportPasses::setTargets(std::span<const RenderTarget> targets, const Geometry& geometry) {
    auto& p = *state;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    if (p.studio && !targets.empty())
        throw std::invalid_argument("Vulkan studio timing needs a single camera. Disable Quality::benchmark for render targets");
#endif
    detail::validateTargets(targets, geometry.maps.size(), maxExtent(p.context));
    for (const auto& target : targets)
        p.fog.validate({target.width, target.height}, p.context.properties.limits.maxStorageBufferRange, "Vulkan");
    if (std::ranges::equal(targets, p.feeds.cameras, {}, {}, &State::Camera::shape))
        return;
    auto room = p.viewRoom(p.profile);
    for (unsigned slot = 1; slot <= p.feeds.cameras.size(); ++slot)
        p.drop(room.card, slot);
    if (room.card && p.copiesScene())
        for (const auto& target : targets)
            room.card->promised += p.copyBytes({target.width, target.height});
    const auto& window = *p.window;
    auto shares = passes::view::charge(targets, room, {}, window.locks.bytes() + p.mirrorBytes(window));
    // The window creates its history with its first temporal frame, so the plan reserves room for it.
    (void)passes::view::divide({window.shape.width, window.shape.height},
                               {.bare = window.locks.bytes() || p.profile.temporalScale == TemporalScale::off, .mirrored = true},
                               targets, shares, room);
    const auto make = [&] {
        // Frames that read the old set can still be in flight. begin() and settle() wait for them.
        auto next = std::make_unique<State::Feeds>();
        next->drawn.resize(targets.size());
        for (size_t i = 0; i < targets.size(); ++i)
            next->cameras.push_back(std::make_unique<State::Camera>(p, targets[i], false, shares[i]));
        next->monitors = next->bind(p.context, geometry);
        if (!next->cameras.empty()) {
            const auto cmd = p.context.begin();
            for (const auto& camera : next->cameras)
                clearSampled(cmd, camera->color, 1);
            p.context.submit();
        }
        return next;
    };
    const auto settle = [&] { p.context.wait(); };
    const auto forget = [&] {
        for (unsigned i = 1; i <= p.feeds.cameras.size(); ++i) {
            if (p.finishing)
                p.finishing->forget(i);
            passes::releaseView(i, p, p.openSky, p.falling, p.farthest, p.hiding, p.kept.hideWaits, p.post);
        }
    };
    passes::view::replace(make, settle, forget, [&](std::unique_ptr<State::Feeds> next) { p.feeds = std::move(*next); });
}

void TransportPasses::configureViews(const ViewProfile& profile) {
    auto& p = *state;
    if (profile == p.profile)
        return;
    const auto& cameras = p.feeds.cameras;
    std::vector<RenderTarget> shapes;
    for (const auto& camera : cameras)
        shapes.push_back(camera->shape);
    if (profile.screenReflections && !p.reflections)
        throw std::invalid_argument("Vulkan reflection profile requires Quality::screenReflections");
    const bool switched = profile.screenReflections != p.profile.screenReflections;
    // Every history is released. Most images of the views stay, so their memory counts as free and is charged again. The
    // mirror of the window stays unless the reflections are switched.
    auto room = p.viewRoom(profile);
    const auto mirror = p.mirrorBytes(*p.window);
    if (room.card) {
        for (unsigned slot = 0; slot <= cameras.size(); ++slot) {
            const auto& view = *p.camera(slot);
            const auto pair = State::historyBytes(view);
            room.card->leaving += p.pictureBytes(view);
            room.card->drop(pair + (slot || switched ? p.mirrorBytes(view) : 0), pair);
        }
        room.card->promised += passes::temporal::targetBytes(p.window->shape, unsigned(p.samples), profile.screenReflections);
    }
    auto shares = passes::view::charge(shapes, room, {}, switched ? 0 : mirror);
    const auto own = passes::view::divide({p.window->shape.width, p.window->shape.height},
                                          {.bare = profile.temporalScale == TemporalScale::off, .mirrored = !switched},
                                          shapes, shares, room);
    struct Parts {
        std::unique_ptr<ReflectionPass::Camera> window;
        std::vector<std::unique_ptr<ReflectionPass::Camera>> feeds;
    };
    const auto make = [&] {
        p.context.wait(); // Frees what earlier frames retired.
        auto next = std::make_unique<Parts>();
        next->feeds.resize(cameras.size());
        if (!profile.screenReflections)
            return next;
        if (switched)
            next->window = p.window->makeReflection(p, own.mirror != 0);
        for (size_t i = 0; i < cameras.size(); ++i) {
            const auto& current = cameras[i]->reflection;
            if (!current || current->hasMirror() != bool(shares[i].mirror))
                next->feeds[i] = cameras[i]->makeReflection(p, shares[i].mirror);
        }
        return next;
    };
    const auto settle = [] {}; // Nothing was submitted since the wait.
    const auto forget = [&] {
        if (p.reflections)
            p.unbindReflections();
        for (unsigned i = 0; i <= cameras.size(); ++i)
            p.post.release(i);
    };
    passes::view::replace(make, settle, forget, [&](std::unique_ptr<Parts> next) {
        // A profile change cuts history. The last colour and the monitors stay.
        const auto cut = [](State::Camera& camera) {
            camera.locks = {};
            camera.detailWait = {};
            camera.mirrorWait = {};
            camera.last.picture = false;
        };
        if (switched)
            p.window->reflection = std::move(next->window);
        cut(*p.window);
        for (size_t i = 0; i < cameras.size(); ++i) {
            if (switched || next->feeds[i])
                cameras[i]->reflection = std::move(next->feeds[i]);
            cameras[i]->pendingField = shares[i].history;
            cut(*cameras[i]);
        }
    });
    p.profile = profile;
}

bool TransportPasses::prepareDetail(unsigned target) {
    auto& p = *state;
    if (!p.reconstructs() || p.profile.temporalScale == TemporalScale::off)
        return false;
    const bool window = target == UINT32_MAX;
    if (!window && target >= p.feeds.cameras.size())
        return false;
    const unsigned slot = window ? 0 : target + 1;
    if (hasDetail(slot))
        return true;
    auto& camera = window ? *p.window : *p.feeds.cameras[target];
    auto& wait = camera.detailWait;
    const auto make = [&](uint64_t each) {
        try {
            makeDetail(slot, each);
            return true;
        } catch (const OutOfMemory&) {
            return false;
        }
    };
    if (wait.reserve(p.shareAgain(slot, false, wait.refused()).history, {camera.shape.width, camera.shape.height}, make))
        return true;
    camera.pendingField = 0; // The stock resolve draws, and the other views can have this memory.
    return false;
}
void TransportPasses::returnMirror(unsigned target) {
    auto& p = *state;
    const unsigned slot = target == UINT32_MAX ? 0 : target + 1;
    if (!p.reflections || !p.reflections->mirrors() || !p.profile.screenReflections || !p.camera(slot))
        return;
    auto& camera = slot ? *p.feeds.cameras[target] : *p.window;
    camera.mirrorWait.next(p.shareAgain(slot, true, true).mirror != 0, [&] {
        p.context.wait();
        try {
            auto next = camera.makeReflection(p, true);
            if (!next->hasMirror())
                return false;
            p.unbindReflections();
            p.post.release(slot);
            camera.reflection = std::move(next);
            return true;
        } catch (const OutOfMemory&) {
            return false;
        }
    });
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
    p.post.release(slot);
    camera.last.picture = false;
}

bool TransportPasses::supportsUpscale() const noexcept {
    return !state->apartPass && state->depthType == VK_FORMAT_D32_SFLOAT;
}

// True if FSR is active. Otherwise the view has only the spatial filter.
static bool sharpens(const UpscalePart& part) noexcept { return part.around.picture(passes::upscale::Picture::result); }

passes::upscale::Status TransportPasses::prepareUpscale(unsigned slot, upscaling::Extent render,
                                                        upscaling::Extent displaySize, UpscaleFormatTier tier,
                                                        uint64_t budgetBytes, bool snapshot) {
    auto& p = *state;
    auto& camera = slot ? *p.feeds.cameras.at(slot - 1) : *p.window;
    const bool fsr = tier != UpscaleFormatTier::none;
    if (!p.temporalFallback || !render.width || !render.height ||
        displaySize.width != camera.shape.width || displaySize.height != camera.shape.height ||
        render.width > displaySize.width || render.height > displaySize.height)
        throw std::invalid_argument("Vulkan upscaling requires a current single-sample photometric view");
    if (fsr && (p.apartPass || p.depthType != VK_FORMAT_D32_SFLOAT || !upscaling::fsrSize(render, displaySize)))
        throw std::invalid_argument("Vulkan FSR requires independentBlend, D32 depth and a supported render size");
    snapshot &= fsr;
    auto& effect = p.shared();
    const passes::upscale::Scene<EffectContext> scene{effect.source(camera.scene.a), effect.source(camera.scene.b), effect.source(camera.scene.depth),
                                                      camera.reflection ? camera.reflection->reflected(effect) : EffectContext::Source{}, displaySize};
    if (const auto* const part = camera.upscale.get(); part && part->around.lights() == scene) {
        const auto now = camera.upscale->status();
        if (fsr ? now.state == passes::upscale::Status::State::ready && now.render == render && part->around.compares() == snapshot : !sharpens(*part))
            return now;
    }
    p.context.wait();
    // The single submission has retired. Release the old history before
    // charging the replacement, including when falling back to spatial.
    camera.upscale.reset(), camera.upscaled.reset();
    if (fsr && p.atmosphere.view)
        p.sky.createAtmosphere(p.shared(), {p.scenePass, p.sceneLayout, p.sceneBindings});
    if (fsr && !p.masks) {
        auto masks = maskPass(p.context);
        p.programs.add(p.scaledPrograms, [&](const auto& entry) { return p.place(entry, false, masks); });
        p.masks = std::move(masks);
        p.scaledPrograms = {};
    }
    // The last program of each group indicates whether the whole group is loaded.
    namespace up = passes::upscale;
    const auto load = [&](std::span<const up::Program> group) { p.upscaling.around.add(p.shared(), group); };
    const auto finishes = std::span(up::finishes).first(p.finishing ? 2 : 1);
    if (!p.upscaling.around.has(finishes.back()))
        load(finishes);
    if (fsr && !p.upscaling.around.has(up::masks.back())) {
        if (p.openSky)
            load(up::clouds);
        load(up::masks);
    }
    if (fsr && p.upscaling.fsr.tier() != tier) // One FSR tier per device.
        p.upscaling.fsr.create(p.shared(), tier);
    p.upscaling.ready = true, p.upscaling.sharpens |= fsr;
    const UpscaleLoans::Camera images{camera.scene.a, camera.scene.b, camera.scene.depth, camera.color, slot ? sampled : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    camera.upscale = std::make_unique<UpscalePart>(effect, p.upscaling, UpscaleLoans(p.context, effect, images, p.masks, p.timing), true);
    camera.upscale->use(scene);
    if (fsr)
        camera.upscale->prepare(render, displaySize, snapshot), camera.upscale->progress(budgetBytes);
    return camera.upscale->status();
}

void TransportPasses::releaseUpscale(unsigned slot, bool keepSpatial) {
    auto& p = *state;
    auto& camera = slot ? *p.feeds.cameras.at(slot - 1) : *p.window;
    if (camera.upscale && !(keepSpatial && !sharpens(*camera.upscale))) {
        p.context.wait();
        camera.upscale.reset(), camera.upscaled.reset();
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
            .alternate = p.programs.has(rhi::Look::coverage),
            .thin = p.thin.draws.active,
            .atmosphere = p.atmosphere.view != VK_NULL_HANDLE,
            .pages = p.pages != nullptr,
            .reversed = p.reversed};
}

std::pair<std::uint64_t, bool> TransportPasses::shownHistory() const noexcept {
    return {state->lastDetail, state->lastSupersampled};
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

std::optional<detail::GpuMemory> TransportPasses::card() const {
    return state->card();
}

bool TransportPasses::mirrorAvailable(unsigned target) const noexcept {
    const auto& feeds = state->feeds.cameras;
    const auto* camera = target == UINT32_MAX    ? state->window.get()
                         : target < feeds.size() ? feeds[target].get()
                                                 : nullptr;
    return camera && camera->reflection && camera->reflection->hasMirror();
}

void TransportPasses::edit(Geometry& geometry, const render::SceneEdit& change, const SceneEditSummary& summary,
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
    for (unsigned slot = 0; slot <= p.feeds.cameras.size(); ++slot)
        (slot ? *p.feeds.cameras[slot - 1] : *p.window).detailWait.retry();
    if (p.rays && !change.levelsOnly)
        p.rays->edited(change, summary.vertices, summary.indices, geometry.source);
    if (summary.instancesGrew) {
        p.extraInstances = {};
        for (const auto* sets : {&p.lightSets, &p.sceneSets})
            for (const auto set : *sets)
                bindTo<Reads::instances>(p.context.device, set, geometry.instances);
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
    return state->finishing ? state->finishing->begin(view, gain, cut, effects) : gain;
}

std::optional<ExposureReading> TransportPasses::reading(unsigned view) const {
    return state->finishing ? state->finishing->reading(view) : std::nullopt;
}

LightPointState TransportPasses::points() const {
    return state->lastPoints;
}
uint64_t TransportPasses::diffuseTail() const {
    return state->lastDiffuseTail;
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

bool TransportPasses::outlined() const noexcept {
    return state->lastOutlined;
}

ScatterMode TransportPasses::scatterMode() const noexcept {
    return state->scattering;
}

std::optional<unsigned> TransportPasses::volumeScale() const noexcept {
    return state->smoke.drawnScale();
}

const OpenSkyPass* TransportPasses::sky() const noexcept {
    return state->openSky.get();
}

uint64_t TransportPasses::weatherBytes() const noexcept {
    return state->falling.memory();
}

uint64_t TransportPasses::volumeBytes() const noexcept {
    return state->volumes.ready() ? state->volumes.bytes() : 0;
}

passes::deform::View TransportPasses::beginPose(std::uint64_t windowFrame, bool target, bool cut,
                                                 const detail::SkinUpload& skin) noexcept {
    return state->posing.begin(windowFrame, target, cut, skin);
}

TransportPasses::FlightPlan TransportPasses::beginFlight(const Geometry& geometry,
                                                         const FlightRequest& req) {
    auto& p = *state;
    auto& camera = req.view ? *p.feeds.cameras.at(req.view - 1) : *p.window;
    // After a refused allocation, views do not overlap and request no memory until the wait has expired.
    bool full = p.overlapWait.next() != nullptr;
    bool studioBench = false;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    studioBench = p.studio.has_value();
#endif
    const auto drainedPlan = [&]() -> FlightPlan {
        if (!req.hasTrace && !p.rays && geometry.skin.ranges().empty() && !geometry.pending.empty() &&
            geometry.pendingBytes && !geometry.vertices.hostMapped()) {
            const uint64_t needStage0 = p.pendingStage[0].size < geometry.pendingBytes
                                            ? geometry.pendingBytes - p.pendingStage[0].size
                                            : 0;
            if (!needStage0 || (!full && p.extraMemoryBytes() + needStage0 <= State::extraMemoryBudget)) {
                try {
                    if (p.pendingStage[0].size < geometry.pendingBytes) {
                        p.pendingStage[0] = {};
                        p.pendingStage[0] =
                            Buffer(p.context, geometry.pendingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
                    }
                    return {.flight = 0, .stagePending = true, .waitedAll = true, .ownsDeform = req.ownsDeform};
                } catch (const OutOfMemory&) {
                    p.overlapWait.refuse();
                }
            }
        }
        return {.flight = 0, .stagePending = false, .waitedAll = true, .ownsDeform = req.ownsDeform};
    };
    const bool needsFullWait = studioBench || !geometry.skin.ranges().empty() || req.hasTrace ||
                               (p.rays && p.rays->ready() && req.rayShadowsEnabled) ||
                               req.enlarged || req.hasExtension || req.hasLastPass;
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
    if ((full && needInstances + needStage) || p.extraMemoryBytes() + needInstances + needStage > State::extraMemoryBudget) {
        p.context.wait();
        return drainedPlan();
    }

    p.context.waitSlot(flight);
    p.context.wait(camera.lastSerial);
    if (req.ownsDeform)
        p.context.wait(p.deformSerial);
    if (p.openSky && req.openSkyEnabled)
        p.context.wait(p.skySerial);

    if (!p.context.inFlight())
        return drainedPlan();

    bool stagePending = false;
    bool grewInstances = false;
    try {
        if (flight && p.extraInstances.size < geometry.instances.size) {
            p.extraInstances =
                Buffer(p.context, geometry.instances.size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            bindTo<Reads::instances>(p.context.device, p.lightSets[flight], p.extraInstances);
            bindTo<Reads::instances>(p.context.device, p.sceneSets[flight], p.extraInstances);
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
    } catch (const OutOfMemory&) {
        p.overlapWait.refuse();
        full = true;
        p.context.wait();
        if (grewInstances) {
            p.extraInstances = {};
            bindTo<Reads::instances>(p.context.device, p.lightSets[flight], geometry.instances);
            bindTo<Reads::instances>(p.context.device, p.sceneSets[flight], geometry.instances);
            if (p.pages)
                p.pages->rebind(geometry.instances, flight);
        }
        if (flight)
            p.pendingStage[flight] = {};
        return drainedPlan();
    }
    return {.flight = flight, .stagePending = stagePending, .waitedAll = false, .ownsDeform = req.ownsDeform};
}

void TransportPasses::render(const detail::ViewPacket& packet, const detail::Constants& constants, const detail::ViewState& known,
                             const Lighting& light, const Effects& effects, Geometry& geometry, unsigned view, const Hud* hud,
                             std::uint64_t mostLights, ClusterPass* pool,
                             const UpscaleFrame* scale, FrameStats::Totals* stats, FlightPlan flightPlan) {
    auto& p = *state;
    auto* const picks = packet.picked.active() ? pool : nullptr; // Otherwise the pool only streams pages in.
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
    const auto extent = camera.color.extent;
    auto* upscale = scale ? camera.upscale.get() : nullptr;
    // Holds the upscaler frame until submission. A list that ends earlier discards it, so that the next frame can begin.
    struct Sharpened {
        UpscalePart* part;
        std::uint64_t ticket = 0;
        ~Sharpened() {
            if (ticket)
                try { part->discarded(ticket); } catch (...) {}
        }
    } sharpened{upscale};
    const bool fsr = scale && scale->fsr;
    if (scale && (!upscale || sharpens(*upscale) != fsr))
        throw std::logic_error("Prepare the Vulkan upscaling bridge before drawing");
    const bool temporal = !upscale && constants.finishBloom.w >= 4;
    const auto viewport = fsr ? upscale->around.own(passes::upscale::Picture::composed).extent
                        : upscale ? VkExtent2D{scale->render.width, scale->render.height}
                        : temporal ? VkExtent2D{packet.temporal.width, packet.temporal.height}
                                   : extent;
    if (!viewport.width || !viewport.height || viewport.width > extent.width || viewport.height > extent.height)
        throw std::invalid_argument("Vulkan render viewport exceeds its camera");
    if (packet.view.screen.x != float(viewport.width) || packet.view.screen.y != float(viewport.height))
        throw std::invalid_argument("Prepare the Vulkan frame at the current camera size");
    auto* const opened = p.openSky && effects.openSky.enabled() ? p.openSky.get() : nullptr;
    const auto& source = geometry.source;
    const auto scatterFits = [&] {
        const bool resident = p.scatter.fits(view, extent.width, extent.height);
        auto known = resident || !view ? std::nullopt : p.card();
        if (known)
            known->drop(p.scatter.bytes(view));
        return passes::scatter::fits(view, resident,
                                     {extent.width, extent.height}, unsigned(p.samples), p.feeds.cameras.size(), passes::temporal::targetBudget, [&](unsigned index, bool) {
            const auto& feed = *p.feeds.cameras[index];
            return passes::temporal::targetBytes(feed.shape, unsigned(p.samples), false) + extraTargetBytes(index) -
                   (feed.copy ? p.copyBytes(feed.scene.a.extent) : 0) + 2 * feed.pendingField;
        }, known);
    };
    const auto* const high = camera.high.get();
    const float white = high ? high->white : 0.f;
    const passes::lighting::Bounce bounceWork(packet.diffuseCells, packet.diffuseField, packet.diffuseWide,
                                              p.context.properties.limits.maxComputeWorkGroupCount[0]);
    const bool previous = fsr && camera.upscaled;
    VkDeviceSize rayBytes = 0;
    using PreparedView = passes::view::Prepared<detail::Constants>;
    const auto prepared = passes::view::prepare(
        constants, packet, light, effects,
        {.scene = source, .state = known,
         .surfaces = {geometry.lobes ? p.programs.shaders() : -1, p.lobedHosts, p.seeing, p.scatter.ready() && geometry.lobes && geometry.lobes->plan.packed},
         .lights = {.points = p.canPoint, .contacts = p.contacts.ready(unsigned(p.samples)), .occlusion = p.occlusion.ready()},
         // Decide at full capacity, so that a later edit of the scene cannot disable light points or contact shadows.
         .room = {p.bounce.ready() ? packet.pointsBegin() : render::lights::MAX_BYTES, mostLights, p.context.properties.limits.maxStorageBufferRange},
         .bounce = bounceWork, .address = mx::CoverageAddress::bounded32,
         .behind = {.opened = opened != nullptr, .panorama = p.sky.isPanorama(), .atmosphere = p.sky.isAtmosphere(), .fsr = fsr},
         .falls = p.falling.ready(),
         .froxels = p.fog.ready() ? p.fog.froxelBytes({viewport.width, viewport.height}) : 0,
         .last = {.valid = camera.last.color(), .previous = previous, .wasEnlarged = camera.enlarged, .enlarged = bool(upscale)}},
        scatterFits,
        [&](const detail::SkyWork::Inputs& inputs) -> const auto& {
            opened->plan(view, effects.openSky, packet.camera, inputs, camera.scene.a, camera.scene.b, camera.scene.depth);
            return *opened;
        },
        [&](PreparedView& now) {
            return p.finishing && p.finishing->prepare(view, effects, now.frame, camera.color, camera.history,
                                                   now.air.camera.work.drops.count, high);
        },
        [&](const detail::LobeRoute& route, const detail::Constants& frame) {
            using Status = detail::PointDepthSupport;
            const detail::Holes cutOut(packet.instances, frame);
            const auto asked = std::span<const unsigned>(packet.opaque).first(p.programs.has(rhi::Look::cutDepth) ? 0 : packet.opaque.size());
            return p.depthCoverage.complete(view != 0, p.thin.draws.active, asked, source, route, p.seeing, cutOut,
                                            [&](const render::Material&, bool cut) { return cut ? Status::missing : Status::ready; });
        },
        [&](PreparedView& now) {
            if (p.rays) {
                if (p.skins.posing() || packet.bend.count || !geometry.skin.ranges().empty())
                    p.rays->posed();
                rayBytes = p.rays->prepare(geometry, packet.instances, {packet.casters, packet.rayLevels, packet.choices}, effects, now.frame,
                                           viewport, p.reversed, packet.lightWords, packet.shadowWords, unsigned(now.lights.shade),
                                           [&](VkDeviceSize end) { p.lightBuffer.reserve(p.shared(), end); });
            }
            return rayShadows();
        },
        [&](const PreparedView&, std::uint64_t bytes) {
            if (!p.lit)
                return;
            // Grow in powers of two, so that adding lamps one at a time does not reallocate each time.
            p.lightBuffer.reserve(p.shared(), std::max({VkDeviceSize(bytes), rayBytes,
                                                        VkDeviceSize(std::bit_ceil(passes::lighting::Upload(packet).prefixBytes()))}));
            if (const auto serial = p.lightBuffer.buffer().serial; std::exchange(p.boundLights[flight], serial) != serial)
                bindTo<Reads::lightSet>(p.context.device, sceneSet, p.lightBuffer.buffer());
        },
        [&](const PreparedView& now) {
            if (!p.occlusion.ready())
                return now.frame.occlusion;
            const auto word = p.occlusion.prepare(*p.effectContext, view, passes::view::seen(packet, camera.last), now.lights.occlude,
                                                  now.lights.occluder, now.lights.first);
            const Buffer* const field = p.occlusion.field(view);
            bindTo<Reads::occlusionField>(p.context.device, sceneSet, field ? *field : p.noOcclusion);
            return word;
        },
        [&] { return camera.reflection ? &camera.reflection->before() : nullptr; });
    const auto& frame = prepared.frame;
    const detail::Holes cutOut(packet.instances, frame);
    const auto& [route, inspect, copies, scatterMode] = prepared.surfaces;
    // Sky light and cloud shadow of this view. They are recorded before another view replaces them.
    struct {
        const Buffer *shares = nullptr, *shadow = nullptr;
        detail::FlashHead strike;
    } media;
    if (opened)
        media = {&opened->shares(), opened->shadow(), opened->strike()};
    if (p.openSky)
        bindTo<Reads::irradianceAtlas>(p.context.device, sceneSet, opened ? opened->atlas().view : p.environment.view);
    const bool pictured = prepared.pictured, linear = prepared.linear;
    const bool cloudy = opened && pictured && opened->marched();
    auto opaque = p.thin.draws.partition(packet.opaque, inspect, p.thin.scene);
    p.scattering = scatterMode;
    const bool lobes = route.stock >= 0, copy = copies.first, blur = scatterMode == ScatterMode::blur;
    // A view without visible glass or a behind-reading surface needs no
    // scene pyramid. Keep it once requested, including across material edits.
    if (copy && !camera.copy) {
        const auto [w, h] = camera.scene.a.extent;
        camera.copy = std::make_unique<CopySets>(p.context, p.sceneBindings, p.table,
                                                 p.sceneCopy.picture(p.shared(), {w, h}, !p.seeing.empty()),
                                                 p.sceneCopy.pairs() ? &camera.history : nullptr);
    }
    if (blur && !camera.skin) {
        const auto size = camera.scene.a.extent;
        p.scatter.reserve(p.shared(), view, {size.width, size.height});
        camera.skin = framebuffer(p.context.device, p.skinPass, size,
                                  std::array{camera.scene.a.view, camera.scene.b.view, p.scatter.lit(view).view,
                                             p.scatter.pigment(view).view, camera.scene.depth.view});
    }
    p.late.begin();
    opaque = p.late.partition(opaque, p.solidDraws, source, route, p.seeing, lobes, copy, blur);
    const bool foreground = po::foreground(!p.thin.draws.features.empty(), temporal, fsr);
    const bool bounced = p.bounce.ready();
    const auto& [occlude, pointPlan, occluder, touching, pointsBegin, contactBegin] = prepared.lights;
    const auto pointBytes = pointPlan.bytes;
    const auto points = pointPlan.selected;
    const bool contact = prepared.contact;
    const auto& contactPlan = prepared.contacts;
    p.lastContact = contact;
    p.lastContactLamps = contactPlan.count - unsigned(contactPlan.sun);
    const auto* const lights = &p.lightBuffer.buffer();
    if (pointBytes && pointsBegin + pointBytes > lights->size)
        throw std::logic_error("Vulkan light points require a reserved light buffer tail");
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
        [&]() -> const Image* { return upscale->around.picture(passes::upscale::Picture::result); });
    const auto& airView = prepared.air;
    const auto& airPlan = airView.camera;
    if (std::exchange(p.airUnsent, true))
        passes::lost(p.air, p.falling);
    if (p.air.ready()) {
        if (airView.table.bytes > p.context.properties.limits.maxStorageBufferRange)
            throw std::invalid_argument("Vulkan sky, weather and fog exceed maxStorageBufferRange. Increase fogTile or reduce fogSlices.");
        p.air.begin(p.shared(), airView.table, airPlan.fogged);
        if (const auto serial = p.air.buffer().serial; std::exchange(p.boundAir[flight], serial) != serial)
            bindTo<Reads::fogVolume>(p.context.device, sceneSet, p.air.buffer());
    }
    const bool drops = airPlan.work.drops.count;
    if (airPlan.work.shelter)
        p.falling.reserveRoof(p.shared(), view);
    if (drops)
        p.falling.reserveDrops(p.shared(), view);
    const auto imageId = [](const Image& image) { return std::bit_cast<std::uint64_t>(image.image); };
    const auto shape = [](const Image& image) -> mx::Attachment {
        return {{image.extent.width, image.extent.height}, unsigned(image.sampleCount)};
    };
    mx::checkAttachments({viewport.width, viewport.height}, unsigned(p.samples), shape(camera.scene.depth),
                         shape(camera.scene.a), shape(camera.scene.b));
    const auto cameraInputs = [&] {
        return mx::Inputs{imageId(camera.scene.depth), imageId(camera.scene.a), imageId(camera.scene.b),
                          {imageId(camera.history[1 - camera.write]), imageId(camera.history[camera.write])},
                          fsr ? imageId(upscale->around.own(passes::upscale::Picture::result)) : 0};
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
    // ScenePrograms selects host and lobe programs inside the indexed
    // batch. The retained lists above already contain every late draw.
    const mr::Surfaces materialPass(cameraWork, meshBinding().mesh, source, 0, route, p.seeing);
    const auto& picture = view ? camera.color : display();
    const auto destination = imageId(picture);
    const auto planned = mixed.output(destination); // Known at preflight, before recording the scene.
    const po::Composition composition(
        {destination, {extent.width, extent.height}, std::uint32_t(picture.format), high != nullptr, white},
        planned.presents(), planned.bind(imageId(feedback)), linear ? imageId(p.finishing->picture(view)) : 0,
        {foreground, drops, linear && p.finishing->defocused(), planned.linear});
    const bool fogged = airPlan.fogged;
    passes::fog::Pending fogWork; // Dropped with an abandoned list.
    passes::view::smoke(p.smoke, packet, effects, frame, airView, unsigned(p.samples), "Vulkan ran out of memory for the volume cells or smoke layer",
                        [&] { return p.volumes.reserve(p.shared(), p.smoke, *packet.volumes, packet.lamps.size(),
                                                       {packet.temporal.width, packet.temporal.height}); });
    const bool smoke = p.smoke.any();
    const bool reflecting = prepared.reflection.active;
    if (camera.reflection)
        camera.reflection->prepare(*p.reflections, prepared, packet.mirror, sceneSet, flight);
    if (copy)
        camera.copy->prepare(sceneSet, camera.write, reflecting);
    const po::Overlays overlays(view, packet.outline.active(), packet.debug.active(), hud && !hud->empty(), effects.lastPass != nullptr);
    p.lastOutlined = overlays.outline;
    if (overlays.debug)
        p.debugShapes.prepare(p.shared(), view, packet.debug, high != nullptr, white);
    if (overlays.outline) {
        glm::uvec2 largest(p.window->shape.width, p.window->shape.height);
        for (const auto& feed : p.feeds.cameras)
            largest = glm::max(largest, glm::uvec2(feed->shape.width, feed->shape.height));
        p.outlines.prepare(p.shared(), view, packet.outline, {extent.width, extent.height}, largest, high != nullptr);
    }
    if (overlays.hud)
        p.prepareHud(*hud, geometry);
    const bool last = overlays.last;
    // Target for passes over the finished picture. The host's pass uses it alone, without the history attachment.
    const EffectContext::Target shown{high ? high->overlay : view ? p.feedOverlay : p.windowOverlay,
                                      high ? high->over : camera.overlayFrame},
        over = linear && (foreground || drops || p.finishing->defocused()) ? p.finishing->over(view) : shown; // For passes that exposure metering and lens effects read.
    p.constants[flight].write(&frame, sizeof(frame));
    const auto shadeThin = foreground && fsr ? p.thinForeground.get() : nullptr;
    if (shadeThin)
        shadeThin->prepare(p.context.device, frame, extent,
                           !p.thin.draws.radialCoverage && !effects.continuousLighting, sceneSet);

    const auto& ranges = packet.ranges.empty() ? geometry.draws : packet.ranges;
    auto* const plan = &packet.hidden;
    const bool test = plan->active();
    auto* const field = p.kept.field.get();
    const bool custom = p.kept.hosted && po::resolve(field, effects.resolve.enabled) != po::Resolve::stock;
    auto& joined = p.joinedDraws[flight];
    joined.reserve(p.context, passes::solidPasses * packet.opaque.size());
    rhi::DrawMemory<VkDrawIndexedIndirectCommand> room(joined.memory());
    auto cmd = flightPlan.waitedAll ? p.timing.begin() : p.timing.beginSlot(flight);
    p.shared().open();
    Pages::Recording pageRecording(p.context, picks || last ? nullptr : p.pages, constants, geometry, lobes);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    if (p.studio)
        p.studio->begin(cmd);
#endif
    // Changes from the host precede the first step.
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
    if (geometry.pictures)
        geometry.pictures->record(p.shared(), EffectContext::Recorder(cmd));
    if (geometry.terrain)
        geometry.terrain->record(p.shared(), EffectContext::Recorder(cmd));
    if (pool) {
        EffectContext::Recorder recorder(cmd);
        pool->record(p.shared(), recorder, pool->store, p.shared().source(activeInstances));
    }
    if (field) {
        p.timing.pass("Field and resolve inputs");
        EffectContext::Recorder recorder(cmd);
        field->record(p.shared(), recorder);
    }
    if (!camera.last.color()) {
        p.timing.pass("Clear history");
        clearSampled(cmd, camera.history[1 - camera.write], 0);
    }
    passes::volume::Pending gasWork; // Dropped with an abandoned list.
    const bool indirect = bounced && packet.diffuseOffset && !packet.diffuseReuse && packet.diffuseCells;
    const bool reuseEarlyDepth = test && !picks && !p.trace && p.depthLoadPass.value != VK_NULL_HANDLE;
    const bool reuseOpaqueDepth = mr::separateDepth(
        reuseEarlyDepth && !mixed.prepass && p.afterDepth.value != VK_NULL_HANDLE, inspect, effects.jointFiltering);
    const passes::visibility::Recovery recovery{picks && picks->again(), test,
                                                reuseEarlyDepth && (mixed.prepass || reuseOpaqueDepth)};
    passes::visibility::Rounds rounds(p.standing, picks ? &packet.picked : nullptr, *plan, geometry.draws.size(), recovery);
    const passes::GatheredDraws gathered{p.standing, unsigned(packet.picked.parts[gpu::clusters::PICTURE].bins.size()),
                                         picks ? picks->args.bytes() : 0, p.own, p.stand};
    passes::scene::Behind behind; // Scene copy that the next draws read.
    DrawSources drawSources{.triangles = geometry.indices.buffer, .joined = joined.handle(), .room = &room,
                            .most = p.context.properties.limits.maxDrawIndirectCount};
    if (test) {
        const auto [listed, objects, commands] = p.hiding.drawn(*p.effectContext, view);
        drawSources.expected = listed.buffer, drawSources.listed = listed.offset;
        drawSources.counted = objects.buffer, drawSources.tested = commands.buffer;
    }
    if (picks)
        picks->lend(drawSources);
    using Recorder = SceneRecorder<>;
    using rhi::Look;
    const auto corners = effects.finish.debug == int(PictureLayer::clusters) ? passes::programs::Corners::clusterLayer : passes::programs::Corners::clusters;
    // Programs of a look for this view. Some have a variant for the upscaler.
    const auto as = [&](Look look, bool points = false, bool prepassed = false) {
        return SceneLook{&p.programs, look, {.points = points, .scaled = fsr, .corners = corners}, lobes, prepassed,
                         behind.light ? camera.copy->set(behind.glass, behind.distance) : VK_NULL_HANDLE};
    };

    const auto shading = [&]([[maybe_unused]] bool ends) {
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        if (p.studio)
            p.studio->mark(cmd, ends ? StudioTimer::shaded : StudioTimer::shade);
#endif
    };
    auto maskPlan = passes::bridge::masks(fsr, bool(copy), cloudy, smoke, reflecting);
    // Blending without independentBlend: colour and motion each need a pass of their own, if they have draws.
    const bool halves = p.programs.has(Look::coverage), lost = p.apartPass && p.programs.has(Look::emitter) && !inspect &&
                      std::ranges::any_of(packet.transparent, [&](unsigned id) { return halves || packet.instances[id].detail.w == 2; });
    const bool apart = p.apartPass && (fogged || airPlan.work.misty || (!inspect && !packet.transparent.empty()));
    using Loan = passes::scene::Image;
    const auto lend = [&](Loan image, bool written) -> EffectContext::Lent {
        const auto& effect = *p.effectContext;
        if (!p.pages && (image == Loan::pages || image == Loan::pageTable))
            return {};
        switch (image) {
        case Loan::depth: return {effect.source(camera.scene.depth)};
        case Loan::colour: return {effect.source(camera.scene.a)};
        case Loan::motion: return {effect.source(camera.scene.b)};
        case Loan::light: return {effect.source(*lights), written};
        case Loan::sunNormals: return {effect.source(p.sun->a)};
        case Loan::pages: {
            const auto [layers, serial] = p.pages->layers();
            return {{.view = layers, .serial = serial}};
        }
        case Loan::pageTable: return {effect.source(p.pages->table(flight))};
        case Loan::air: return {effect.source(p.air.buffer()), written};
        case Loan::fogSamples: return {};
        case Loan::sky: return {media.shares ? effect.source(*media.shares) : EffectContext::Source{}};
        case Loan::clouds: return {media.shadow ? effect.source(*media.shadow) : EffectContext::Source{}};
        case Loan::clearSky: return {p.clearSky.buffer ? effect.source(p.clearSky) : EffectContext::Source{}};
        case Loan::history: break;
        }
        // FSR returns exposed colour and physical receiver depth in its result, apart from the ordinary pair.
        const Image* const before = previous ? upscale->around.picture(passes::upscale::Picture::result) : &camera.history[1 - camera.write];
        return {effect.source(*before)};
    };
    const auto cameraConstants = p.shared().source(p.constants[flight]);
    // Records the steps of passes/*-steps.hpp.
    const SceneFrame sceneFrame{p.context, cmd, p.timing, drawSources, geometry, materials};
    SceneView sceneView(sceneFrame,
                        {ranges, geometry.runs, test ? plan : nullptr, nullptr, picks ? &gathered : nullptr, &p.order},
                        [&](const rhi::Opening& opening) -> ScenePlace {
                            using At = rhi::Place;
                            if (opening.place == At::sun)
                                return {p.sunPass, p.sun->frame, p.sun->a.extent, p.sunLayout, lightSet};
                            // Vertex bindings beside the sets. An indirect draw or an effect may have replaced them.
                            p.context.bindVertex(cmd, 1, p.numbers.buffer, 0, sizeof(uint32_t));
                            geometry.bindLight(cmd);
                            if (p.trace)
                                p.trace->bind(cmd, p.sceneLayout);
                            ScenePlace made{p.scenePass, camera.scene.frame, viewport, p.sceneLayout, sceneSet, 2, mixed.clear};
                            const bool keeps = opening.depth.after;
                            switch (opening.place) {
                            case At::mirror: return camera.reflection->mirror(*p.reflections, p.sceneLayout, flight, packet.mirror);
                            case At::capture: made.set = p.reflections->surfaceSets[flight]; break;
                            case At::depth: made.pass = opening.depth.before ? p.depthLoadPass : p.depthPass, made.frame = camera.prepass, made.colours = 0; break;
                            case At::skin: made.pass = p.skinPass, made.frame = camera.skin, made.layout = p.lobeLayout, made.colours = 4; break;
                            case At::masks: made.pass = p.masks, made.frame = upscale->around.at.blended, made.colours = 3; break;
                            case At::foreground: // At display resolution.
                                made.size = extent;
                                if (shadeThin)
                                    made.set = shadeThin->scene;
                                break;
                            case At::camera:
                                if (!opening.colour.before) {
                                    if (opening.depth.before)
                                        restoreDepth(cmd, camera.scene.depth);
                                    made.pass = opening.depth.before ? (keeps && p.afterKept ? p.afterKept : p.afterDepth)
                                                                     : (keeps && p.sceneKept ? p.sceneKept : p.scenePass);
                                } else if (p.apartPass)
                                    made.pass = keeps && p.apartKept ? p.apartKept : p.apartPass, made.frame = camera.blending, made.colours = 1;
                                else if (p.resumeScene.value != VK_NULL_HANDLE)
                                    made.pass = p.resumeScene;
                                else
                                    throw std::logic_error("Vulkan has no pass that goes on with the picture of the scene. Quality::volumes, "
                                                           "Quality::openSky, Quality::lobes or a shader that looks behind its surface makes it");
                                break;
                            default: rhi::unanswered(opening.place);
                            }
                            return made;
                        },
                        [&](Look look) { return look == Look::behind ? as(Look::whole, points.probes, true) : as(look); },
                        passes::scene::Lends{p.shared(), mixed.view, cameraConstants, cameraInputs, contactBinding, lend});
    static_assert(passes::scene::SceneView<decltype(sceneView)> && passes::scene::RunsEffects<decltype(sceneView)>);
    const passes::scene::Shaders shaders{source, false, route}; // ScenePrograms holds the programs of all shaders.
    const auto strips = [&](bool on) { p.thin.bind(cmd, geometry, on); };
    // With a separate recorder, for steps that have none.
    const auto blended = [&](std::span<const unsigned> ids, Look look) {
        Recorder to(p.context, cmd, drawSources);
        passes::scene::draw(sceneView, to, look, {-1, -1, false}, ids, stats ? &stats->transparent : nullptr);
    };
    passes::scene::Solids solids{materialPass, meshBinding, cutOut, inspect, effects.jointFiltering, p.programs.has(Look::cutSamples)};
    passes::scene::Travel<EffectContext> travel;
    if (camera.copy && camera.copy->paired()) {
        const auto& next = camera.history[camera.write];
        travel = {EffectContext::Lent{p.shared().source(next)}, p.shared().second(next), camera.copy->picture.size};
    }
    const auto before = [&](fo::Step step) {
        switch (step) {
        case fo::lights: p.timing.pass("Light uploads"); break; // The copies have no pass of their own.
        case fo::air:
            if (airPlan.sharing())
                p.timing.pass("Weather");
            break;
        case fo::visibility:
            if (test)
                drawSources.numbers = p.numbers.buffer;
            break;
        case fo::contacts:
        case fo::rays: shading(false); break;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        case fo::pose:
            if (p.studio)
                p.studio->mark(cmd, StudioTimer::light);
            break;
#endif
        default: break;
        }
        return true;
    };
    const auto after = [&](fo::Step step) {
        switch (step) {
        case fo::reflections: ReflectionPass::Camera::rest(cmd); break;
        case fo::contacts:
        case fo::rays: shading(true); break;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        case fo::smokeLight:
            if (p.studio)
                p.studio->mark(cmd, StudioTimer::scene);
            break;
#endif
        default: break;
        }
        return true;
    };
    const bool posing = p.skins.posing(), bending = packet.bend.count != 0;
    fo::Body body{
        .content = fo::Content{
            .now = prepared, .packet = packet, .camera = mixed, .work = cameraWork, .shaders = shaders, .lobed = shaders, .solids = solids,
            .opaque = opaque, .thin = p.thin.draws, .overlay = foreground,
            .blended = inspect ? passes::scene::Draws() : packet.transparent, // behind() has already counted them with the opaque draws.
            // With a second cluster round, the first depth pass precedes the capture. See fo::vulkanAgain.
            .seeing = p.seeing, .early = {}, .capture = {.apart = true, .early = !recovery.clusters},
            .blending = {.emitters = !p.apartPass && p.programs.has(Look::emitter), .halves = halves},
            .late = p.late, .receivers = p.receivers, .rounds = rounds, .counts = stats},
        .effects = fo::Effects{
            .settings = effects, .parts = p, .kept = p.kept,
            .has = {.lights = p.lit, .bounce = indirect, .pages = p.pages && p.pages->changed(), .sun = !p.trace},
            .sky = opened, .rain = &p.falling, .picks = picks,
            .trace = p.reflections ? &p.reflections->tracing() : nullptr, .traced = camera.reflection ? &camera.reflection->traced() : nullptr,
            .turn = camera.write, .smoke = p.smoke, .gas = gasWork, .mist = fogWork, .bounce = bounceWork,
            .pose = fo::Pose{posing, bending, [&] { return lentTail(p.context, geometry, p.skins.direct()); },
                             [&] { return lentVertices(p.context, geometry); }},
            .picture = camera.picture(p)},
        .hooks = fo::Hooks{
            .before = before, .after = after,
            .drawSky = [&](bool mirrored) {
                if (opened)
                    return opened->draw(cmd, mirrored);
                auto open = sceneView.scene();
                p.sky.draw(open, p.reversed);
            },
            .strips = strips,
            .pages = [&] {
                p.timing.pass("Shadow pages");
                if (const auto middle = pageRecording.commands()) {
                    cmd = p.timing.split(middle);
                    geometry.bindMesh(cmd);
                } else {
                    if (picks) {
                        const Pages::Clusters taken{*picks, p.shared(), packet.picked, rounds, gathered};
                        p.pages->encode(cmd, frame, geometry, lobes, &taken);
                    } else
                        p.pages->encode(cmd, frame, geometry, lobes, nullptr);
                }
            },
            .above = [&](const auto&, const EffectContext::Source& page, auto&& draw) {
                p.shelterMarks->bind(p.context.device, cmd, flight, page, activeInstances);
                auto roofView = p.shelterMarks->view({p.context, cmd, p.timing, drawSources, geometry, geometry.current()},
                                                     {.draws = ranges, .runs = geometry.runs, .order = &p.order}, lobes);
                Recorder to(p.context, cmd, drawSources);
                draw(roofView, to);
            },
            .mirror = [&](ReflectionPass::Trace::Loans& loans) { loans.mirror = camera.reflection->lend(p.shared(), *p.reflections); },
            .clouds = [&] {
                p.timing.pass("Clouds");
                opened->over(cmd, sceneSet);
            },
            .reads = [&](const passes::scene::Behind& next) { behind = next; },
            .copied = [&] {
                const auto& picture = camera.copy->picture;
                return tx::Binding{view, imageId(camera.scene.a), imageId(picture.colour), imageId(picture.distance)};
            },
            .copy = [&](bool distance) {
                passes::scene::copy(sceneView, p.sceneCopy, camera.copy->picture, {viewport.width, viewport.height}, travel, distance);
            },
            .snapshot = [&] {
                if (fsr) // Also on frames without history.
                    upscale->around.begin(cmd, p.shared().target(upscale->around.own(passes::upscale::Picture::mask)));
                maskPlan.begin(previous && reflecting && camera.reflection->reusesHistory(), opened && pictured, [&] { upscale->around.reflections(cmd, cameraConstants); },
                               [&] {
                                   if (!upscale->around.take(opened->cloudInputs()))
                                       throw std::logic_error("High clouds need the snapshot of the Vulkan upscaling");
                                   (void)upscale->around.clouds(cmd, cameraConstants, !previous || packet.view.reset || !camera.last.color());
                               },
                               [&] { upscale->around.snapshot(cmd, cameraConstants); });
            },
            .masks = [&] {
                maskPlan.finish([&] { upscale->around.composite(cmd, cameraConstants); }, [&] { upscale->around.remember(cmd, cameraConstants); }, [] {});
            }},
        .own = fo::Own{
            .trees = [&] {
                if (p.trace) {
                    p.timing.pass("Ray tracing structures");
                    p.trace->encode(cmd);
                }
                if (p.rays && p.rays->pending()) {
                    p.timing.pass("Ray acceleration structures");
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
                    if (p.studio)
                        p.studio->mark(cmd, StudioTimer::trees);
#endif
                    p.rays->build(cmd);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
                    if (p.studio)
                        p.studio->mark(cmd, StudioTimer::built);
#endif
                }
            },
            .rays = [&] { p.rays->encode(cmd); },
            .posed = [&](bool) { geometry.bindMesh(cmd); },
            .tested = [&] {
                if (!test)
                    return;
                drawSources.numbers = VK_NULL_HANDLE;
                rounds.untested();
                p.context.bindVertex(cmd, 1, p.numbers.buffer, 0, sizeof(uint32_t));
                p.hiding.close(*p.effectContext, *plan);
            },
            .behind = [&](bool keeps) {
                if (inspect && !packet.transparent.empty()) {
                    p.timing.pass("Transparent");
                    blended(packet.transparent, Look::layers);
                }
                if (apart) {
                    sceneView.close();
                    sceneView.open({.label = "Opaque", .place = rhi::Place::camera, .colour = {.before = true}, .depth = {true, keeps}});
                }
            },
            .covered = [&](bool keeps) {
                if (fsr) { // The masks start here, even without a blended surface.
                    sceneView.open({.label = "Transparent", .place = rhi::Place::masks, .colour = {.before = true}, .depth = {true, keeps}});
                    if (maskPlan.volumes)
                        reactiveGas(cmd, p.smoke, viewport);
                }
                if (!lost)
                    return;
                // The zero/zero blend keeps the depth lane and drops the stale velocity.
                sceneView.close();
                beginPass(cmd, p.apartPass, camera.moving, viewport, {});
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.sceneLayout, 0, 1, &sceneSet, 0, nullptr);
                if (halves)
                    blended(packet.transparent, Look::emitter);
                else
                    detail::splitEmitters(packet.transparent, std::span(packet.instances), [&](auto ids, bool emitter) {
                        if (emitter)
                            blended(ids, Look::emitter);
                    });
                vkCmdEndRenderPass(cmd);
            },
            .apart = apart, .later = lost}};
    if (recovery.clusters) // Neither returns early.
        (void)fo::record<fo::vulkanAgain>(sceneView, body);
    else
        (void)fo::record<fo::vulkan>(sceneView, body);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    if (p.studio)
        p.studio->mark(cmd, StudioTimer::resolve);
#endif
    const auto delivery = cameraWork.output(cameraInputs(), destination);
    const auto detail = [&](unsigned turn) {
        return p.reconstructs() ? p.shared().source((camera.locks.bytes() ? camera.locks : p.fallbackLocks).fields[turn]) : EffectContext::Source{};
    };
    passes::temporal::Sample sample; // Of this frame, kept for the next one.
    Recorder marks(p.context, cmd, drawSources); // For outlined shapes. Tracks the bindings from one list to the next.
    po::picture(
        sceneView,
        po::Screen{
            .steps = composition,
            .way = {.turn = camera.write, .size = {extent.width, extent.height}, .resolve = delivery.resolve,
                    .into = delivery.linear ? passes::resolve::Into::linear : passes::resolve::Into::display, .hosted = custom, .linear = delivery.linear,
                    .detail = p.reconstructs()},
            .parts = p, .kept = p.kept, .stock = &p.post, .rain = &p.falling, .drops = airPlan.work.drops, .lens = effects.finish,
            .resolved = delivery.linear ? p.finishing->both(view, camera.write)
                                        : EffectContext::Target{delivery.presents() ? p.outputPass : p.feedPass, camera.frames[camera.write]},
            .over = over,
            .mapped = delivery.linear ? p.finishing->all(view, high) : EffectContext::Target{},
            .linear = EffectContext::Lent{delivery.linear ? p.shared().source(p.finishing->picture(view)) : EffectContext::Source{}},
            .result = EffectContext::Lent{p.shared().source(feedback)},
            .frame = cameraConstants,
            .foreground = shadeThin ? p.shared().source(shadeThin->constants) : cameraConstants,
            .atmosphere = p.atmosphere.view ? p.shared().source(p.atmosphere) : EffectContext::Source{},
            .prior = detail(1 - camera.write),
            .next = EffectContext::Lent{detail(camera.write)},
            .turn = [&](po::Turn to) {
                if (to != po::Turn::drawHistory || !temporal || !camera.last.color())
                    return; // The render passes transition the images.
                // A queue fence protects descriptor reuse. Make the previous resolve's
                // storage writes visible to this resolve as it exchanges the two fields.
                VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &memory, 0, nullptr, 0, nullptr);
            },
            .upscale = [&](const EffectContext::Source& exposure) {
                const auto ending = delivery.linear ? p.finishing->alone(view) : upscale->around.at.screen();
                if (fsr) {
                    sample = passes::temporal::Sample::from(glm::vec2(frame.jitter), viewport.width, viewport.height, frame.eyeTime.w, frame.reserved[1].x);
                    const bool cut = !previous || packet.view.reset || !camera.last.color() || sample.seconds < camera.upscaled->seconds;
                    sharpened.ticket = upscale->encode(cmd, cameraConstants, passes::temporal::camera(sample, cut ? sample : *camera.upscaled, scale->clipPlanes,
                                                                                              packet.camera.halfExtent(), scale->phase, p.reversed, cut));
                    upscale->around.finish(cmd, cameraConstants, ending, delivery.linear, exposure);
                } else
                    upscale->around.spatial(cmd, cameraConstants, scale->render, {extent.width, extent.height}, ending, delivery.linear, exposure);
                if (camera.filled[camera.write] || (copy && camera.copy->paired()))
                    clearSampled(cmd, camera.history[camera.write], 0);
            },
            .thin = [&] {
                // Reuse the two camera attachments at display size.
                passes::scene::foreground(sceneView, p.thin.draws, stats ? &stats->opaque : nullptr, strips);
            },
            .told = [&] {
                return po::resolveFrame(frame, light.ambient, effects.resolve, packet.field, field ? field->program : FieldProgram{});
            },
            .shown = shown, // The passes over it blend only into the display image and leave the history unchanged.
            .overlays = overlays, .outline = packet.outline, .motion = {frame.temporal.z, frame.eyeTime.w}, .white = white,
            .bind = [&](auto&, const EffectContext::Source& page) { p.outlineMarks->bind(p.context.device, cmd, flight, page, activeInstances); },
            .emit = [&](auto&, auto shapes) {
                auto marked = p.outlineMarks->view(sceneFrame, {.draws = ranges, .runs = geometry.runs}, false);
                passes::scene::shapes(marked, marks, shaders, shapes);
            },
            .window = [&] { return shown; },
            .host = [&] {
                p.timing.pass("Last pass");
                beginPass(cmd, shown.pass, shown.frame, extent, {}, false, -1.f);
                po::borrowedPass([&] {
                    effects.lastPass->draw(composition.target.host(
                        LastPass::Frame{.instance = p.context.instanceHandle(),
                                        .physical = p.context.physical,
                                        .device = p.context.device,
                                        .family = p.context.family,
                                        .queue = p.context.queue,
                                        .commands = cmd,
                                        .pass = shown.pass}));
                }, [&] { vkCmdEndRenderPass(cmd); });
            }});
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    if (p.studio)
        p.studio->mark(cmd, StudioTimer::end);
#endif
    pageRecording.finish();
    // Both command buffers read instances. Complete host writes before
    // queue submission, also joining on any earlier exception via RAII.
    upload.finish();
    const auto accepted = [&](std::uint64_t serial, bool returned) {
        p.effectContext->submitted(serial);
        p.lightBuffer.submitted(p.shared());
        camera.lastSerial = serial;
        if (flightPlan.stagePending)
            geometry.acceptedEdits(); // Accepted copies survive presentation failure.
        // History, acceleration structures and borrowed overlay resources
        // belong to the queue even if the subsequent presentation fails.
        if (sharpened.ticket) {
            upscale->submitted(std::exchange(sharpened.ticket, 0));
            camera.upscaled = sample;
        }
        passes::submitted(serial, p.trace, p.rays, overlays.hud ? &p.hudPass : nullptr, fogWork, gasWork, field,
                          opened, geometry.pictures, geometry.terrain, camera.reflection);
        if (pool)
            pool->submitted(p.shared(), pool->store);
        if (!upscale && camera.upscale)
            camera.upscale->reset(), camera.upscaled.reset();
        camera.enlarged = upscale != nullptr;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        if (p.studio)
            p.studio->submitted();
#endif
        if (opened)
            p.skySerial = serial;
        p.airUnsent = false;
        if (p.finishing)
            p.finishing->submitted(); // Manual views count even without a linear pass.
        if (p.occlusion.ready())
            p.occlusion.submitted(view, occluder);
        if (posing || bending)
            p.deformSerial = serial;
        passes::deform::submitted(p.posing, view != 0, geometry.skin, flightPlan.ownsDeform && p.skins.active() ? &p.skins : nullptr);
        p.nextFlight = (flight + 1) % State::flights;
        // An accepted list owns the write side. A failed presentation
        // still needs a cut because the caller never committed this view.
        camera.filled[camera.write] = !upscale;
        camera.write ^= 1;
        camera.last = {returned, returned};
    };
    cameraWork.seal(true);
    p.timing.submitChecked(delivery.presents() ? display().image : VK_NULL_HANDLE, extent, accepted, [] {});
    p.lastPoints = points;
    p.lastDiffuseTail = std::max<uint64_t>(pointBytes, body.solved);
    p.lastDetail = camera.locks.bytes();
    p.lastSupersampled = camera.supersampled();
    if (view)
        p.feeds.drawn[view - 1] = 1;
}

void TransportPasses::present(const Hud& hud, glm::vec4 clear, const Geometry& geometry) {
    auto& p = *state;
    auto& window = *p.window;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    if (p.studio)
        throw std::logic_error("Vulkan studio timing measures a camera draw. Disable Quality::benchmark for HUD-only composition");
#endif
    detail::checkHud(hud.quads(), geometry.textures.formats, p.feeds.drawn);
    p.context.wait();
    auto& effects = p.shared();
    effects.begin(0);
    p.prepareHud(hud, geometry);
    const auto& picture = display();
    const po::Surface target{std::bit_cast<std::uint64_t>(picture.image),
                             {picture.extent.width, picture.extent.height}, std::uint32_t(picture.format),
                             bool(window.high), window.high ? window.high->white : 0.f};
    clear = target.clear(clear);
    const auto cmd = p.timing.begin();
    effects.open();
    p.timing.pass(hud.empty() ? render::ProfileName("Clear") : render::ProfileName("HUD"));
    const auto& high = window.high;
    EffectContext::Recorder recorder(cmd);
    p.hudPass.record(effects, recorder, {.pass = high ? high->clear : p.windowClear, .frame = high ? high->over : window.overlayFrame, .background = &clear});
    // Presentation may fail after the queue has started reading the HUD.
    p.timing.submitChecked(display().image, window.color.extent,
        [&](std::uint64_t serial, bool) {
            window.lastSerial = serial;
            p.posing.presented();
            passes::submitted(serial, effects, p.hudPass);
            p.nextFlight = 1 % State::flights;
        },
        [] {});
}
} // namespace raysynapse::gpu::vk
