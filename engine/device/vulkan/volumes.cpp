// SPDX-License-Identifier: MIT
#include "volumes.hpp"
#include "pages.hpp"
#include "../fog.hpp"
#include "../passes/volume.hpp"
#include "../passes/weather.hpp"
#include "../passes/view-plan.hpp"

namespace engine::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto target = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto dynamic = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto cs = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto fs = VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto vs = VK_SHADER_STAGE_VERTEX_BIT;
constexpr auto stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto pressureFormat = VK_FORMAT_R32G32_SFLOAT;
constexpr auto bendFormat = VK_FORMAT_R16G16_SFLOAT;
constexpr auto depthFormatLayer = VK_FORMAT_R32_SFLOAT;
constexpr VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

struct Kernel {
    SetLayout bindings;
    Layout layout;
    Program program;
    void make(VkDevice device, std::span<const Slot> slots) {
        bindings = descriptorLayout(device, slots);
        layout = pipelineLayout(device, {bindings});
    }
};

void publish(VkCommandBuffer cmd, VkPipelineStageFlags next = stage) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, stage | VK_PIPELINE_STAGE_TRANSFER_BIT, next, 0, 1, &memory, 0, nullptr, 0,
                         nullptr);
}

void initialize(VkCommandBuffer cmd, const Image& image, VkImageLayout layout) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image.image;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = whole;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = layout;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &barrier);
}

// Keep the alternating sample and storage views of the gas in GENERAL.
// The pressure solver reads one set of cells and writes its neighbour nine
// times per step. Only a compute dependency is needed between sweeps.
void cell(VkDevice device, VkDescriptorSet set, uint32_t slot, const Image& image) {
    const VkDescriptorImageInfo info{VK_NULL_HANDLE, image.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = slot;
    w.descriptorCount = 1;
    w.descriptorType = texture;
    w.pImageInfo = &info;
    vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
}

struct Region {
    struct FlightSets {
        std::array<VkDescriptorSet, 2> advect{}, diverge{}, press{}, fly{}, measure{};
        VkDescriptorSet voxels{}, project{}, settle{}, follow{}, illuminate{}, layer{}, march{}, join{},
            streak{};
    };
    glm::uvec3 cells{};
    std::array<Image, 2> velocity, gas, pressure, light;
    Image solids, pattern;
    Buffer sums, flames, sparks, upload;
    Pool pool;
    std::array<FlightSets, Context::maxFlights> sets{};
    unsigned now = 0, pending = 0;
    uint64_t painted = UINT64_MAX, painting = UINT64_MAX;
    bool fresh = true, copy = false;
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
    const Pages* pages;
    std::array<const Buffer*, flights> frameBuffers{};
    const Image& normals;
    VkSampleCountFlagBits samples;
    uint32_t stride, stepStride, viewStride;
    std::array<Buffer, flights> constants;
    Buffer clearSky;
    const Buffer* shares{};
    Sampler clamp, repeat;
    Pass layerPass, scenePass, marchPass, joinPass;
    Kernel voxels, advect, diverge, pressure, project, fly, measure, settle, follow, illuminate;
    Kernel layer, copy, march, join, streak;
    Pool pool;
    std::array<VkDescriptorSet, flights> picture{};
    std::vector<Region> regions;
    Layers layers;
    detail::VolumeFrame gas;
    VkExtent2D size{}, scaled{};
    unsigned activeFlight = 0;
    passes::volume::Schedule schedule;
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
    bool advancing = false;

    State(Context& ctx, const Config& config, const Quality& quality, const Pages* shadow,
          std::span<const Buffer, flights> frames, const Image& sun)
        : context(ctx), pages(shadow), normals(sun),
          samples(quality.sceneSamples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT),
          regions(quality.volumes) {
        for (unsigned k = 0; k < flights; ++k)
            frameBuffers[k] = &frames[k];
        if (!ctx.features.shaderStorageImageExtendedFormats || !ctx.features.independentBlend ||
            (quality.sceneSamples == 4 && !ctx.features.sampleRateShading))
            throw std::invalid_argument("Vulkan volumes require shaderStorageImageExtendedFormats, "
                                        "independentBlend and sampleRateShading at 4x");
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(ctx.physical, pressureFormat, &properties);
        if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))
            throw std::invalid_argument("Vulkan volumes require RG32F storage images");
        const auto d = ctx.device;
        const uint32_t alignment = uint32_t(ctx.properties.limits.minUniformBufferOffsetAlignment);
        const auto align = [&](uint32_t length) { return (length + alignment - 1) / alignment * alignment; };
        stepStride = align(sizeof(detail::VolumeStep));
        viewStride = align(sizeof(detail::VolumeView));
        stride = viewStride + passes::volume::turns * stepStride;
        for (unsigned k = 0; k < flights; ++k)
            constants[k] = Buffer(ctx, VkDeviceSize(stride) * quality.volumes,
                                  VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        clamp = sampler(d, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        repeat = sampler(d, VK_SAMPLER_ADDRESS_MODE_REPEAT);
        const std::string airPrefix = quality.weather ? "weather-" : quality.openSky ? "sky-" : "";
        const auto module = [&](const std::string& name, bool inAir = false) {
            return shader(d, config.shaderDirectory / ((inAir ? airPrefix : "") + "volume-" + name + ".spv"));
        };
        const auto program = [&](Kernel& kernel, const char* name, std::initializer_list<Slot> slots) {
            kernel.make(d, slots);
            kernel.program = computePipeline(ctx, kernel.layout, module(name));
        };
        program(voxels, "voxels", {{0, dynamic, cs}, {1, texture, cs}, {2, filter, cs}, {3, target, cs}});
        program(advect, "advect",
                {{0, dynamic, cs},
                 {1, texture, cs},
                 {2, texture, cs},
                 {3, texture, cs},
                 {4, filter, cs},
                 {5, target, cs},
                 {6, target, cs}});
        program(diverge, "diverge",
                {{0, dynamic, cs}, {1, texture, cs}, {2, texture, cs}, {3, texture, cs}, {4, target, cs}});
        program(pressure, "pressure", {{0, dynamic, cs}, {1, texture, cs}, {2, target, cs}});
        program(project, "project", {{0, dynamic, cs}, {1, texture, cs}, {2, texture, cs}, {3, target, cs}});
        program(fly, "sparks",
                {{0, dynamic, cs},
                 {1, texture, cs},
                 {2, texture, cs},
                 {3, texture, cs},
                 {4, filter, cs},
                 {5, storage, cs}});
        program(measure, "measure",
                {{13, uniform, cs}, {14, texture, cs}, {15, filter, cs}, {16, storage, cs}});
        program(settle, "settle", {{13, uniform, cs}, {14, storage, cs}, {15, storage, cs}});
        program(follow, "follow", {{13, uniform, cs}, {14, storage, cs}, {15, storage, cs}});
        std::vector<Slot> lit{{0, uniform, cs},  {3, texture, cs},  {5, storage, cs},
                              {13, uniform, cs}, {14, texture, cs}, {15, filter, cs},
                              {16, storage, cs}, {17, target, cs},  {18, target, cs}};
        lit.reserve(lit.size() + 5);
        if (!airPrefix.empty()) {
            // The light pass reads the stand-alone cloud map, unlike the
            // camera and ray march that read its copy inside the air table.
            constexpr std::array<uint32_t, 16> clear{};
            clearSky = Buffer(ctx, sizeof(clear), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            clearSky.write(clear.data(), sizeof(clear));
            lit.push_back({19, storage, cs});
        }
        if (pages) {
            lit.insert(lit.end(), {{7, storage, cs}, {8, texture, cs}, {9, filter, cs}, {10, filter, cs}});
        }
        illuminate.make(d, lit);
        illuminate.program =
            computePipeline(ctx, illuminate.layout, module(pages ? "light-pages" : "light", true));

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
        pool = descriptorPool(d, flights, {{texture, flights}});
        for (unsigned k = 0; k < flights; ++k)
            picture[k] = allocate(d, pool, copy.bindings);
    }

    Region create(unsigned index, glm::uvec3 cells) const;
    void paint(Region&, const detail::VolumeJob&, const detail::VolumePlan&) const;
    void resize(VkExtent2D extent, const Image& color, unsigned flight);
    void bind(Region&, const detail::VolumeJob&, const Image& depth, const Buffer& air, unsigned flight) const;
};

Region VolumePass::State::create(unsigned index, glm::uvec3 cells) const {
    Region s;
    s.cells = cells;
    const auto d = context.device;
    const auto volume = [&](glm::uvec3 n, VkFormat format) {
        return Image(context, {n.x, n.y}, format,
                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                         VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                     VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, VK_SAMPLE_COUNT_1_BIT, 0, n.z);
    };
    for (unsigned i = 0; i < 2; ++i) {
        s.velocity[i] = volume(cells, hdr);
        s.gas[i] = volume(cells, hdr);
        s.pressure[i] = volume(cells, pressureFormat);
        s.light[i] = volume((cells + 1u) / 2u, hdr);
    }
    s.solids = volume(cells, hdr);
    const auto data = [&](VkDeviceSize bytes) {
        return Buffer(context, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      Buffer::Placement::local);
    };
    s.sums = data(5 * 8 * 4);
    s.flames = data(10 * 16);
    s.sparks = data(detail::volumeSparkBytes);
    s.pool = descriptorPool(d, 19 * flights,
                            {{dynamic, 10 * flights},
                             {uniform, 12 * flights},
                             {texture, 41 * flights},
                             {filter, 12 * flights},
                             {storage, 15 * flights},
                             {target, 12 * flights}});
    for (unsigned k = 0; k < flights; ++k) {
        auto& f = s.sets[k];
        const auto make = [&](const Kernel& kernel, bool stepping = false) {
            const auto set = allocate(d, s.pool, kernel.bindings);
            if (stepping)
                bindBuffer(d, set, 0, dynamic, constants[k], index * stride + viewStride,
                           sizeof(detail::VolumeStep));
            else
                bindBuffer(d, set, 13, uniform, constants[k], index * stride, sizeof(detail::VolumeView));
            return set;
        };
        f.voxels = make(voxels, true);
        bindSampler(d, f.voxels, 2, repeat);
        bindStorageImage(d, f.voxels, 3, s.solids.view);
        for (unsigned i = 0; i < 2; ++i) {
            const auto move = f.advect[i] = make(advect, true);
            const auto spark = f.fly[i] = make(fly, true);
            for (const auto set : {move, spark}) {
                cell(d, set, 1, s.velocity[0]);
                cell(d, set, 2, s.gas[i]);
                cell(d, set, 3, s.solids);
                bindSampler(d, set, 4, clamp);
            }
            bindStorageImage(d, move, 5, s.velocity[1].view);
            bindStorageImage(d, move, 6, s.gas[1 - i].view);
            bindBuffer(d, spark, 5, storage, s.sparks);

            const auto field = f.diverge[i] = make(diverge, true);
            cell(d, field, 1, s.velocity[1]);
            cell(d, field, 2, s.gas[1 - i]);
            cell(d, field, 3, s.pressure[0]);
            bindStorageImage(d, field, 4, s.pressure[1].view);
            const auto sweep = f.press[i] = make(pressure, true);
            cell(d, sweep, 1, s.pressure[1 - i]);
            bindStorageImage(d, sweep, 2, s.pressure[i].view);
            const auto total = f.measure[i] = make(measure);
            cell(d, total, 14, s.gas[i]);
            bindSampler(d, total, 15, clamp);
            bindBuffer(d, total, 16, storage, s.sums);
        }
        f.project = make(project, true);
        cell(d, f.project, 1, s.pressure[0]);
        cell(d, f.project, 2, s.velocity[1]);
        bindStorageImage(d, f.project, 3, s.velocity[0].view);
        f.settle = make(settle);
        bindBuffer(d, f.settle, 14, storage, s.sums);
        bindBuffer(d, f.settle, 15, storage, s.flames);
        f.follow = make(follow);
        bindBuffer(d, f.follow, 14, storage, s.flames);
        f.illuminate = make(illuminate);
        bindBuffer(d, f.illuminate, 0, uniform, *frameBuffers[k]);
        bindTexture(d, f.illuminate, 3, normals.view);
        bindSampler(d, f.illuminate, 15, clamp);
        bindBuffer(d, f.illuminate, 16, storage, s.flames);
        bindStorageImage(d, f.illuminate, 17, s.light[0].view);
        bindStorageImage(d, f.illuminate, 18, s.light[1].view);
        if (pages)
            pages->bind(f.illuminate, k);
        f.layer = make(layer);
        f.march = make(march);
        bindBuffer(d, f.march, 0, uniform, *frameBuffers[k]);
        bindSampler(d, f.march, 15, clamp);
        cell(d, f.march, 17, s.velocity[0]);
        cell(d, f.march, 18, s.light[0]);
        cell(d, f.march, 19, s.light[1]);
        f.join = make(join);
        bindSampler(d, f.join, 15, clamp);
        f.streak = make(streak);
        bindBuffer(d, f.streak, 0, uniform, *frameBuffers[k]);
        bindBuffer(d, f.streak, 20, storage, s.sparks);
    }
    return s;
}

void VolumePass::State::paint(Region& s, const detail::VolumeJob& job, const detail::VolumePlan& plan) const {
    s.copy = false;
    if (!job.voxels || job.steps.empty() || s.painted == plan.patternVersion(job.slot))
        return;
    const auto n = glm::max(plan.patternSize(job.slot), glm::uvec2(1));
    if (s.pattern.extent.width != n.x || s.pattern.extent.height != n.y) {
        s.pattern = Image(context, {n.x, n.y}, VK_FORMAT_R8_UNORM,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        for (unsigned k = 0; k < flights; ++k)
            bindTexture(context.device, s.sets[k].voxels, 1, s.pattern.view);
        s.painted = UINT64_MAX;
    }
    const auto& pixels = plan.pattern(job.slot);
    const auto bytes = (std::max)(size_t(1), pixels.size());
    if (s.upload.size < bytes)
        s.upload = Buffer(context, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    constexpr uint8_t white = 255;
    s.upload.write(pixels.empty() ? &white : pixels.data(), bytes);
    s.painting = plan.patternVersion(job.slot);
    s.copy = true;
}

void VolumePass::State::resize(VkExtent2D extent, const Image& color, unsigned flight) {
    size = extent;
    const auto n = passes::volume::layerSize({extent.width, extent.height}, gas.layerScale);
    scaled = {n.x, n.y};
    const auto d = context.device;
    if (scaled.width > layers.layer.width || scaled.height > layers.layer.height ||
        size.width > layers.view.width || size.height > layers.view.height) {
        Layers next;
        next.layer = {(std::max)(scaled.width, layers.layer.width),
                      (std::max)(scaled.height, layers.layer.height)};
        next.view = {(std::max)(size.width, layers.view.width), (std::max)(size.height, layers.view.height)};
        constexpr auto use = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        next.depth = Image(context, next.layer, depthFormatLayer, use);
        next.radiance = Image(context, next.layer, hdr, use);
        next.bend = Image(context, next.layer, bendFormat, use);
        next.behind = Image(context, next.view, hdr, use);
        next.first = framebuffer(d, layerPass, next.layer, std::array{next.depth.view});
        next.smoke = framebuffer(d, marchPass, next.layer, std::array{next.radiance.view, next.bend.view});
        next.haze = framebuffer(d, scenePass, next.view, std::array{next.behind.view});
        std::swap(layers, next);
    }
    layers.over[flight] = framebuffer(d, joinPass, size, std::array{color.view});
    bindTexture(d, picture[flight], 14, color.view);
}

void VolumePass::State::bind(Region& s, const detail::VolumeJob& job, const Image& depth,
                             const Buffer& air, unsigned flight) const {
    const auto d = context.device;
    const auto& f = s.sets[flight];
    const auto& latest = s.gas[s.pending];
    cell(d, f.illuminate, 14, latest);
    bindTexture(d, f.layer, 14, depth.view);
    bindBuffer(d, f.march, 12, storage, air);
    bindTexture(d, f.march, 14, layers.depth.view);
    cell(d, f.march, 16, latest);
    bindTexture(d, f.join, 14, depth.view);
    bindTexture(d, f.join, 16, layers.depth.view);
    bindTexture(d, f.join, 17, layers.radiance.view);
    bindTexture(d, f.join, 18, layers.bend.view);
    // Without heat shimmer the snapshot may never have been written.
    bindTexture(d, f.join, 19, job.view.up.w > 0 ? layers.behind.view : layers.radiance.view);
    bindBuffer(d, f.streak, 12, storage, air);
    bindTexture(d, f.streak, 14, depth.view);
    bindTexture(d, f.streak, 17, layers.radiance.view);
}

VolumePass::VolumePass(Context& ctx, const Config& config, const Quality& quality, const Pages* pages,
                       std::span<const Buffer, Context::maxFlights> frames, const Image& normals)
    : state(std::make_unique<State>(ctx, config, quality, pages, frames, normals)) {}
VolumePass::~VolumePass() = default;

void VolumePass::replacePages(const Pages& pages) {
    for (const auto& region : state->regions)
        for (unsigned k = 0; k < State::flights; ++k)
            if (region.sets[k].illuminate)
                pages.bind(region.sets[k].illuminate, k);
    state->pages = &pages;
}
bool VolumePass::active() const noexcept {
    return !state->gas.jobs.empty();
}
bool VolumePass::advancing() const noexcept {
    return state->advancing;
}
const detail::VolumeFrame& VolumePass::frame() const noexcept {
    return state->gas;
}
uint64_t VolumePass::bytes() const noexcept {
    const auto& p = *state;
    uint64_t sum = uint64_t(p.layers.layer.width) * p.layers.layer.height * 16 +
                   uint64_t(p.layers.view.width) * p.layers.view.height * 8;
    for (const auto& region : p.regions)
        if (region.solids.image)
            sum += detail::volumeBytes(region.cells);
    return sum;
}
uint64_t VolumePass::extraBytes() const noexcept {
    const auto& p = *state;
    uint64_t sum = 0;
    for (unsigned k = 1; k < State::flights; ++k)
        sum += p.constants[k].size;
    return sum;
}

void VolumePass::prepare(const detail::ViewPacket& packet, const Effects& effects, const detail::Constants& constants,
                         const passes::view::Air& plan, const Image& color, const Image& depth, const Buffer& lights,
                         const Buffer& air, const Buffer* cloudShadow, const Buffer* skyShares, unsigned flight) try {
    auto& p = *state;
    p.activeFlight = flight;
    p.shares = skyShares;
    p.colour = p.sceneDepth = nullptr;
    p.advancing = false;
    p.schedule = {};
    // Memory that runs out further down ends in the handler of this function.
    passes::view::smoke(p.gas, packet, effects, constants, plan, unsigned(p.samples), "", [] { return true; });
    if (!packet.volumes || packet.volumes->empty())
        return;
    const VkExtent2D extent{packet.temporal.width, packet.temporal.height};
    p.schedule.prepare(p.gas, p.regions.size(), packet.lamps.size());
    bool anyActive = p.schedule.follows();
    bool needsSync = false;
    for (const auto& job : p.gas.jobs) {
        const auto& s = p.regions.at(job.slot);
        const bool regionResize = s.fresh || s.cells != job.cells;
        const bool patternCopy =
            job.voxels && !job.steps.empty() && s.painted != packet.volumes->patternVersion(job.slot);
        needsSync |= regionResize || patternCopy;
        if (regionResize || !job.steps.empty() || job.visible)
            anyActive = true;
    }
    if (!anyActive) {
        p.gas.jobs.clear();
        p.gas.follows = false;
        return;
    }
    const bool visible = p.gas.any();
    if (visible) {
        const auto scaled = passes::volume::layerSize({extent.width, extent.height}, p.gas.layerScale);
        if (scaled.x > p.layers.layer.width || scaled.y > p.layers.layer.height ||
            extent.width > p.layers.view.width || extent.height > p.layers.view.height)
            needsSync = true;
    }
    if (needsSync)
        p.context.wait(p.serial);
    if (visible)
        p.resize(extent, color, flight);
    p.advancing = p.schedule.follows();
    auto& ubo = p.constants[flight];
    for (const auto& job : p.gas.jobs) {
        auto& s = p.regions.at(job.slot);
        if (s.cells != job.cells)
            s = p.create(job.slot, job.cells);
        const auto at = job.slot * p.stride;
        ubo.write(&job.view, sizeof(job.view), at);
        for (unsigned i = 0; i < job.steps.size(); ++i)
            ubo.write(&job.steps[i], sizeof(detail::VolumeStep),
                      at + p.viewStride + i * p.stepStride);
        p.paint(s, job, *packet.volumes);
        s.pending = passes::volume::latest(job, s.now);
        const auto& f = s.sets[flight];
        bindBuffer(p.context.device, f.follow, 15, storage, lights);
        bindBuffer(p.context.device, f.illuminate, 5, storage, lights);
        if (p.clearSky.buffer)
            bindBuffer(p.context.device, f.illuminate, 19, storage, cloudShadow ? *cloudShadow : p.clearSky);
        if (job.visible)
            p.bind(s, job, depth, air, flight);
        p.advancing |= !job.steps.empty() || s.fresh;
    }
    if (visible) {
        p.colour = &color;
        p.sceneDepth = &depth;
        p.composition.open(p.gas, p.attachments(), [&](unsigned slot) { return p.regions.at(slot).now; });
    }
} catch (const OutOfMemory&) {
    // Drop the simulation as a whole. A failed partial allocation must not
    // leave one slot at a different resolution from the plan's next step.
    auto& p = *state;
    p.context.wait();
    p.serial = 0;
    p.advancing = false;
    p.schedule = {};
    p.gas.jobs.clear();
    p.layers = {};
    for (auto& region : p.regions)
        region = {};
    packet.volumes->shrink("Vulkan ran out of memory for the volume cells or smoke layer");
}

void VolumePass::step(VkCommandBuffer cmd, detail::VolumePlan& plan, passes::volume::Pending& pending) {
    auto& p = *state;
    const unsigned flight = p.activeFlight;
    // Order shared simulation images and buffers after any prior flight's reads or writes.
    VkMemoryBarrier prior{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    prior.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    prior.dstAccessMask =
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             stage | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         stage | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &prior, 0, nullptr, 0, nullptr);
    bool anyInit = false;
    for (const auto& job : p.gas.jobs) {
        const auto& s = p.regions[job.slot];
        if (s.fresh) {
            anyInit = true;
            const VkClearColorValue zero{};
            for (const auto* image : {&s.velocity[0], &s.velocity[1], &s.gas[0], &s.gas[1], &s.pressure[0],
                                      &s.pressure[1], &s.solids, &s.light[0], &s.light[1]}) {
                initialize(cmd, *image, VK_IMAGE_LAYOUT_GENERAL);
                vkCmdClearColorImage(cmd, image->image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &whole);
            }
            for (const auto* buffer : {&s.sums, &s.flames, &s.sparks})
                vkCmdFillBuffer(cmd, buffer->buffer, 0, VK_WHOLE_SIZE, 0);
        }
        if (s.copy) {
            anyInit = true;
            initialize(cmd, s.pattern, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {s.pattern.extent.width, s.pattern.extent.height, 1};
            vkCmdCopyBufferToImage(cmd, s.upload.buffer, s.pattern.image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            VkImageMemoryBarrier ready{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            ready.image = s.pattern.image;
            ready.srcQueueFamilyIndex = ready.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            ready.subresourceRange = whole;
            ready.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            ready.newLayout = sampled;
            ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, stage, 0, 0, nullptr, 0, nullptr, 1,
                                 &ready);
        }
    }
    if (anyInit)
        publish(cmd);
    const auto run = [&](const Kernel& kernel, VkDescriptorSet set, unsigned turn, glm::uvec3 groups) {
        const auto offset = turn * p.stepStride;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, kernel.layout, 0, 1, &set, 1, &offset);
        vkCmdDispatch(cmd, groups.x, groups.y, groups.z);
    };
    using passes::volume::Pass;
    for (const auto& batch : p.schedule.simulation()) {
        const auto compute = [&](const Kernel& kernel, auto select) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, kernel.program);
            batch.each(p.gas, [&](unsigned, const auto& job) {
                const auto& s = p.regions[job.slot];
                run(kernel, select(s.sets[flight], s), batch.constants(job), batch.groups(job));
            });
        };
        switch (batch.pass) {
        case Pass::voxels:
            compute(p.voxels, [](const auto& f, const Region&) { return f.voxels; });
            break;
        case Pass::advect:
            compute(p.advect, [&](const auto& f, const Region& s) { return f.advect[batch.gas(s.now)]; });
            break;
        case Pass::diverge:
            compute(p.diverge, [&](const auto& f, const Region& s) { return f.diverge[batch.gas(s.now)]; });
            break;
        case Pass::pressure:
            compute(p.pressure, [&](const auto& f, const Region&) { return f.press[batch.target]; });
            break;
        case Pass::project:
            compute(p.project, [](const auto& f, const Region&) { return f.project; });
            break;
        case Pass::fly:
            compute(p.fly, [](const auto& f, const Region& s) { return f.fly[s.pending]; });
            continue; // Measures are independent. Publish both together.
        case Pass::measure:
            batch.each(p.gas, [&](unsigned, const auto& job) {
                const auto& s = p.regions[job.slot];
                const auto n = batch.groups(job);
                dispatch(cmd, p.measure.layout, p.measure.program, s.sets[flight].measure[s.pending], n.x, n.y, n.z);
            });
            break;
        case Pass::settle:
            batch.each(p.gas, [&](unsigned, const auto& job) {
                dispatch(cmd, p.settle.layout, p.settle.program, p.regions[job.slot].sets[flight].settle, 1, 1);
            });
            break;
        case Pass::follow:
            batch.each(p.gas, [&](unsigned, const auto& job) {
                dispatch(cmd, p.follow.layout, p.follow.program, p.regions[job.slot].sets[flight].follow, 1, 1);
                publish(cmd); // More than one fire may target the same lamp.
            });
            continue;
        }
        publish(cmd);
    }
    publish(cmd, stage | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    pending.encoded(plan, p.gas, [&](unsigned slot) -> unsigned& { return p.regions[slot].now; });
}

void VolumePass::shine(VkCommandBuffer cmd) const {
    const auto& p = *state;
    const unsigned flight = p.activeFlight;
    if (p.shares) {
        // The simulation may already have read these uniforms. Insert the
        // sky's current ambient estimate between simulation and lighting.
        vkCmdPipelineBarrier(cmd, stage, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 0,
                             nullptr);
        for (const auto& job : p.gas.jobs) {
            if (!job.visible)
                continue;
            const VkBufferCopy region{
                64, VkDeviceSize(job.slot) * p.stride + offsetof(detail::VolumeView, ambient), 12};
            vkCmdCopyBuffer(cmd, p.shares->buffer, p.constants[flight].buffer, 1, &region);
        }
        VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        ready.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             stage | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                 VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
                             0, 1, &ready, 0, nullptr, 0, nullptr);
    }
    // Order shared light-volume writes after any prior flight's fragment reads.
    VkMemoryBarrier prior{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    prior.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    prior.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, stage | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, stage, 0, 1, &prior, 0, nullptr,
                         0, nullptr);
    p.schedule.lighting().each(p.gas, [&](unsigned, const auto& job) {
        const auto n = p.schedule.lighting().groups(job);
        dispatch(cmd, p.illuminate.layout, p.illuminate.program, p.regions[job.slot].sets[flight].illuminate,
                 n.x, n.y, n.z);
    });
    publish(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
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
        use(p.layer, p.regions[group.plumes[group.first].slot].sets[flight].layer);
        for (const auto& rect : rects)
            fill(rect);
        vkCmdEndRenderPass(cmd);
    };
    const auto march = [&](const passes::volume::Group& group) {
        beginPass(cmd, p.marchPass, layer.smoke, p.scaled, {0, 0, 0, 1}, true, -1);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.march.program);
        group.march([&](unsigned, const auto& job, const auto& rect) {
            use(p.march, p.regions[job.slot].sets[flight].march);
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
        use(p.join, p.regions[group.plumes[group.speaker].slot].sets[flight].join);
        for (const auto& rect : group.here)
            fill(rect);
        const VkRect2D full{{0, 0}, p.size};
        vkCmdSetScissor(cmd, 0, 1, &full);
        group.sparks([&](unsigned, unsigned slot, unsigned count) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.streak.program);
            use(p.streak, p.regions[slot].sets[flight].streak);
            vkCmdDraw(cmd, 6, count, 0, 0);
        });
        vkCmdEndRenderPass(cmd);
    };
    p.composition.record(begin, end, p.attachments(), depth, march, copy, join);
}

void VolumePass::submitted(uint64_t serial) noexcept {
    auto& p = *state;
    p.colour = p.sceneDepth = nullptr;
    if (!p.gas.jobs.empty())
        p.serial = serial ? serial : p.context.submittedSerial();
    for (const auto& job : p.gas.jobs) {
        auto& s = p.regions[job.slot];
        s.fresh = false;
        if (s.copy)
            s.painted = s.painting;
    }
}
} // namespace engine::gpu::vk
