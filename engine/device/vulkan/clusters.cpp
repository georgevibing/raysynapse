// SPDX-License-Identifier: MIT
#include "clusters.hpp"
#include "terrain.hpp"
#include <algorithm>

namespace engine::gpu::vk {
namespace {
std::uint64_t most(const Context& ctx) { return ctx.properties.limits.maxStorageBufferRange; }
} // namespace

const char* ClusterPass::obstacle(const Context& ctx, const Quality& quality, const render::Scene& scene,
                                  const std::filesystem::path& directory) {
    if (const auto* reason = detail::geometryObstacle(quality, scene, directory))
        return reason;
    const auto& limits = ctx.properties.limits;
    if (limits.maxBoundDescriptorSets < 4 || limits.maxUniformBufferRange < sizeof(clusters::Constants) ||
        limits.maxPerStageDescriptorStorageBuffers < 8 || limits.maxDescriptorSetStorageBuffers < 8 ||
        limits.maxComputeWorkGroupCount[0] < 32768 || limits.maxComputeWorkGroupInvocations < 128 ||
        limits.maxComputeWorkGroupSize[0] < 128 || most(ctx) < 12ull * clusters::Room::LEAST)
        return "This Vulkan device does not meet the cluster buffer or dispatch limits";
    return nullptr;
}
ClusterPass::ClusterPass(const Context& ctx, EffectContext& shared, const Config& cfg, const Quality& quality)
    : context(ctx), effects(shared), directory(cfg.shaderDirectory),
      store(std::min(uint64_t(quality.virtualGeometry) << 20, most(ctx)), clusters::ENTRIES) {
    open({.bytes = most(ctx), .paced = true}, 1 + unsigned(maxTargets));
    constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    constexpr auto vs = VK_SHADER_STAGE_VERTEX_BIT;
    layout = descriptorLayout(ctx.device, {{0, storage, vs}, {1, storage, vs}, {2, storage, vs}});
    descriptors = descriptorPool(ctx.device, unsigned(corners.size()), {{storage, unsigned(3 * corners.size())}});
    for (auto& each : corners)
        each.set = allocate(ctx.device, descriptors, layout);
}
bool ClusterPass::create() {
    return ready() || (!programs.next() && programs.reserve<OutOfMemory>([&] { add(effects, false); }));
}
void ClusterPass::edited(DepthPyramid& farthest) {
    programs.retry();
    retry(farthest);
}
void ClusterPass::lend(DrawSources& sources) {
    sources.collected = indices.buffer().buffer;
    sources.gathered = args.buffer().buffer;
    auto& mine = corners[effects.flight()];
    const std::array reads{effects.source(drawn.buffer()), effects.source(pool.pages.buffer()), effects.source(pool.tree.buffer())};
    if (std::exchange(mine.reads, reads) != reads)
        for (unsigned i = 0; i < reads.size(); ++i)
            bindBuffer(context.device, mine.set, i, {reads[i].buffer, reads[i].offset, reads[i].bytes});
    sources.corners = mine.set;
}

struct ClusterDraw::State {
    Graphics profile{};
    VkDescriptorSetLayout frame{};
    std::string stock, host, camera;
    bool page{};
    std::vector<std::string> shaders;
    // Set 2 holds either the host's resources or the lobe maps. The independent
    // and packed shaders share that layout, but not the same pipeline.
    enum Variant { ordinary, independent, packed };
    std::array<Layout, 2> layouts;
    using Variants = std::array<std::array<Program, 4>, 3>;
    std::vector<Variants> programs, biased;

    Program& pipeline(const Context& ctx, const std::filesystem::path& directory, const Geometry& geometry,
                      VkDescriptorSetLayout corners, int id, bool two, bool layer, Variant variant,
                      bool upscale) {
        const auto device = ctx.device;
        auto& cache = upscale ? biased : programs;
        if (cache.empty())
            cache.resize(1 + shaders.size());
        auto& program =
            cache.at(id < 0 ? 0u : unsigned(id) + 1)[variant][unsigned(two) + 2 * unsigned(layer)];
        const bool mapped = !page && variant != ordinary;
        auto& layout = layouts[mapped];
        if (program)
            return program;
        if (!layout) {
            SetLayout empty;
            VkDescriptorSetLayout extra = VK_NULL_HANDLE;
            if (mapped)
                extra = geometry.lobes->layout;
            else if (geometry.terrain)
                extra = geometry.terrain->layout;
            else if (geometry.pictures)
                extra = geometry.pictures->layout;
            else {
                empty = descriptorLayout(device, {});
                extra = empty;
            }
            layout = pipelineLayout(device, {frame, geometry.materials, extra, corners});
        }
        auto g = profile;
        g.layout = layout;
        g.twoSided = two;
        g.clusterLayer = layer;
        if (layer) // The pixel program colours only what comes from clusters. An ordinary mesh stays grey.
            g.cameraParts = (g.cameraParts ? g.cameraParts : unsigned(detail::PART_ALL)) | detail::PART_CLUSTERS;
        const auto stage = page ? "cluster-page" : "cluster-scene";
        std::string vertex = std::string(stage) + "-vs";
        auto pixel = stock;
        std::string prefix;
        if (id >= 0) {
            const auto& name = shaders.at(size_t(id));
            if (detail::movesVertices(directory, name))
                vertex = detail::materialVertexProgram(name, stage);
            auto stem = host;
            if (name == terrainLayersShader && stem.starts_with("occlusion-"))
                stem.erase(0, 10);
            prefix = "material-" + name + "-";
            pixel = camera + prefix + stem;
        }
        // Cluster selection requires shadow pages. The scatter MRT already
        // names its packed pixel program, and the caster uses no map set.
        if (variant != ordinary && !g.scatterSurface)
            pixel =
                page ? "lobes-page-ps" : MaterialPass::lobeCamera(camera, prefix, variant == packed, true);
        // The FSR camera changes texture bias in the fragment program.
        // Keep the vertex pulling and corner layout of the same cluster.
        if (upscale && !pixel.empty())
            pixel = "upscale-camera-" + pixel;
        const auto path = (g.bakedLight ? "baked-" : "") + vertex + ".spv";
        const auto vertexShader = shader(device, directory / path);
        Module fragment;
        if (!pixel.empty())
            fragment = shader(device, directory / (pixel + ".spv"));
        g.vs = vertexShader;
        g.ps = fragment;
        program = graphics(ctx, g);
        return program;
    }
};

ClusterDraw::ClusterDraw() = default;
ClusterDraw::~ClusterDraw() = default;
void ClusterDraw::configure(Graphics profile, VkDescriptorSetLayout frame, const Quality& quality,
                            std::string stock, std::string host, bool page) {
    if (!quality.virtualGeometry)
        return;
    state = std::make_unique<State>();
    auto& p = *state;
    profile.mesh = false;
    profile.numbered = false;
    profile.vs = profile.ps = VK_NULL_HANDLE;
    p.profile = profile;
    p.frame = frame;
    p.stock = std::move(stock);
    p.host = std::move(host);
    p.page = page;
    p.shaders = quality.shaders;
    if (!profile.depthOnly && !page)
        p.camera = MaterialPass::camera(quality, profile.rayShadows).name({});
}

rhi::Surface<SceneRecorder<>> ClusterDraw::surface(ClusterPass& picks, const Geometry& geometry,
                                                   std::span<const VkDescriptorSet> materials, unsigned material,
                                                   const Selection& selection) {
    const auto& m = geometry.source.materials.at(material);
    const bool lobed = selection.lobes && selection.programs.usesLobes(m);
    const bool mapped = state->profile.scatterSurface || (lobed && selection.programs.lobeLayout);
    const auto variant = mapped && geometry.lobes->packed ? State::packed
                         : lobed                          ? State::independent
                                                          : State::ordinary;
    const VkPipeline program =
        state->pipeline(picks.context, picks.directory, geometry, picks.layout, m.shader, m.doubleSided,
                        selection.layer && !state->profile.depthOnly, variant, selection.upscale);
    return {{program, state->layouts[mapped]},
            {.scene = selection.copy ? selection.copy->set(lobed && m.lobes.transmission > 0,
                                                           detail::seesBehind(selection.seeing, m.shader))
                                     : VK_NULL_HANDLE,
             .maps = materials[material],
             .more = mapped                               ? geometry.lobes->sets.at(material)
                     : m.shader < 0                       ? VK_NULL_HANDLE
                     : geometry.terrain                   ? geometry.terrain->set(material)
                     : geometry.pictures                  ? geometry.pictures->set
                                                          : VK_NULL_HANDLE}};
}
} // namespace engine::gpu::vk
