#pragma once

#include "own.hpp"
#include "../cull.hpp"
#include <functional>
#include <memory>

namespace raysynapse::webgpu {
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
    // For gpu::cull::obstacle, which reports why a scene is culled on the CPU.
    [[nodiscard]] static gpu::cull::Limits limits(const wgpu::Device& device);

    // `load` is called only when the device can run the GPU path. An empty scene and one that
    // exceeds the device limits are culled on the CPU.
    void enable(const Device& device, const render::Scene& scene, const wgpu::Buffer& instances,
                const std::function<wgpu::ShaderModule()>& load);

    // True once Config::gpuCulling was requested, even on the host fallback.
    [[nodiscard]] bool enabled() const { return state != nullptr; }
    [[nodiscard]] bool onGpu() const;
    [[nodiscard]] const char* reason() const; // Why culling runs on the CPU. Empty on the GPU path.
    [[nodiscard]] const wgpu::Buffer& argumentBuffer() const;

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
} // namespace raysynapse::webgpu
