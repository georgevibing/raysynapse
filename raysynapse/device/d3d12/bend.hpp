#pragma once

#include "pipeline.hpp"
#include "../../render/bend.hpp"
#include "../../render/scene.hpp"
#include <array>
#include <cstring>
#include <memory>

namespace raysynapse::gpu::d3d12 {
// Compute deformation of an immutable bind-pose stream, for a host that records its own command lists. The destination
// remains a vertex buffer with its existing resource flags. Copies of a pass share its buffers.
class BendPass {
  public:
    void create(Context& context, const std::filesystem::path& shaderDirectory,
                std::span<const render::Vertex> source, size_t maxVertices);
    // Same direct queue as the vertex uploads. The caller owns the final
    // COPY_DEST to readable-state barrier and subsequent BLAS refits.
    void encode(List& list, ID3D12Resource& destination, UINT64 offset, const render::BendProfile& job,
                bool reuseScratch) const;

  private:
    struct Shared;
    std::shared_ptr<Shared> shared;
};
} // namespace raysynapse::gpu::d3d12
