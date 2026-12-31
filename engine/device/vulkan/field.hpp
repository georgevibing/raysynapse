// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "../passes/field-simulation.hpp"
#include "../transport.hpp"

namespace engine::gpu::vk {
// Either a custom display resolve or a field with its own resolve. The host
// supplies the program's resources once, then only per-frame input data.
class HostResolve {
  public:
    HostResolve(Context&, EffectContext&, const Config&, const Quality&);
    // Validate graph ordering and reserve an unused slot before any uploads.
    void preflight(const FieldFrame&);
    // Called after the previous submission fence. False selects stock output.
    bool prepare(const detail::Constants&, glm::vec3 ambient, const ResolveFrame&, const FieldFrame&,
                 VkImageView color, VkImageView motion, VkImageView history);
    void encode(VkCommandBuffer); // The steps of a field.
    void draw(VkCommandBuffer) const;
    void submitted() noexcept;
    bool poll(uint64_t tag, std::span<glm::vec4> destination);

  private:
    using Simulation = passes::field::Simulation<EffectContext>;
    Context& context;
    EffectContext& effects;
    std::unique_ptr<Simulation> field;
    std::vector<Image> textures;
    std::vector<Sampler> samplers;
    Buffer constants;
    SetLayout bindings;
    Layout layout;
    Pool pool;
    VkDescriptorSet set{};
    Program program;
    uint64_t lastUse{};
};
} // namespace engine::gpu::vk
