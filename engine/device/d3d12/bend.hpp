#pragma once

#include "pipeline.hpp"
#include "../../render/bend.hpp"
#include "../../render/scene.hpp"
#include <array>
#include <cstring>
#include <memory>

namespace engine::gpu::d3d12 {
// Compute pass over a bounded immutable bind stream, for a host that records its own lists. The destination remains a vertex
// buffer with the existing resource flags. Copies of a pass share its buffers.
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
} // namespace engine::gpu::d3d12
