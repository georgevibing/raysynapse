// SPDX-License-Identifier: MIT
#include "ray-scene.hpp"
#include "ray-device.hpp"
#include "../passes/ray-trees.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <tuple>

namespace raysynapse::gpu::vk {
#if RAYSYNAPSE_VULKAN_RAY_QUERY
namespace {
constexpr auto buildStage = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
constexpr auto readTree = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
constexpr auto writeTree = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
constexpr auto addressable = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
constexpr auto treeUsage = addressable | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR;
constexpr auto scratchUsage = addressable | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
constexpr auto inputUsage =
    addressable | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
constexpr auto bottom = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
constexpr auto top = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;

VkDeviceSize aligned(VkDeviceSize value, VkDeviceSize alignment) {
    if (value > UINT64_MAX - (alignment - 1))
        throw OutOfMemory("Vulkan ray-query allocation too large");
    return (value + alignment - 1) & ~(alignment - 1);
}
VkDeviceSize plus(VkDeviceSize a, VkDeviceSize b) {
    if (a > UINT64_MAX - b)
        throw OutOfMemory("Vulkan ray-query allocation too large");
    return a + b;
}

VkDeviceAddress address(const Context& ctx, const Buffer& buffer) {
    const VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr,
                                         buffer.buffer};
    const auto value = ctx.rays.address(ctx.device, &info);
    if (!value)
        throw std::runtime_error("Vulkan ray-query buffer has no device address");
    return value;
}

// Each handle owns a slice of a batch. All bottom levels of that batch
// share the allocation without sharing ranges or overlapping scratch.
struct Tree {
    const Context* context{};
    std::shared_ptr<Buffer> allocation;
    VkAccelerationStructureKHR handle{};
    VkDeviceAddress location{};
    VkDeviceSize bytes{}, refit{}, whole{}; // Sizes of the structure and of the scratch for a refit and for a full build.
    uint32_t highest{};                     // maxVertex, which must not change between a build and its refits.
    bool ready{};

    Tree() = default;
    Tree(Tree&& other) noexcept { swap(other); }
    Tree& operator=(Tree&& other) noexcept {
        Tree taken(std::move(other));
        swap(taken);
        return *this;
    }
    ~Tree() { reset(); }
    void reset() noexcept {
        if (handle)
            context->rays.destroy(context->device, handle, nullptr);
        handle = {};
        allocation.reset();
        location = bytes = refit = whole = 0;
        highest = 0;
        ready = false;
    }
    void swap(Tree& other) noexcept {
        std::swap(context, other.context);
        allocation.swap(other.allocation);
        std::swap(handle, other.handle);
        std::swap(location, other.location);
        std::swap(bytes, other.bytes);
        std::swap(refit, other.refit);
        std::swap(whole, other.whole);
        std::swap(highest, other.highest);
        std::swap(ready, other.ready);
    }

    void create(Context& ctx, VkAccelerationStructureTypeKHR type, const std::shared_ptr<Buffer>& storage,
                VkDeviceSize offset, VkDeviceSize size) {
        VkAccelerationStructureCreateInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        info.buffer = storage->buffer;
        info.offset = offset;
        info.size = size;
        info.type = type;
        VkAccelerationStructureKHR result{};
        check(ctx.rays.create(ctx.device, &info, nullptr, &result), "Create Vulkan ray-query tree");
        reset();
        context = &ctx;
        allocation = storage;
        handle = result;
        bytes = size;
        if (type == bottom) {
            const VkAccelerationStructureDeviceAddressInfoKHR query{
                VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, nullptr, handle};
            location = ctx.rays.treeAddress(ctx.device, &query);
            if (!location)
                throw std::runtime_error("Vulkan ray-query tree has no device address");
        }
    }
};

struct Build {
    Tree* tree{};
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    VkAccelerationStructureBuildRangeInfoKHR range{};
    VkBuildAccelerationStructureFlagsKHR flags{};
    VkDeviceSize bytes{}, offset{}, scratch{}, refit{};
    bool update{};

    VkAccelerationStructureBuildGeometryInfoKHR info() const {
        VkAccelerationStructureBuildGeometryInfoKHR build{
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        build.type = geometry.geometryType == VK_GEOMETRY_TYPE_INSTANCES_KHR ? top : bottom;
        build.flags = flags;
        build.mode = update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR
                            : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        build.geometryCount = 1;
        build.pGeometries = &geometry;
        return build;
    }

    void measure(const Context& ctx) {
        const auto build = info();
        VkAccelerationStructureBuildSizesInfoKHR size{
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        ctx.rays.sizes(ctx.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build,
                       &range.primitiveCount, &size);
        if (!size.accelerationStructureSize)
            throw OutOfMemory("Vulkan cannot allocate a ray-query tree of this size");
        bytes = aligned(size.accelerationStructureSize, 256);
        scratch = size.buildScratchSize;
        refit = size.updateScratchSize;
    }
};

void order(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags before, VkPipelineStageFlags dst,
           VkAccessFlags after) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = before;
    memory.dstAccessMask = after;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &memory, 0, nullptr, 0, nullptr);
}
} // namespace

struct RayScene::State {
    explicit State(Context& ctx) : context(ctx) {
        if (!ctx.rayQueries)
            return;
        VkPhysicalDeviceMaintenance3Properties memory{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
        VkPhysicalDeviceProperties2 details{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &memory};
        vkGetPhysicalDeviceProperties2(ctx.physical, &details);
        allocationLimit = memory.maxMemoryAllocationSize;
        VkPhysicalDeviceMemoryProperties heaps{};
        vkGetPhysicalDeviceMemoryProperties(ctx.physical, &heaps);
        for (uint32_t i = 0; i < heaps.memoryHeapCount; ++i)
            if (heaps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                card = (std::max)(card, heaps.memoryHeaps[i].size);
    }
    Context& context;
    using Trees = passes::rays::Trees<Tree>;
    Trees trees{false}; // For shadows. Animated meshes are only refit, without the rebuild of one per frame. They use PREFER_FAST_BUILD.
    std::array<std::vector<unsigned>, 2> share; // Meshes to build in this frame: static and animated.
    // Full transport reserves one BLAS for each index range at creation.
    using Key = std::tuple<uint32_t, uint32_t, bool>;
    std::map<Key, Tree> reserved;
    std::vector<std::weak_ptr<Buffer>> batches; // Allocations of all BLAS.
    Tree scene;
    Buffer scratch, instances;
    using Object = VkAccelerationStructureInstanceKHR;
    std::vector<Object> visible, previous;
    std::vector<Cut> cuts;
    std::vector<Tree*> owners;
    std::vector<Build> builds, shapes;
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> commands;
    std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> ranges;
    passes::rays::Builds plan;
    bool trace{}, full{}, encoded{};
    VkDeviceSize allocationLimit{}, card{}; // `card`: size of the largest device-local heap.

    [[nodiscard]] VkDeviceSize resident() const noexcept {
        VkDeviceSize sum = 0;
        for (const auto& batch : batches)
            if (const auto memory = batch.lock())
                sum += memory->size;
        return sum;
    }

    // Free video memory if the driver reports it. Otherwise the heap size and the share that these structures hold.
    [[nodiscard]] passes::rays::Card memory() const {
        return {.free = context.headroom(), .all = card, .held = plus(plus(resident(), scene.bytes), plus(instances.size, scratch.size)),
                .spare = context.optionalRoom().value_or(UINT64_MAX)};
    }
    // Counts old and new allocations together, because both exist while an instance, scratch or scene buffer grows. With
    // a reported budget, the BLAS for shadows were checked before. Full transport checks once at creation and may use
    // half of the heap.
    void require(VkDeviceSize bytes) const {
        auto now = memory();
        const bool asked = reserved.empty() && now.free;
        now.free.reset();
        if (bytes > allocationLimit || (!asked && !now.room(bytes)))
            throw OutOfMemory("Vulkan ray-query storage exceeds device budget");
    }

    // Call with an idle queue, as on an edit or for a view that requests rays. Retired allocations are then unused, and
    // builds that submitted() has not confirmed were never executed.
    void settle() {
        trees.lost();
        (void)trees.dropped();
        std::erase_if(batches, [](const auto& batch) { return batch.expired(); });
    }

    void begin() {
        settle();
        commands.clear();
        ranges.clear();
        builds.clear();
        visible.clear();
        cuts.clear();
        owners.clear();
        plan = {};
        trace = encoded = false;
        if (!scene.ready)
            scene.reset();
    }

    // Discards the work of this view after a failed allocation. Earlier BLAS are kept, so that ray queries can resume
    // without a full rebuild.
    void refuse() {
        scene.ready = false; // The TLAS may reference a BLAS of this view.
        begin();
    }

    struct Source {
        VkDeviceAddress vertices, indices;
        uint32_t highest; // Largest vertex index.
    };
    Build mesh(Tree& tree, VkDeviceAddress vertices, VkDeviceAddress indices, uint32_t maximum,
               const render::Draw& draw, bool animated, bool opaque = true) const {
        Build job;
        job.tree = &tree;
        job.geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        if (opaque)
            job.geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        auto& shape = job.geometry.geometry.triangles;
        shape = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
        shape.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        shape.vertexData.deviceAddress = vertices + offsetof(render::Vertex, position);
        shape.vertexStride = sizeof(render::Vertex);
        shape.maxVertex = maximum;
        shape.indexType = VK_INDEX_TYPE_UINT32;
        shape.indexData.deviceAddress = indices + VkDeviceSize(draw.firstIndex) * sizeof(uint32_t);
        job.range.primitiveCount = draw.indexCount / 3;
        job.flags = animated ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR |
                                   VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR
                             : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        return job;
    }
    // A full build. An animated mesh gets memory for all of its triangles, so that another version fits without a
    // reallocation.
    Build fresh(Trees::Mesh& mesh, const Source& from) const {
        auto job = shape(mesh, from);
        job.measure(context);
        if (mesh.size != mesh.count) {
            auto most = this->mesh(mesh.memory, from.vertices, from.indices, from.highest,
                                   {.firstIndex = mesh.first, .indexCount = mesh.count}, mesh.body);
            most.measure(context);
            job.bytes = (std::max)(job.bytes, most.bytes);
        }
        return job;
    }
    Build shape(Trees::Mesh& mesh, const Source& from) const {
        return this->mesh(mesh.memory, from.vertices, from.indices, from.highest,
                          {.firstIndex = mesh.from, .indexCount = mesh.size}, mesh.body);
    }

    void objects() {
        for (size_t i = 0; i < visible.size(); ++i)
            visible[i].accelerationStructureReference = owners[i]->location;
        const auto reader = full ? passes::rays::Reader::fragment : passes::rays::Reader::compute;
        const bool changed = passes::rays::rebuild(!scene.ready || !builds.empty(), visible, previous);
        plan = passes::rays::Builds(builds.size(), changed, reader);
        if (!plan.rebuildsScene())
            return;
        scene.ready = false;
        const VkDeviceSize size = visible.size() * sizeof(Object);
        if (instances.size < size + 15) {
            require(size + 15);
            instances = Buffer(context, size + 15, inputUsage);
        }
        const auto start = address(context, instances);
        const auto base = passes::rays::bind(start, instances.size, size, 16);
        instances.write(visible.data(), size_t(size), size_t(base - start));
        auto& job = builds.emplace_back();
        job.tree = &scene;
        job.geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        auto& data = job.geometry.geometry.instances;
        data = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
        data.data.deviceAddress = base;
        job.range.primitiveCount = uint32_t(visible.size());
        job.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
        job.measure(context);
        if (scene.bytes < job.bytes) {
            require(job.bytes);
            auto storage = std::make_shared<Buffer>(context, job.bytes, treeUsage, Buffer::Placement::local);
            scene.create(context, top, storage, 0, job.bytes);
        }
    }

    void schedule() {
        if (builds.empty())
            return;
        // One concurrent batch of independent meshes. The TLAS can reuse
        // their scratch after an acceleration-structure build barrier.
        const VkDeviceSize alignment = context.rays.limits.minAccelerationStructureScratchOffsetAlignment;
        passes::rays::Scratch layout(alignment);
        for (auto& job : builds) {
            const auto peak = full ? (std::max)(job.scratch, job.refit) : job.scratch;
            const auto offset = layout.place(peak, job.tree == &scene);
            if (!offset)
                throw OutOfMemory("Vulkan ray-query scratch too large");
            job.offset = *offset;
        }
        const auto needed = plus((std::max)(layout.peak(), std::uint64_t(1)), alignment - 1);
        if (scratch.size < needed) {
            require(needed);
            scratch = Buffer(context, needed, scratchUsage, Buffer::Placement::local);
        }
        const auto base = passes::rays::bind(address(context, scratch), scratch.size,
                                             (std::max)(layout.peak(), std::uint64_t(1)), alignment);
        commands.reserve(builds.size());
        ranges.reserve(builds.size());
        for (const auto& job : builds) {
            auto& command = commands.emplace_back(job.info());
            command.dstAccelerationStructure = job.tree->handle;
            if (job.update)
                command.srcAccelerationStructure = job.tree->handle;
            command.scratchData.deviceAddress = base + job.offset;
            ranges.push_back(&job.range);
        }
    }

    void allocateMeshes(VkDeviceSize bytes) {
        require(bytes);
        auto storage = std::make_shared<Buffer>(context, bytes, treeUsage, Buffer::Placement::local);
        batches.push_back(storage);
        for (auto& job : builds) {
            job.tree->create(context, bottom, storage, job.offset, job.bytes);
            job.tree->refit = job.refit;
            job.tree->whole = job.scratch;
            job.tree->highest = job.geometry.geometry.triangles.maxVertex;
        }
    }
};

RayScene::RayScene(Context& ctx) : state(std::make_unique<State>(ctx)) {}
RayScene::~RayScene() = default;

RayScene::Look RayScene::prepare(const Geometry& geometry, std::span<const render::Instance> instances,
                                 const RayInputs& inputs, std::span<const uint8_t> solidHosts,
                                 const Effects& effects, unsigned packed, std::string_view cutoutObstacle) try {
    const auto& [casters, levels, choices] = inputs;
    auto& p = *state;
    auto& ctx = p.context;
    p.begin();
    if (!ctx.rayQueries)
        return {.empty = true};
    const auto& scene = geometry.source;
    if (casters.size() != scene.draws.size() || instances.size() != scene.draws.size() ||
        (!choices.empty() && choices.size() != scene.draws.size()))
        throw std::invalid_argument("Vulkan ray casters and instances must follow the scene draws");
    if (scene.vertices.empty() || scene.indices.empty())
        return {.empty = true};
    const State::Source from{address(ctx, geometry.vertices), address(ctx, geometry.indices), uint32_t(scene.vertices.size() - 1)};
    Look result{};
    p.trees.begin(scene);
    const auto kind = [&](unsigned id, const render::Material& material, const render::Instance& instance) {
        const auto mesh = choices.empty() ? clusters::NONE : choices[id].mesh;
        const auto chosen = passes::rays::caster(
            material, instance,
            {.lobes = geometry.lobes && !effects.disableLobes,
             .solid = material.shader >= 0 && size_t(material.shader) < solidHosts.size() &&
                      solidHosts[size_t(material.shader)],
             .streamed = mesh != clusters::NONE && !scene.clusters.meshes.at(mesh)->away.empty()});
        if (chosen.holder != passes::rays::Holder::rays)
            return chosen;
        constexpr passes::rays::Caster maps{.holder = passes::rays::Holder::maps};
        if (id > 0xffffffu || scene.draws[id].indexCount / 3 > ctx.rays.limits.maxPrimitiveCount ||
            p.visible.size() >= ctx.rays.limits.maxInstanceCount)
            return maps;
        if (chosen.cut && !cutoutObstacle.empty()) {
            result.limit = cutoutObstacle;
            return maps;
        }
        return chosen;
    };
    const auto measure = [&](State::Trees::Mesh& mesh) {
        auto job = p.shape(mesh, from);
        job.measure(ctx);
        mesh.memory.refit = job.refit;
        mesh.memory.whole = job.scratch;
        return job.bytes <= mesh.memory.bytes;
    };
    const auto found = p.trees.find(scene, instances, casters, levels, kind, measure,
        [&](unsigned id, const State::Trees::Mesh& mesh, passes::rays::Caster chosen, const render::Instance& instance) {
            auto& object = p.visible.emplace_back();
            object = {};
            passes::rays::transform(object.transform.matrix, instance.world);
            object.instanceCustomIndex = id & 0x00ffffffu;
            object.mask = 1;
            // A shared mesh may be opaque in one instance and masked in another.
            object.flags = chosen.cut ? VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR
                                      : VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
            if (chosen.mirrored)
                object.flags |= VK_GEOMETRY_INSTANCE_TRIANGLE_FRONT_COUNTERCLOCKWISE_BIT_KHR;
            if (chosen.cut) {
                p.cuts.resize(p.visible.size());
                p.cuts.back() = {mesh.from, scene.draws[id].material, instance.surface.w / instance.base.a, id >= packed};
            }
        });
    (void)p.trees.dropped();
    result.mapped = found.mapped;
    if (found.missing && !p.memory().room(passes::rays::coming(found.missing, found.whole))) {
        result.full = true; // Existing BLAS are kept.
        return result;
    }
    if (p.visible.empty()) {
        result.empty = true;
        return result;
    }
    p.share[0].clear();
    p.share[1].clear();
    const bool complete = p.trees.share(scene, p.share[0], p.share[1]);
    VkDeviceSize bytes = 0;
    for (const auto& some : p.share)
        for (const auto i : some) {
            auto& job = p.builds.emplace_back(p.fresh(p.trees.build(i), from)); // Undone by refuse() if an allocation fails.
            job.offset = bytes;
            bytes = plus(bytes, job.bytes);
        }
    if (bytes)
        p.allocateMeshes(bytes);
    if (complete) {
        if (p.trees.late())
            p.trees.pose([&](State::Trees::Mesh& mesh, bool follows) {
                auto same = from;
                same.highest = follows ? mesh.memory.highest : from.highest;
                mesh.memory.highest = same.highest;
                auto& job = p.builds.emplace_back(p.shape(mesh, same));
                job.update = follows;
                job.scratch = follows ? mesh.memory.refit : mesh.memory.whole;
            });
        for (const auto i : p.trees.objects())
            p.owners.push_back(&p.trees.at(i).memory);
        p.objects();
        result.ready = p.trace = true;
        result.cuts = p.cuts;
    } else {
        p.scene.ready = false; // The TLAS may reference a BLAS that this frame rebuilds in place.
        p.plan = passes::rays::Builds(p.builds.size(), false, passes::rays::Reader::none);
    }
    p.schedule();
    return result;
} catch (const OutOfMemory&) {
    state->refuse();
    return {.full = true};
}

void RayScene::reserveHits(const Geometry& geometry) {
    auto& p = *state;
    const auto& scene = geometry.source;
    if (!p.reserved.empty() || geometry.draws.empty())
        throw std::logic_error("Reserve Vulkan ray transport once for a populated scene");
    const auto vertices = address(p.context, geometry.vertices);
    const auto indices = address(p.context, geometry.indices);
    const auto maximum = uint32_t(scene.vertices.size() - 1);
    VkDeviceSize bytes = 0;
    p.owners.reserve(geometry.draws.size());
    for (size_t id = 0; id < geometry.draws.size(); ++id) {
        const auto& draw = geometry.draws[id];
        const bool animated = id >= scene.deform.firstDraw;
        const State::Key key{draw.firstIndex, draw.indexCount, animated};
        const auto [it, inserted] = p.reserved.try_emplace(key);
        if (inserted) {
            auto job = p.mesh(it->second, vertices, indices, maximum, draw, animated, false);
            job.measure(p.context);
            job.offset = bytes;
            bytes = plus(bytes, job.bytes);
            p.builds.push_back(job);
        }
        p.owners.push_back(&it->second);
    }
    p.allocateMeshes(bytes);
    p.shapes = p.builds;
    p.full = true;
    // Size both the TLAS and the build/update scratch before the caller
    // commits to this profile. Nothing is submitted until a view draws.
    p.visible.resize(p.owners.size());
    p.objects();
    p.schedule();
    p.trace = true;
}

void RayScene::prepareHits(std::span<const render::Instance> instances, std::span<const uint8_t> masks) {
    auto& p = *state;
    if (instances.size() != p.owners.size() || masks.size() != p.owners.size())
        throw std::invalid_argument("Vulkan ray masks and instances must follow the scene draws");
    p.commands.clear();
    p.ranges.clear();
    p.builds.clear();
    p.encoded = false;
    for (auto job : p.shapes) {
        if (job.tree->ready) {
            job.update = true;
            job.scratch = job.refit;
        }
        p.builds.push_back(job);
    }
    p.visible.resize(p.owners.size());
    for (size_t i = 0; i < p.visible.size(); ++i) {
        auto& object = p.visible[i];
        const auto& world = instances[i].world;
        const bool placed = masks[i] && passes::rays::traceable(glm::determinant(glm::mat3(world)));
        object = {};
        passes::rays::transform(object.transform.matrix, placed ? world : glm::mat4(1));
        object.instanceCustomIndex = uint32_t(i) & 0x00ffffffu;
        object.mask = placed ? masks[i] : uint8_t(0);
        object.flags = VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
    }
    p.objects();
    p.schedule();
}

void RayScene::bind(VkDescriptorSet set, unsigned binding) const {
    const auto& p = *state;
    if (!p.trace || !p.scene.handle)
        throw std::logic_error("Bind a Vulkan ray-query scene only after its trees are ready");
    VkWriteDescriptorSetAccelerationStructureKHR tree{
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    tree.accelerationStructureCount = 1;
    tree.pAccelerationStructures = &p.scene.handle;
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &tree};
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    write.descriptorCount = 1;
    vkUpdateDescriptorSets(p.context.device, 1, &write, 0, nullptr);
}

bool RayScene::pending() const noexcept {
    return state->plan.pending();
}

void RayScene::encode(VkCommandBuffer cmd) const {
    auto& p = *state;
    if (!pending())
        return;
    if (p.encoded || p.plan.size() != p.commands.size() || p.ranges.size() != p.commands.size())
        throw std::logic_error("Invalid or already encoded Vulkan ray builds");
    const auto barrier = [&](passes::rays::Dependency edge, passes::rays::Reader consumer) {
        using enum passes::rays::Dependency;
        const auto reader = consumer == passes::rays::Reader::fragment
                                ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        switch (edge) {
        case previousUse:
            order(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT | buildStage | reader,
                  VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT | readTree | writeTree,
                  buildStage | reader, VK_ACCESS_SHADER_READ_BIT | readTree | writeTree);
            break;
        case meshesToScene:
            order(cmd, buildStage, readTree | writeTree, buildStage, readTree | writeTree);
            break;
        case sceneToQueries:
            order(cmd, buildStage, writeTree, reader, readTree);
            break;
        }
    };
    p.plan.record(barrier,
                  [&](uint32_t count) { p.context.rays.build(cmd, count, p.commands.data(), p.ranges.data()); },
                  [&] { p.context.rays.build(cmd, 1, &p.commands.back(), &p.ranges.back()); });
    p.encoded = true;
}

void RayScene::submitted() noexcept {
    auto& p = *state;
    if (!p.encoded)
        return;
    for (const auto& job : p.builds)
        job.tree->ready = true;
    if (p.plan.rebuildsScene())
        p.previous.swap(p.visible);
    if (p.full)
        std::erase_if(p.shapes, [](const auto& job) {
            return !(job.flags & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR);
        });
    p.trees.sent();
    p.encoded = false;
    p.plan = {};
    p.commands.clear();
    p.builds.clear();
}

void RayScene::edited(const render::SceneEdit& change, std::size_t vertices, std::size_t indices, const render::Scene& scene) {
    state->trees.edited(change, vertices, indices, scene);
    state->settle();
}
void RayScene::posed() {
    state->trees.moved();
}
uint64_t RayScene::bytes() const noexcept {
    return state->resident() + state->scene.bytes;
}
uint64_t RayScene::triangles() const noexcept {
    return state->trees.triangles();
}
#else
struct RayScene::State {};
RayScene::RayScene(Context&) {}
RayScene::~RayScene() = default;
RayScene::Look RayScene::prepare(const Geometry&, std::span<const render::Instance>, const RayInputs&,
                                 std::span<const uint8_t>, const Effects&, unsigned, std::string_view) {
    return {.empty = true};
}
void RayScene::bind(VkDescriptorSet, unsigned) const {}
void RayScene::reserveHits(const Geometry&) {}
void RayScene::prepareHits(std::span<const render::Instance>, std::span<const uint8_t>) {}
bool RayScene::pending() const noexcept {
    return false;
}
void RayScene::encode(VkCommandBuffer) const {}
void RayScene::submitted() noexcept {}
void RayScene::edited(const render::SceneEdit&, std::size_t, std::size_t, const render::Scene&) {}
void RayScene::posed() {}
uint64_t RayScene::bytes() const noexcept {
    return 0;
}
uint64_t RayScene::triangles() const noexcept {
    return 0;
}
#endif
} // namespace raysynapse::gpu::vk
