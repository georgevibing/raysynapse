#include "rays.hpp"
#include "../passes/rays.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace raysynapse::gpu::d3d12 {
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
                     UINT64 limit, UINT64& peak, std::span<const render::Draw> draws,
                     std::span<const std::uint32_t> indices) {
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
    const bool compact = !indices.empty();
    if (compact != !draws.empty() || (compact && draws.size() != geometry.draws.size()))
        throw std::invalid_argument("Invalid DXR replacement draw count or index stream");
    const auto indexCount = compact ? indices.size() : geometry.ibv.SizeInBytes / sizeof(uint32_t);
    std::vector<Build> builds;
    builds.reserve(geometry.draws.size());
    UINT64 storageBytes = 0, scratchBytes = 0, largest = 0;
    passes::rays::Scratch refitLayout(D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
    for (UINT index = 0; index < geometry.draws.size(); ++index) {
        const auto& draw = compact ? draws[index] : geometry.draws[index];
        const auto& rule = policy[index];
        if (!rule.mask)
            continue;
        if ((compact && rule.refittable) || rule.hitGroup >= (1U << 24U) || !vertexCount || !draw.indexCount || draw.indexCount % 3 ||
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
            const auto offset = refitLayout.place(aligned(size.UpdateScratchDataSizeInBytes));
            if (!offset)
                throw std::runtime_error("DXR refit scratch exceeds addressable memory");
            refits.push_back({build.shape, storageBytes, *offset});
        }
        build.resultOffset = storageBytes;
        storageBytes += aligned(size.ResultDataMaxSizeInBytes);
        build.temporarySize = aligned(size.ScratchDataSizeInBytes);
        scratchBytes += build.temporarySize;
        largest = std::max(largest, build.temporarySize);
    }
    if (builds.empty())
        throw std::invalid_argument("DXR requires at least one included draw");
    // Build in smaller batches while the compact index upload is resident.
    const auto refitBytes = refitLayout.peak();
    const auto budget = std::min(scratchBytes, std::max<UINT64>(largest, (compact ? 4 : 32) * 1024 * 1024));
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
        if (!charge(construction, indices.size_bytes(), D3D12_RESOURCE_FLAG_NONE) ||
            !charge(construction, budget) || !charge(live, size.ResultDataMaxSizeInBytes) ||
            !charge(live, size.ScratchDataSizeInBytes) ||
            !charge(live, builds.size() * sizeof(descriptors.front()), D3D12_RESOURCE_FLAG_NONE, FRAME_COUNT)) {
            refits.clear();
            return false;
        }
        peak = std::max(construction, live);
        if (!charge(peak, indices.size_bytes(), D3D12_RESOURCE_FLAG_NONE) ||
            !charge(peak, storageBytes) || !charge(peak, refitBytes)) {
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
    Resource upload;
    if (compact) {
        const auto bytes = indices.size_bytes();
        // The first copy promotes a default buffer from COMMON to COPY_DEST.
        selectedIndices = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, LOCAL, L"DXR selected indices");
        upload = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"DXR index upload");
        {
            const Mapping map(*upload.Get());
            std::memcpy(map.data(), indices.data(), bytes);
        }
        list->CopyBufferRegion(selectedIndices.Get(), 0, upload.Get(), 0, bytes);
        transition(*list.Get(), *selectedIndices.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    UINT64 offset = 0;
    descriptors.reserve(builds.size());
    for (auto& build : builds) {
        if (compact)
            build.shape.Triangles.IndexBuffer = indexAddress(geometry) + UINT64(draws[build.draw].firstIndex) * sizeof(uint32_t);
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
    upload.Reset();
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
    const auto upload = staging.GetDesc();
    if (!sceneTree || descriptors.empty() || descriptors.back().InstanceID >= instances.size() ||
        upload.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER)
        throw std::invalid_argument("DXR update requires all instances and a staging buffer");
    const auto base = staging.GetGPUVirtualAddress();
    const auto start = passes::rays::bind(base, upload.Width, stagingBytes(),
                                          D3D12_RAYTRACING_INSTANCE_DESCS_BYTE_ALIGNMENT);
    for (auto& desc : descriptors)
        masksChanged = passes::rays::transform(desc.Transform, instances[desc.InstanceID].world, masksChanged);
    const passes::rays::Builds builds(deformed ? refits.size() : 0, !initialized || masksChanged,
                                      passes::rays::Reader::anyShader);
    if (!builds.pending())
        return false;

    // The CPU copy has already changed. A failed map must leave an identical
    // retry dirty, and must not append a partial refit to the caller's list.
    masksChanged = true;
    const Mapping map(staging);
    std::memcpy(map.data() + (start - base), descriptors.data(), stagingBytes());

    const auto barrier = [&](passes::rays::Dependency edge, passes::rays::Reader) {
        using enum passes::rays::Dependency;
        if (edge == previousUse) {
            if (deformed && !refits.empty()) {
                orderWrites(list, meshes.Get());
                orderWrites(list, refitScratch.Get());
            }
            if (initialized) {
                orderWrites(list, sceneTree.Get());
                orderWrites(list, scratch.Get());
            }
        } else
            orderWrites(list, edge == meshesToScene ? meshes.Get() : sceneTree.Get());
    };
    const auto bottom = [&](UINT count) {
        for (const auto& refit : std::span(refits).first(count)) {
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
    };
    builds.record(barrier, bottom, [&] {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
        desc.Inputs = top;
        desc.Inputs.InstanceDescs = start;
        desc.DestAccelerationStructureData = sceneTree->GetGPUVirtualAddress();
        desc.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
        list.BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
    });
    initialized = true;
    masksChanged = false;
    return true;
}

} // namespace raysynapse::gpu::d3d12
