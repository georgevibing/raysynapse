// SPDX-License-Identifier: MIT
#include "ray-transport.hpp"
#include "ray-scene.hpp"
#include "../passes/rays.hpp"

namespace raysynapse::gpu::vk {
#if RAYSYNAPSE_VULKAN_RAY_QUERY
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto acceleration = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
using Record = std::array<uint32_t, 2>;

// queries.slang reads four float4 records per vertex. A packed float3 normal
// at byte 12 cannot be represented directly by std430's vec3 alignment.
static_assert(sizeof(render::Vertex) == 64 && offsetof(render::Vertex, position) == 0 &&
              offsetof(render::Vertex, normal) == 12);

struct Table {
    std::array<VkDescriptorSetLayoutBinding, 5> bindings{{
        {0, acceleration, 1, fragment, nullptr},
        {1, storage, 1, fragment, nullptr},
        {2, storage, 1, fragment, nullptr},
        {3, storage, 1, fragment, nullptr},
        {4, texture, 0, fragment, nullptr},
    }};
    explicit Table(const Geometry& g) { bindings.back().descriptorCount = 3u * uint32_t(g.maps.size()); }
    VkDescriptorSetLayoutCreateInfo info() const {
        return {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, uint32_t(bindings.size()),
                bindings.data()};
    }
};

const char* obstacle(const Context& ctx, const Geometry& g, const Quality& quality) {
    if (!ctx.rayQueries)
        return "Vulkan 1.2 with KHR acceleration structures and ray queries is unavailable";
    if (!ctx.rays.indexed)
        return "The adapter cannot index Vulkan material textures from a ray hit";
    const auto& limits = ctx.properties.limits;
    if (g.draws.empty() || g.maps.empty())
        return "Ray transport requires a populated triangle scene";
    if (g.draws.size() >= (1u << 24) || g.draws.size() > ctx.rays.limits.maxInstanceCount)
        return "Too many draws for Vulkan ray instances";
    for (const auto& draw : g.draws)
        if (!draw.indexCount || draw.indexCount % 3 ||
            draw.indexCount / 3 > ctx.rays.limits.maxPrimitiveCount)
            return "A ray transport draw exceeds the triangle limit or has incomplete triangles";
    if (g.vertices.size > limits.maxStorageBufferRange || g.indices.size > limits.maxStorageBufferRange ||
        g.draws.size() > limits.maxStorageBufferRange / sizeof(Record))
        return "Vulkan ray hits exceed maxStorageBufferRange";

    // Include all descriptors visible to the fragment stage, even when a
    // particular shader strips their reads. Sets 0 and 1 belong to the stock
    // camera. Set 2 holds the hierarchy, three buffers and every material.
    const uint64_t images =
        3u + unsigned(quality.photometric) + unsigned(quality.atmosphere != nullptr) + 3ull * g.maps.size();
    const uint32_t buffers = 4u + unsigned(quality.photometric);
    if (limits.maxBoundDescriptorSets < 3 || images > limits.maxPerStageDescriptorSampledImages ||
        images > limits.maxDescriptorSetSampledImages ||
        buffers > limits.maxPerStageDescriptorStorageBuffers ||
        buffers > limits.maxDescriptorSetStorageBuffers ||
        buffers + 2 > limits.maxFragmentCombinedOutputResources ||
        images + buffers + 5 > limits.maxPerStageResources)
        return "Vulkan ray hits exceed the fragment resource or descriptor limits";
    const Table table(g);
    const auto info = table.info();
    VkDescriptorSetLayoutSupport supported{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT};
    vkGetDescriptorSetLayoutSupport(ctx.device, &info, &supported);
    if (!supported.supported)
        return "The Vulkan ray material table exceeds the descriptor set capacity";
    return nullptr;
}
} // namespace

struct RayTransport::State {
    RayScene scene;
    SetLayout bindings;
    Buffer offsets;
    Pool pool;
    VkDescriptorSet set{};
    bool changes{};
    std::vector<VkCopyDescriptorSet> copies;

    State(Context& ctx, const Geometry& g, const Quality& quality)
        : scene(ctx), changes(quality.materialMaps) {
        scene.reserveHits(g);
        const auto device = ctx.device;
        const Table table(g);
        const auto info = table.info();
        bindings =
            SetLayout::make(device, "Create Vulkan ray hit bindings", vkCreateDescriptorSetLayout, &info);
        pool = descriptorPool(
            device, 1, {{acceleration, 1}, {storage, 3}, {texture, table.bindings.back().descriptorCount}});
        set = allocate(device, pool, bindings);
        scene.bind(set, 0);
        std::vector<Record> records;
        records.reserve(g.draws.size());
        for (const auto& draw : g.draws)
            records.push_back({draw.firstIndex, 3u * draw.material});
        offsets = Buffer(ctx, records.size() * sizeof(Record), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        offsets.write(records.data(), records.size() * sizeof(Record));
        bindBuffer(device, set, 1, storage, g.vertices);
        bindBuffer(device, set, 2, storage, g.indices);
        bindBuffer(device, set, 3, storage, offsets);
        maps(g);
    }

    void maps(const Geometry& g) {
        // The three consecutive sampled-image bindings of each raster
        // material form one contiguous triple in the shader's runtime array.
        // Copying them preserves replaced maps and the original sRGB views.
        const auto& materials = g.current();
        copies.resize(materials.size());
        for (size_t i = 0; i < materials.size(); ++i)
            copies[i] = {VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET,
                         nullptr,
                         materials[i],
                         0,
                         0,
                         set,
                         4,
                         3u * uint32_t(i),
                         3};
        vkUpdateDescriptorSets(bindings.device, 0, nullptr, uint32_t(copies.size()), copies.data());
        if (!changes)
            std::vector<VkCopyDescriptorSet>().swap(copies);
    }
};

std::unique_ptr<RayTransport> RayTransport::create(Context& ctx, const Geometry& g, const Quality& quality) {
    if (quality.tracing == Tracing::raster)
        return {};
    if (!passes::rays::transport(quality.tracing, obstacle(ctx, g, quality)))
        return {};
    try {
        return std::unique_ptr<RayTransport>(new RayTransport(ctx, g, quality));
    } catch (const OutOfMemory&) {
        if (passes::rays::select(quality.tracing, false) == passes::rays::Route::refused)
            throw;
        return {};
    }
}
RayTransport::RayTransport(Context& ctx, const Geometry& g, const Quality& quality)
    : state(std::make_unique<State>(ctx, g, quality)) {}
VkDescriptorSetLayout RayTransport::layout() const {
    return state->bindings;
}
void RayTransport::prepare(const Geometry& g, std::span<const render::Instance> instances,
                           std::span<const uint8_t> masks) {
    state->scene.prepareHits(instances, masks);
    if (state->changes)
        state->maps(g);
}
void RayTransport::encode(VkCommandBuffer cmd) const {
    state->scene.encode(cmd);
}
void RayTransport::bind(VkCommandBuffer cmd, VkPipelineLayout layout) const {
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 2, 1, &state->set, 0, nullptr);
}
void RayTransport::submitted() noexcept {
    state->scene.submitted();
}
#else
struct RayTransport::State {};
std::unique_ptr<RayTransport> RayTransport::create(Context&, const Geometry&, const Quality& quality) {
    (void)passes::rays::transport(quality.tracing, "Vulkan headers lack KHR ray queries");
    return {};
}
VkDescriptorSetLayout RayTransport::layout() const {
    return {};
}
void RayTransport::prepare(const Geometry&, std::span<const render::Instance>, std::span<const uint8_t>) {}
void RayTransport::encode(VkCommandBuffer) const {}
void RayTransport::bind(VkCommandBuffer, VkPipelineLayout) const {}
void RayTransport::submitted() noexcept {}
#endif
RayTransport::~RayTransport() = default;
} // namespace raysynapse::gpu::vk
