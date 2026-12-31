// SPDX-License-Identifier: MIT
#pragma once

#include "graphics.hpp"
#include "../transport.hpp"
#include <cstddef>

namespace engine::gpu::rhi {
template<std::size_t> class Lease;
}

namespace engine::gpu::vk {
class EffectContext;
// Either a custom display resolve or a field with its own resolve. The host
// supplies the program's resources once, then only per-frame input data.
class HostResolve {
  public:
    HostResolve(Context&, EffectContext&, const Config&, const Quality&);
    ~HostResolve();
    // Validate graph ordering and reserve an unused slot before any uploads.
    void preflight(const FieldFrame&);
    // Called after the previous submission fence. False selects stock output.
    bool prepare(const detail::Constants&, glm::vec3 ambient, const ResolveFrame&, const FieldFrame&,
                 VkImageView color, VkImageView motion, VkImageView history, rhi::Lease<16>&);
    void encode(VkCommandBuffer);
    void draw(VkCommandBuffer) const;
    void submitted() noexcept;
    bool poll(uint64_t tag, std::span<glm::vec4> destination);

  private:
    struct Simulation;
    Context& context;
    std::unique_ptr<Simulation> field;
    std::vector<Image> textures;
    std::vector<Sampler> samplers;
    Buffer constants;
    SetLayout bindings;
    Layout layout;
    Pool pool;
    VkDescriptorSet set{};
    Program program;
};
} // namespace engine::gpu::vk
