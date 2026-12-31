#pragma once

#include "own.hpp"
#include "../cull.hpp"
#include <functional>
#include <memory>

namespace engine::webgpu {
// Opt-in view culling for the stock forward pass. The WGSL vertex shader reads
// the draw ID from the instance index, so every indirect command passes it as
// firstInstance. That requires the indirect-first-instance device feature. Without
// it the pass stays on the host and culls with the same predicate before direct draws.
class CullPass {
  public:
    CullPass();
    ~CullPass();
    [[nodiscard]] static bool supported(const wgpu::Device& device) {
        return device.HasFeature(wgpu::FeatureName::IndirectFirstInstance);
    }
    // For gpu::cull::obstacle, which says why the host culls a scene of some size.
    [[nodiscard]] static gpu::cull::Limits limits(const wgpu::Device& device);

    // load is called only when the device can execute the GPU path. An empty scene and one that is too large for the device
    // stay on the host.
    void enable(const Device& device, const render::Scene& scene, const wgpu::Buffer& instances,
                const std::function<wgpu::ShaderModule()>& load);

    // True once Config::gpuCulling was requested, even on the host fallback.
    [[nodiscard]] bool enabled() const { return state != nullptr; }
    [[nodiscard]] bool onGpu() const;
    [[nodiscard]] const char* reason() const; // Why it is the host's work. Empty on the GPU.
    [[nodiscard]] const wgpu::Buffer& argumentBuffer() const;
    [[nodiscard]] size_t commandCount() const { return selected().commands.size(); }

    // Host only. Call before acquiring the canvas. Returns false when this frame
    // must use survivors() and direct draws instead.
    bool prepare(std::span<const render::Draw> draws, std::span<const unsigned> ids, bool instanceRuns,
                 uint32_t firstSkinned);

    std::span<const unsigned> survivors(const glm::mat4& viewProjection,
                                        std::span<const render::Instance> instances,
                                        std::span<const unsigned> ids);

    // Queue writes precede this submission and follow every earlier one.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder,
                const glm::mat4& viewProjection, size_t instanceCount);

    [[nodiscard]] const gpu::cull::Plan& selected() const noexcept;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::webgpu
