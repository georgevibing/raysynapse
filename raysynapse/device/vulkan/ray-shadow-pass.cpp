// SPDX-License-Identifier: MIT
#include "ray-shadow-pass.hpp"
#include "ray-device.hpp"
#include "../passes/rays.hpp"
#include "../passes/visibility.hpp"
#include <utility>

namespace raysynapse::gpu::vk {
namespace {
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;

static_assert(offsetof(render::Vertex, uv) == 24 && offsetof(render::Vertex, color) == 48);

struct MaskLayout {
    std::array<VkDescriptorSetLayoutBinding, 5> fields{{
        {0, storage, 1, compute, nullptr},
        {1, storage, 1, compute, nullptr},
        {2, storage, 1, compute, nullptr},
        {3, filter, 1, compute, nullptr},
        {4, texture, 0, compute, nullptr},
    }};
    explicit MaskLayout(uint32_t count) { fields.back().descriptorCount = count; }

    VkDescriptorSetLayoutCreateInfo info() const {
        return {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, uint32_t(fields.size()),
                fields.data()};
    }
};

std::string_view cutoutObstacle(const Context& ctx, const Geometry& geometry) {
    if (!ctx.rays.indexed)
        return "Vulkan cutout shadows need non-uniform indexing of runtime texture arrays";
    const auto& limits = ctx.properties.limits;
    if (geometry.vertices.size > limits.maxStorageBufferRange ||
        geometry.indices.size > limits.maxStorageBufferRange ||
        geometry.draws.size() > limits.maxStorageBufferRange / sizeof(RayScene::Cut))
        return "Vulkan cutout shadows exceed maxStorageBufferRange";
    // Count both compute sets. Depth plus one albedo per material, five
    // storage buffers, a uniform block, a sampler and the acceleration structure.
    const auto images = 1ull + geometry.maps.size();
    if (images == 1 || limits.maxBoundDescriptorSets < 2 ||
        images > limits.maxPerStageDescriptorSampledImages || images > limits.maxDescriptorSetSampledImages ||
        limits.maxPerStageDescriptorStorageBuffers < 5 || limits.maxDescriptorSetStorageBuffers < 5 ||
        images + 8 > limits.maxPerStageResources)
        return "Vulkan cutout shadows exceed the compute descriptor limits";
    const MaskLayout table(uint32_t(geometry.maps.size()));
    const auto info = table.info();
    VkDescriptorSetLayoutSupport supported{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT};
    vkGetDescriptorSetLayoutSupport(ctx.device, &info, &supported);
    if (!supported.supported)
        return "Vulkan cutout shadows exceed the material descriptor set capacity";
    return {};
}

// The optional set belongs only to first/edge when a visible caster cuts
// holes. Depth, smoothing and fully opaque scenes keep the smaller layout.
struct Masks {
    SetLayout bindings;
    Layout layout;
    Program first, edge;
    Sampler wrap;
    Buffer rows;
    Pool pool;
    VkDescriptorSet set{};
    std::vector<VkCopyDescriptorSet> copies;

    Masks(Context& ctx, const std::filesystem::path& directory, VkDescriptorSetLayout base, uint32_t count)
        : copies(count) {
        const auto device = ctx.device;
        const MaskLayout table(count);
        const auto info = table.info();
        bindings = SetLayout::make(device, "Create Vulkan ray cutout bindings", vkCreateDescriptorSetLayout, &info);
        layout = pipelineLayout(device, {base, bindings});
        const auto masked = [&](passes::rays::Kernel kernel) {
            const auto name = std::string(passes::rays::program(kernel, 1, true)) + ".spv";
            return computePipeline(ctx, layout, shader(device, directory / name));
        };
        first = masked(passes::rays::Kernel::first);
        edge = masked(passes::rays::Kernel::edge);
        wrap = sampler(device, VK_SAMPLER_ADDRESS_MODE_REPEAT);
        pool = descriptorPool(device, 1, {{storage, 3}, {filter, 1}, {texture, count}});
        set = allocate(device, pool, bindings);
        bindSampler(device, set, 3, wrap);
    }

    void prepare(Context& ctx, const Geometry& geometry, std::span<const RayScene::Cut> cuts) {
        if (rows.size < cuts.size_bytes())
            rows = Buffer(ctx, cuts.size_bytes(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        rows.write(cuts.data(), cuts.size_bytes());
        bindBuffer(ctx.device, set, 0, storage, geometry.vertices);
        bindBuffer(ctx.device, set, 1, storage, geometry.indices);
        bindBuffer(ctx.device, set, 2, storage, rows);
    }

    void bind(std::span<const VkDescriptorSet> materials) {
        // Follow live map replacements and the same monitor views as the camera.
        if (materials.size() != copies.size())
            throw std::logic_error("Vulkan cutout table does not match the scene materials");
        for (uint32_t i = 0; i < copies.size(); ++i)
            copies[i] = {VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, nullptr, materials[i], 0, 0, set, 4, i, 1};
        vkUpdateDescriptorSets(bindings.device, 0, nullptr, uint32_t(copies.size()), copies.data());
    }
};

void publish(VkCommandBuffer cmd, bool final) {
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    if (!final)
        ready.dstAccessMask |= VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         final ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &ready, 0, nullptr, 0, nullptr);
}
} // namespace

struct RayShadowPass::State {
    Context& context;
    RayScene scene;
    std::vector<uint8_t> solidHosts;
    Buffer constants, work;
    SetLayout bindings;
    Layout layout;
    std::array<Program, passes::rays::order.size()> kernels;
    unsigned samples;
    Pool pool;
    VkDescriptorSet set{};
    passes::rays::Shadows batch{};
    std::filesystem::path directory;
    std::unique_ptr<Masks> masks;
    passes::visibility::MemoryWait memory; // Retry delay after a failed allocation of structures, masks or samples.
    std::string_view obstacle;
    bool checked{}, holes{};

    State(Context& ctx, const Config& config, const Quality& quality)
        : context(ctx), scene(ctx), samples(quality.sceneSamples), directory(config.shaderDirectory) {
#if RAYSYNAPSE_VULKAN_RAY_QUERY
        for (const auto& name : quality.shaders)
            solidHosts.push_back(detail::neverDiscards(config.shaderDirectory, name) &&
                                 !detail::movesVertices(config.shaderDirectory, name));
        constexpr auto acceleration = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        const auto device = ctx.device;
        bindings = descriptorLayout(device, {{0, uniform, compute},
                                             {1, texture, compute},
                                             {2, storage, compute},
                                             {3, acceleration, compute},
                                             {4, storage, compute}});
        layout = pipelineLayout(device, {bindings});
        for (auto k : passes::rays::order) {
            const auto name = std::string(passes::rays::program(k, samples)) + ".spv";
            kernels[unsigned(k)] = computePipeline(ctx, layout, shader(device, directory / name));
        }
        pool = descriptorPool(device, 1, {{uniform, 1}, {texture, 1}, {storage, 2}, {acceleration, 1}});
        set = allocate(device, pool, bindings);
        constants = Buffer(ctx, sizeof(detail::RayFrame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        bindBuffer(device, set, 0, uniform, constants);
#else
        (void)config;
        (void)quality;
        throw std::logic_error("Vulkan ray-query headers unavailable");
#endif
    }
};

RayShadowPass::RayShadowPass(Context& ctx, const Config& config, const Quality& q, bool hardware) {
    needs = {.device = hardware, .pages = q.shadowPages != 0,
             .program = !(q.directionalRefinement || q.differentialMotion || q.jointFiltering)};
    if (passes::rays::obstacle(needs).empty())
        state = std::make_unique<State>(ctx, config, q);
}
RayShadowPass::~RayShadowPass() = default;

bool RayShadowPass::ready() const noexcept {
    return state && !state->memory.rests();
}
std::uint64_t RayShadowPass::bytes() const noexcept {
    return state ? state->scene.bytes() : 0;
}

VkDeviceSize RayShadowPass::prepare(const Geometry& geometry, std::span<const render::Instance> instances,
                                    const RayInputs& inputs, const Effects& effects, detail::Constants& frame,
                                    VkExtent2D extent, bool reverse, std::span<const uint32_t> lights,
                                    std::span<const uint32_t> pages, unsigned first,
                                    const std::function<void(VkDeviceSize)>& reserveLight) {
    last = {};
    prepared = false;
    if (!effects.rayShadows.enabled)
        return 0;
    auto view = needs;
    const auto refused = [&] {
        last.reason = passes::rays::obstacle(view);
        return VkDeviceSize(0);
    };
    if (!state)
        return refused();
    const auto shown = detail::raysShown(effects, frame, pages);
    if (view.light = shown.any(); !view.light)
        return refused();
    auto& p = *state;
    if (view.memory = !p.memory.next(); !view.memory)
        return refused();
    const auto [width, height] = extent;
    const auto limit = p.context.properties.limits.maxStorageBufferRange;
    const auto batch = passes::rays::layout(width, height, p.samples, first, limit);
    if (view.binding = batch.has_value(); !view.binding)
        return refused();
    if (lights.size_bytes() > first)
        throw std::logic_error("Vulkan ray shadows overlap the light list");
    if (!p.checked) {
        p.obstacle = cutoutObstacle(p.context, geometry);
        p.checked = true;
    }
    const auto packed = frame.temporal.z >= 0 ? unsigned(frame.temporal.z) : UINT32_MAX;
    const auto casting = p.scene.prepare(geometry, instances, inputs, p.solidHosts, effects, packed, p.obstacle);
    prepared = true;
    if (casting.full)
        p.memory.refuse();
    view.memory = !casting.full, view.caster = !casting.empty, view.built = casting.ready, view.limit = casting.limit;
    if (!casting.ready)
        return refused();
    p.holes = !casting.cuts.empty();
    const auto end = batch->coverage.offset + batch->coverage.size;
    view.memory = p.memory.reserve<OutOfMemory>([&] {
        if (p.holes) {
            if (!p.masks || p.masks->copies.size() != geometry.maps.size())
                p.masks = std::make_unique<Masks>(p.context, p.directory, p.bindings, uint32_t(geometry.maps.size()));
            p.masks->prepare(p.context, geometry, casting.cuts);
        }
        if (batch->scratch > p.work.size)
            p.work = Buffer(p.context, batch->scratch, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Placement::local);
        reserveLight(end);
    });
    if (!view.memory)
        return refused();
    unsigned count{};
    const auto ray = detail::rayView(frame, effects, shown, lights, pages, width, height, reverse, first / 4,
                                     casting.mapped, count);
    const auto selected = passes::rays::shadows(effects.rayShadows.enabled, {}, shown.sun, count);
    if (!selected.drawn)
        return 0;
    p.constants.write(&ray, sizeof(ray));
    p.batch = *batch;
    last = selected;
    return end;
}

void RayShadowPass::bind(const Image& depth, const Buffer& lights, std::span<const VkDescriptorSet> materials) {
    if (!prepared || !last.drawn)
        throw std::logic_error("Vulkan ray shadows are not ready for this view");
    auto& p = *state;
    p.batch.check(unsigned(depth.sampleCount), p.work.size, lights.size);
    if (!depth.view || !lights.buffer || !p.work.buffer || p.work.buffer == lights.buffer)
        throw std::invalid_argument("Invalid Vulkan ray shadow resources");
    const auto d = p.context.device;
    bindTexture(d, p.set, 1, depth.view);
    bindBuffer(d, p.set, 2, storage, p.work);
    p.scene.bind(p.set);
    bindBuffer(d, p.set, 4, storage, lights);
    if (p.holes)
        p.masks->bind(materials);
}

bool RayShadowPass::pending() const noexcept {
    return prepared && (last.drawn || state->scene.pending());
}
void RayShadowPass::build(VkCommandBuffer cmd) const {
    state->scene.encode(cmd);
}

void RayShadowPass::encode(VkCommandBuffer cmd) const {
    const auto& p = *state;
    p.batch.record(p.holes, [&](passes::rays::Step step, rhi::Extent groups) {
        if (step.cutouts) {
            const auto& masks = *p.masks;
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, masks.layout, 1, 1, &masks.set, 0, nullptr);
            dispatch(cmd, masks.layout, step.kernel == passes::rays::Kernel::first ? masks.first : masks.edge,
                     p.set, groups.width, groups.height);
        } else
            dispatch(cmd, p.layout, p.kernels[unsigned(step.kernel)], p.set, groups.width, groups.height);
        publish(cmd, step.final());
    });
}

void RayShadowPass::submitted() noexcept {
    if (!state)
        return;
    if (std::exchange(prepared, false))
        state->scene.submitted();
    last.triangles = state->scene.triangles(), last.bytes = state->scene.bytes(); // The structures are kept while shadow maps are drawn.
}

void RayShadowPass::posed() {
    if (state)
        state->scene.posed();
}

void RayShadowPass::edited(const render::SceneEdit& change, std::size_t vertices, std::size_t indices, const render::Scene& scene) {
    if (state) {
        state->scene.edited(change, vertices, indices, scene);
        state->memory.retry();
        state->checked = false;
    }
    prepared = false;
}
} // namespace raysynapse::gpu::vk
