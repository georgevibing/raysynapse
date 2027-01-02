#pragma once

#include "own.hpp"
#include "scene-pass.hpp"
#include "../../render/bend.hpp"
#include "timing.hpp"
#include <memory>
#include <stdexcept>

namespace raysynapse::webgpu {
// Compute pass over a bounded, immutable bind-pose stream, for a host that records its own
// commands. Copies of a pass share its buffers.
class BendPass {
    struct Shared;
    std::shared_ptr<Shared> shared;

  public:
    void create(const Device& device, const wgpu::Queue& queue, const wgpu::ShaderModule& module,
                std::span<const render::Vertex> bindPose, size_t maxVertices, unsigned count);
    // One set of constants per range, written at most once in a submission.
    // The pass ends before each copy, so the same output can be reused.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder,
                const wgpu::Buffer& destination, size_t field, size_t offset,
                const render::BendProfile& job) const;
};
} // namespace raysynapse::webgpu
