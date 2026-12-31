// SPDX-License-Identifier: MIT
#include "volumes.hpp"
#include "../fog.hpp"
#include "../passes/weather.hpp"
#include "../passes/view-plan.hpp"

namespace engine::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto fs = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto vs = VK_SHADER_STAGE_VERTEX_BIT;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto pressureFormat = VK_FORMAT_R32G32_SFLOAT;
constexpr auto bendFormat = VK_FORMAT_R16G16_SFLOAT;
constexpr auto depthFormatLayer = VK_FORMAT_R32_SFLOAT;

struct Kernel {
    SetLayout bindings;
    Layout layout;
    Program program;
    void make(VkDevice device, std::span<const Slot> slots) {
        bindings = descriptorLayout(device, slots);
        layout = pipelineLayout(device, {bindings});
    }
};

// What the draws of a volume bind in one frame in flight.
struct Sets {
    VkDescriptorSet layer{}, march{}, join{}, streak{};
};

struct Layers {
    VkExtent2D layer{}, view{};
    Image depth, radiance, bend, behind;
    Framebuffer first, haze, smoke;
    std::array<Framebuffer, Context::maxFlights> over;
};
} // namespace

struct VolumePass::State {
    static constexpr unsigned flights = Context::maxFlights;
    Context& context;
    EffectContext& effects;
    VkSampleCountFlagBits samples;
    Sampler clamp;
    Pass layerPass, scenePass, marchPass, joinPass;
    Kernel layer, copy, march, join, streak;
    Pool pool;
    std::array<VkDescriptorSet, flights> picture{};
    std::vector<std::array<Sets, flights>> sets; // Of each volume.
    Layers layers;
    detail::VolumeFrame frame;
    VkExtent2D size{}, scaled{};
    unsigned activeFlight = 0;
    passes::volume::Composition composition;
    // The camera owns these images through recording and submission.
    const Image* colour = nullptr;
    const Image* sceneDepth = nullptr;
    passes::volume::Targets attachments() const {
        if (!colour || !sceneDepth)
            throw std::logic_error("No Vulkan smoke view to record");
        const auto id = [](const Image& image) { return std::bit_cast<std::uint64_t>(image.image); };
        return {id(*colour), id(*sceneDepth), id(layers.depth), id(layers.radiance), id(layers.bend), id(layers.behind),
                {size.width, size.height}, {layers.layer.width, layers.layer.height}, {layers.view.width, layers.view.height}};
    }
    uint64_t serial = 0;

    State(Context& ctx, EffectContext& shared, const Config& config, const Quality& quality)
        : context(ctx), effects(shared), samples(quality.sceneSamples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT), sets(quality.volumes) {
        const auto d = ctx.device;
        clamp = sampler(d, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        const std::string airPrefix = quality.weather ? "weather-" : quality.openSky ? "sky-" : "";
        const auto module = [&](const std::string& name, bool inAir = false) {
            return shader(d, config.shaderDirectory / ((inAir ? airPrefix : "") + "volume-" + name + ".spv"));
        };
        const auto layerTarget = [&](VkFormat format, bool withBend = false) {
            return colorPass(d, VK_FORMAT_UNDEFINED, sampled, format, withBend, VK_SAMPLE_COUNT_1_BIT, false,
                             false, false, false, {.second = bendFormat, .reused = true});
        };
        layerPass = layerTarget(depthFormatLayer);
        scenePass = layerTarget(hdr);
        marchPass = layerTarget(hdr, true);
        joinPass = colorPass(d, VK_FORMAT_UNDEFINED, sampled, hdr, false, samples, false, false, false, false,
                             {.resume = true});
        const auto triangle = module("vs");
        const auto screen = [&](Kernel& kernel, const std::string& name, VkRenderPass pass,
                                std::initializer_list<Slot> slots) {
            kernel.make(d, slots);
            const bool over = pass == joinPass;
            const bool accumulate = pass == marchPass;
            const bool spark = &kernel == &streak;
            const auto sparkVs = spark ? module("spark-vs") : Module{};
            kernel.program = graphics(ctx, {.pass = pass,
                                          .layout = kernel.layout,
                                          .vs = spark ? sparkVs.value : triangle.value,
                                          .ps = module(name, spark || accumulate),
                                          .mesh = false,
                                          .twoSided = true,
                                          .depth = false,
                                          .blended = over || accumulate,
                                          .premultiplied = true,
                                          .dual = accumulate,
                                          .perSample = over && samples == VK_SAMPLE_COUNT_4_BIT && !spark,
                                          .samples = over ? samples : VK_SAMPLE_COUNT_1_BIT,
                                          .volumeMarch = accumulate});
        };
        const std::string four = quality.sceneSamples == 4 ? "4" : "";
        screen(layer, "layer" + four, layerPass, {{13, uniform, fs}, {14, texture, fs}});
        screen(copy, "scene" + four, scenePass, {{14, texture, fs}});
        screen(march, "march", marchPass,
               {{0, uniform, fs},
                {12, storage, fs},
                {13, uniform, fs},
                {14, texture, fs},
                {15, filter, fs},
                {16, texture, fs},
                {17, texture, fs},
                {18, texture, fs},
                {19, texture, fs}});
        screen(join, "join" + four, joinPass,
               {{13, uniform, fs},
                {14, texture, fs},
                {15, filter, fs},
                {16, texture, fs},
                {17, texture, fs},
                {18, texture, fs},
                {19, texture, fs}});
        screen(streak, "spark-ps" + four, joinPass,
               {{0, uniform, fs},
                {12, storage, fs},
                {13, uniform, fs | vs},
                {14, texture, fs},
                {17, texture, fs},
                {20, storage, vs}});
        const auto all = flights * quality.volumes;
        pool = descriptorPool(d, flights + 4 * all, {{texture, flights + 13 * all}, {uniform, 6 * all}, {filter, 2 * all}, {storage, 3 * all}});
        for (unsigned k = 0; k < flights; ++k)
            picture[k] = allocate(d, pool, copy.bindings);
    }

    void constants(const passes::volume::SmokePass<EffectContext>&, std::span<const Buffer, flights> frames);
    void resize(VkExtent2D extent, const Image& color, unsigned flight);
    void bind(const passes::volume::SmokePass<EffectContext>&, const detail::VolumeJob&, const Image& depth, const Buffer& air, unsigned flight) const;
};

void VolumePass::State::constants(const passes::volume::SmokePass<EffectContext>& gas, std::span<const Buffer, flights> frames) {
    const auto d = context.device;
    for (unsigned slot = 0; slot < sets.size(); ++slot) {
        const auto view = gas.viewOf(effects, slot);
        for (unsigned k = 0; k < flights; ++k) {
            const auto make = [&](const Kernel& kernel) {
                const auto set = allocate(d, pool, kernel.bindings);
                bindBuffer(d, set, 13, {view.buffer, view.offset, view.bytes}, uniform);
                return set;
            };
            const auto& f = sets[slot][k] = {make(layer), make(march), make(join), make(streak)};
            for (const auto set : {f.march, f.streak})
                bindBuffer(d, set, 0, uniform, frames[k]);
            for (const auto set : {f.march, f.join})
                bindSampler(d, set, 15, clamp);
        }
    }
}

void VolumePass::State::resize(VkExtent2D extent, const Image& color, unsigned flight) {
    size = extent;
    const auto n = passes::volume::layerSize({extent.width, extent.height}, frame.layerScale);
    scaled = {n.x, n.y};
    const auto behind = frame.needsSceneCopy() ? extent : VkExtent2D{};
    const auto d = context.device;
    if (scaled.width > layers.layer.width || scaled.height > layers.layer.height ||
        behind.width > layers.view.width || behind.height > layers.view.height) {
        context.wait(serial);
        Layers next;
        next.layer = {(std::max)(scaled.width, layers.layer.width),
                      (std::max)(scaled.height, layers.layer.height)};
        next.view = {(std::max)(behind.width, layers.view.width), (std::max)(behind.height, layers.view.height)};
        constexpr auto use = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        next.depth = Image(context, next.layer, depthFormatLayer, use);
        next.radiance = Image(context, next.layer, hdr, use);
        next.bend = Image(context, next.layer, bendFormat, use);
        next.first = framebuffer(d, layerPass, next.layer, std::array{next.depth.view});
        next.smoke = framebuffer(d, marchPass, next.layer, std::array{next.radiance.view, next.bend.view});
        if (next.view.width) {
            next.behind = Image(context, next.view, hdr, use);
            next.haze = framebuffer(d, scenePass, next.view, std::array{next.behind.view});
        }
        std::swap(layers, next);
    }
    layers.over[flight] = framebuffer(d, joinPass, size, std::array{color.view});
    bindTexture(d, picture[flight], 14, color.view);
}

void VolumePass::State::bind(const passes::volume::SmokePass<EffectContext>& gas, const detail::VolumeJob& job, const Image& depth,
                             const Buffer& air, unsigned flight) const {
    const auto d = context.device;
    const auto& f = sets[job.slot][flight];
    bindTexture(d, f.layer, 14, depth.view);
    bindBuffer(d, f.march, 12, storage, air);
    bindTexture(d, f.march, 14, layers.depth.view);
    bindTexture(d, f.march, 16, gas.gas(job.slot, passes::volume::latest(job, gas.now(job.slot))).view);
    bindTexture(d, f.march, 17, gas.flow(job.slot).view);
    bindTexture(d, f.march, 18, gas.lit(job.slot, 0).view);
    bindTexture(d, f.march, 19, gas.lit(job.slot, 1).view);
    bindTexture(d, f.join, 14, depth.view);
    bindTexture(d, f.join, 16, layers.depth.view);
    bindTexture(d, f.join, 17, layers.radiance.view);
    bindTexture(d, f.join, 18, layers.bend.view);
    // Without heat shimmer the snapshot may never have been written.
    bindTexture(d, f.join, 19, job.view.up.w > 0 ? layers.behind.view : layers.radiance.view);
    bindBuffer(d, f.streak, 12, storage, air);
    bindTexture(d, f.streak, 14, depth.view);
    bindTexture(d, f.streak, 17, layers.radiance.view);
    bindBuffer(d, f.streak, 20, storage, gas.sparks(job.slot));
}

VolumePass::VolumePass(Context& ctx, EffectContext& effects, const Config& config, const Quality& quality,
                       std::span<const Buffer, Context::maxFlights> frames) {
    if (!ctx.features.shaderStorageImageExtendedFormats || !ctx.features.independentBlend || (quality.sceneSamples == 4 && !ctx.features.sampleRateShading))
        throw std::invalid_argument("Vulkan volumes require shaderStorageImageExtendedFormats, independentBlend and sampleRateShading at 4x");
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(ctx.physical, VK_FORMAT_R32G32_SFLOAT, &properties);
    if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))
        throw std::invalid_argument("Vulkan volumes require RG32F storage images");
    gas.create(effects, 1 + unsigned(maxTargets), quality.volumes, quality.weather ? "weather-" : quality.openSky ? "sky-" : "", quality.shadowPages != 0);
    state = std::make_unique<State>(ctx, effects, config, quality);
    state->constants(gas, frames);
}
VolumePass::~VolumePass() = default;

const detail::VolumeFrame& VolumePass::frame() const noexcept {
    return state->frame;
}
uint64_t VolumePass::bytes() const noexcept {
    const auto& layers = state->layers;
    return gas.bytes() + uint64_t(layers.layer.width) * layers.layer.height * 16 + uint64_t(layers.view.width) * layers.view.height * 8;
}

void VolumePass::prepare(const detail::ViewPacket& packet, const Effects& effects, const detail::Constants& constants,
                         const passes::view::Air& plan, const Image& color, const Image& depth, const Buffer& air, unsigned flight) {
    auto& p = *state;
    p.activeFlight = flight;
    p.colour = p.sceneDepth = nullptr;
    const auto reserve = [&] {
        try {
            if (gas.reserve(p.effects, p.frame, *packet.volumes, packet.lamps.size())) {
                if (p.frame.any())
                    p.resize({packet.temporal.width, packet.temporal.height}, color, flight);
                return true;
            }
        } catch (const OutOfMemory&) {
            gas.clear(p.effects); // Fewer cells leave room for the layers.
        }
        p.layers = {};
        p.serial = 0;
        return false;
    };
    passes::view::smoke(p.frame, packet, effects, constants, plan, unsigned(p.samples), "Vulkan ran out of memory for the volume cells or smoke layer", reserve);
    if (!p.frame.any())
        return;
    for (const auto& job : p.frame.jobs)
        if (job.visible)
            p.bind(gas, job, depth, air, flight);
    p.colour = &color;
    p.sceneDepth = &depth;
    p.composition.open(p.frame, p.attachments(), [&](unsigned slot) { return gas.now(slot); });
}

void VolumePass::depthChanged() noexcept {
    state->composition.depthChanged();
}

void VolumePass::draw(VkCommandBuffer cmd, size_t begin, size_t end) {
    auto& p = *state;
    const unsigned flight = p.activeFlight;
    auto& layer = p.layers;
    const auto use = [&](const Kernel& kernel, VkDescriptorSet set) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, kernel.layout, 0, 1, &set, 0, nullptr);
    };
    const auto fill = [&](const detail::VolumeRect& rect) {
        const auto n = rect.high - rect.low;
        const VkRect2D area{{rect.low.x, rect.low.y}, {unsigned(n.x), unsigned(n.y)}};
        vkCmdSetScissor(cmd, 0, 1, &area);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    };
    const auto depth = [&](const passes::volume::Group& group, auto rects) {
        beginPass(cmd, p.layerPass, layer.first, p.scaled, {}, false, -1);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layer.program);
        use(p.layer, p.sets[group.plumes[group.first].slot][flight].layer);
        for (const auto& rect : rects)
            fill(rect);
        vkCmdEndRenderPass(cmd);
    };
    const auto march = [&](const passes::volume::Group& group) {
        beginPass(cmd, p.marchPass, layer.smoke, p.scaled, {0, 0, 0, 1}, true, -1);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.march.program);
        group.march([&](unsigned, const auto& job, const auto& rect) {
            use(p.march, p.sets[job.slot][flight].march);
            fill(rect);
        });
        vkCmdEndRenderPass(cmd);
    };
    const auto copy = [&](auto rects) {
        beginPass(cmd, p.scenePass, layer.haze, p.size, {}, false, -1);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.copy.program);
        use(p.copy, p.picture[flight]);
        for (const auto& rect : rects)
            fill(rect);
        vkCmdEndRenderPass(cmd);
    };
    const auto join = [&](const passes::volume::Group& group) {
        beginPass(cmd, p.joinPass, layer.over[flight], p.size, {}, false, -1);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.join.program);
        use(p.join, p.sets[group.plumes[group.speaker].slot][flight].join);
        for (const auto& rect : group.here)
            fill(rect);
        const VkRect2D full{{0, 0}, p.size};
        vkCmdSetScissor(cmd, 0, 1, &full);
        group.sparks([&](unsigned, unsigned slot, unsigned count) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.streak.program);
            use(p.streak, p.sets[slot][flight].streak);
            vkCmdDraw(cmd, 6, count, 0, 0);
        });
        vkCmdEndRenderPass(cmd);
    };
    p.composition.record(begin, end, p.attachments(), depth, march, copy, join);
}

void VolumePass::submitted(uint64_t serial) noexcept {
    auto& p = *state;
    p.colour = p.sceneDepth = nullptr;
    if (!p.frame.jobs.empty())
        p.serial = serial ? serial : p.context.submittedSerial();
}
} // namespace engine::gpu::vk
