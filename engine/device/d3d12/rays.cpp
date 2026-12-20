#include "rays.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace engine::gpu::d3d12 {
namespace {
constexpr auto TREE = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
constexpr auto SCRATCH = D3D12_RESOURCE_STATE_COMMON;
constexpr auto UAV = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
constexpr auto LOCAL = D3D12_HEAP_TYPE_DEFAULT;

void orderWrites(List& list, ID3D12Resource* resource) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = resource;
    list.ResourceBarrier(1, &barrier);
}

UINT64 aligned(UINT64 bytes) {
    constexpr UINT64 mask = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT - 1;
    return (bytes + mask) & ~mask;
}

struct Build {
    UINT draw;
    bool animated = false, minimize = false;
    D3D12_RAYTRACING_GEOMETRY_DESC shape{};
    UINT64 resultOffset{}, temporarySize{};
    [[nodiscard]] D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs() const {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS input{};
        input.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        input.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        if (minimize)
            input.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_MINIMIZE_MEMORY |
                          D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        if (animated)
            input.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;
        input.NumDescs = 1;
        input.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        input.pGeometryDescs = &shape;
        return input;
    }
};

D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO
sizes(Context& context, const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs) {
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO result{};
    context.gpu->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &result);
    if (!result.ResultDataMaxSizeInBytes || !result.ScratchDataSizeInBytes)
        throw std::runtime_error("Invalid DXR geometry");
    return result;
}
} // namespace

void Rays::create(Context& context, const Geometry& geometry, std::span<const RayPolicy> policy) {
    UINT64 unused = 0;
    (void)tryCreate(context, geometry, policy, UINT64_MAX, unused);
}

bool Rays::tryCreate(Context& context, const Geometry& geometry, std::span<const RayPolicy> policy,
                     UINT64 limit, UINT64& peak) {
    if (!context.raytracing)
        throw std::invalid_argument("DXR 1.1 unavailable");
    if (meshes || !refits.empty())
        throw std::logic_error("Create a new DXR hierarchy when changing the scene");
    if (geometry.draws.size() >= (1U << 24U) || policy.size() != geometry.draws.size())
        throw std::invalid_argument("Invalid DXR draw count or policy size");
    using render::Vertex;
    if (!geometry.vertices || !geometry.indices || !geometry.vbv.BufferLocation ||
        !geometry.ibv.BufferLocation || geometry.vbv.StrideInBytes != sizeof(Vertex) ||
        geometry.vbv.SizeInBytes % sizeof(Vertex) || geometry.ibv.Format != DXGI_FORMAT_R32_UINT ||
        geometry.ibv.SizeInBytes % sizeof(uint32_t))
        throw std::invalid_argument("Invalid DXR geometry buffers");
    const auto vertexCount = static_cast<UINT>(geometry.vbv.SizeInBytes / sizeof(Vertex));
    const auto indexCount = geometry.ibv.SizeInBytes / sizeof(uint32_t);
    std::vector<Build> builds;
    builds.reserve(geometry.draws.size());
    UINT64 storageBytes = 0, scratchBytes = 0, largest = 0, refitBytes = 0;
    for (UINT index = 0; index < geometry.draws.size(); ++index) {
        const auto& draw = geometry.draws[index];
        const auto& rule = policy[index];
        if (!rule.mask)
            continue;
        if (rule.hitGroup >= (1U << 24U) || !vertexCount || !draw.indexCount || draw.indexCount % 3 ||
            draw.firstIndex >= indexCount || draw.indexCount > indexCount - draw.firstIndex)
            throw std::invalid_argument("Invalid DXR triangle range or hit group");
        auto& build = builds.emplace_back();
        build.draw = index;
        build.animated = rule.refittable;
        build.minimize = !build.animated && limit != UINT64_MAX;
        build.shape.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        build.shape.Flags =
            rule.opaque ? D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE : D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
        auto& triangles = build.shape.Triangles;
        triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
        triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        triangles.IndexCount = draw.indexCount;
        triangles.VertexCount = vertexCount;
        triangles.IndexBuffer = geometry.ibv.BufferLocation + UINT64(draw.firstIndex) * sizeof(uint32_t);
        triangles.VertexBuffer = {geometry.vbv.BufferLocation + offsetof(Vertex, position), sizeof(Vertex)};
        auto size = sizes(context, build.inputs());
        if (build.animated) {
            if (!size.UpdateScratchDataSizeInBytes)
                throw std::runtime_error("Invalid DXR refit size");
            refits.push_back({build.shape, storageBytes, refitBytes});
            refitBytes += aligned(size.UpdateScratchDataSizeInBytes);
        }
        build.resultOffset = storageBytes;
        storageBytes += aligned(size.ResultDataMaxSizeInBytes);
        build.temporarySize = aligned(size.ScratchDataSizeInBytes);
        scratchBytes += build.temporarySize;
        largest = std::max(largest, build.temporarySize);
    }
    if (builds.empty())
        throw std::invalid_argument("DXR requires at least one included draw");
    const auto budget = std::min(scratchBytes, std::max<UINT64>(largest, 32 * 1024 * 1024));
    top.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    top.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    top.NumDescs = static_cast<UINT>(builds.size());
    top.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    if (limit != UINT64_MAX)
        top.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_MINIMIZE_MEMORY |
                    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
    const auto size = sizes(context, top);
    if (limit != UINT64_MAX) {
        const auto charge = [&](UINT64& total, UINT64 bytes, D3D12_RESOURCE_FLAGS flags = UAV, UINT copies = 1) {
            if (!bytes)
                return true;
            const auto desc = bufferDesc(bytes, flags);
            const auto used = context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
            if (used > (limit - total) / copies)
                return false;
            total += used * copies;
            return true;
        };
        // The BLAS build staging dies before the TLAS and upload ring are allocated.
        UINT64 construction = 0, live = 0;
        if (!charge(construction, budget) || !charge(live, size.ResultDataMaxSizeInBytes) ||
            !charge(live, size.ScratchDataSizeInBytes) ||
            !charge(live, builds.size() * sizeof(descriptors.front()), D3D12_RESOURCE_FLAG_NONE, FRAME_COUNT)) {
            refits.clear();
            return false;
        }
        peak = std::max(construction, live);
        if (!charge(peak, storageBytes) || !charge(peak, refitBytes)) {
            refits.clear();
            return false;
        }
    }
    meshes = context.buffer(storageBytes, TREE, LOCAL, L"DXR mesh hierarchy", UAV);
    if (refitBytes)
        refitScratch = context.buffer(refitBytes, SCRATCH, LOCAL, L"DXR deformation refit", UAV);
    for (auto& refit : refits)
        refit.destination += meshes->GetGPUVirtualAddress();
    auto temporary = context.buffer(budget, SCRATCH, LOCAL, L"DXR mesh staging", UAV);
    const auto allocator = context.allocator();
    const auto list = context.commandList(*allocator.Get());
    UINT64 offset = 0;
    descriptors.reserve(builds.size());
    for (const auto& build : builds) {
        if (offset + build.temporarySize > budget) {
            orderWrites(*list.Get(), temporary.Get());
            offset = 0;
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
        desc.Inputs = build.inputs();
        desc.DestAccelerationStructureData = meshes->GetGPUVirtualAddress() + build.resultOffset;
        desc.ScratchAccelerationStructureData = temporary->GetGPUVirtualAddress() + offset;
        list->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
        offset += build.temporarySize;
        auto& instance = descriptors.emplace_back();
        instance.InstanceID = build.draw;
        instance.InstanceMask = policy[build.draw].mask;
        instance.InstanceContributionToHitGroupIndex = policy[build.draw].hitGroup;
        instance.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_FRONT_COUNTERCLOCKWISE;
        instance.AccelerationStructure = desc.DestAccelerationStructureData;
    }
    orderWrites(*list.Get(), meshes.Get());
    context.wait(context.submit(*list.Get()));
    context.diagnostics();

    temporary.Reset();
    sceneTree = context.buffer(size.ResultDataMaxSizeInBytes, TREE, LOCAL, L"DXR scene hierarchy", UAV);
    scratch = context.buffer(size.ScratchDataSizeInBytes, SCRATCH, LOCAL, L"DXR scene staging", UAV);
    return true;
}

void Rays::setMasks(std::span<const std::uint8_t> masks) {
    if (descriptors.empty() || descriptors.back().InstanceID >= masks.size())
        throw std::invalid_argument("Provide a ray mask for every draw");
    for (auto& desc : descriptors) {
        const auto mask = masks[desc.InstanceID];
        masksChanged |= desc.InstanceMask != mask;
        desc.InstanceMask = mask;
    }
}

bool Rays::update(List& list, std::span<const render::Instance> instances, ID3D12Resource& staging,
                  bool deformed) {
    // Included draws are built in ascending ID order. Validate the whole
    // span once, outside both the per-instance and refit loops.
    if (!sceneTree || descriptors.empty() || descriptors.back().InstanceID >= instances.size() ||
        staging.GetDesc().Width < stagingBytes())
        throw std::invalid_argument("DXR update requires all instances and sufficient staging space");
    bool dirty = !initialized || masksChanged;
    if (deformed && !refits.empty()) {
        orderWrites(list, meshes.Get());
        orderWrites(list, refitScratch.Get());
        for (const auto& refit : refits) {
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC work{};
            work.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            work.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
                                D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE |
                                D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
            work.Inputs.NumDescs = 1;
            work.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            work.Inputs.pGeometryDescs = &refit.shape;
            work.SourceAccelerationStructureData = work.DestAccelerationStructureData = refit.destination;
            work.ScratchAccelerationStructureData = refitScratch->GetGPUVirtualAddress() + refit.offset;
            list.BuildRaytracingAccelerationStructure(&work, 0, nullptr);
        }
        orderWrites(list, meshes.Get());
        dirty = true;
    }
    for (auto& desc : descriptors) {
        const auto& transform = instances[desc.InstanceID].world;
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 4; ++column) {
                auto& cell = desc.Transform[row][column];
                const auto value = transform[column][row];
                dirty |= cell != value;
                cell = value;
            }
        }
    }
    if (!dirty)
        return false;
    const Mapping map(staging);
    std::memcpy(map.data(), descriptors.data(), stagingBytes());
    if (initialized) {
        // The preceding frame may still be tracing the old scene from the pixel shader.
        orderWrites(list, sceneTree.Get());
        orderWrites(list, scratch.Get());
    }
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
    desc.Inputs = top;
    desc.Inputs.InstanceDescs = staging.GetGPUVirtualAddress();
    desc.DestAccelerationStructureData = sceneTree->GetGPUVirtualAddress();
    desc.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
    list.BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
    orderWrites(list, sceneTree.Get());
    initialized = true;
    masksChanged = false;
    return true;
}

} // namespace engine::gpu::d3d12
