#pragma once

#include "geometry.hpp"
#include "../../render/frame.hpp"

namespace raysynapse::gpu::d3d12 {

// One entry per original draw. A zero mask omits a draw from the hierarchy.
// The host chooses how query masks and hit group contributions map to shaders.
struct RayPolicy {
    std::uint8_t mask = 0;
    bool opaque = true;
    bool refittable = false;
    std::uint32_t hitGroup = 0;
};

// One hierarchy per immutable draw topology. The uploaded geometry must
// outlive the hierarchy. Only create() needs the policy span.
class Rays {
  public:
    void create(Context& context, const Geometry& geometry, std::span<const RayPolicy> policy);
    // Account for build scratch, the resident hierarchy and the caller's staging ring.
    // An over-budget hierarchy returns false before allocating GPU memory.
    bool tryCreate(Context& context, const Geometry& geometry, std::span<const RayPolicy> policy,
                   UINT64 limit, UINT64& peak, std::span<const render::Draw> draws = {},
                   std::span<const std::uint32_t> indices = {});
    // Bind exactly the stream used to build the bottom level structures.
    [[nodiscard]] const Resource& indexBuffer(const Geometry& geometry) const { return selectedIndices ? selectedIndices : geometry.indices; }
    [[nodiscard]] GpuAddress indexAddress(const Geometry& geometry) const { return indexBuffer(geometry)->GetGPUVirtualAddress(); }
    // Update per-draw visibility without losing offscreen hierarchy membership.
    void setMasks(std::span<const std::uint8_t> masks);
    // Returns true if this list rebuilds the scene hierarchy.
    bool update(List& list, std::span<const render::Instance> instances, ID3D12Resource& staging,
                bool deformed);
    void lost() noexcept { masksChanged = true; } // The list with update() was discarded, so the next one rebuilds the TLAS.
    [[nodiscard]] UINT64 stagingBytes() const { return descriptors.size() * sizeof(descriptors.front()); }
    [[nodiscard]] const Resource& tree() const { return sceneTree; }
    [[nodiscard]] GpuAddress address() const { return sceneTree ? sceneTree->GetGPUVirtualAddress() : 0; }

  private:
    struct Refit {
        D3D12_RAYTRACING_GEOMETRY_DESC shape;
        GpuAddress destination;
        UINT64 offset;
    };
    std::vector<Refit> refits;
    Resource meshes, sceneTree, scratch, refitScratch, selectedIndices;
    std::vector<D3D12_RAYTRACING_INSTANCE_DESC> descriptors;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS top{};
    bool initialized = false, masksChanged = false;
};

} // namespace raysynapse::gpu::d3d12
