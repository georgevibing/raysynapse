// SPDX-License-Identifier: MIT
#pragma once

#include "geometry.hpp"
#include "../ray-shadows.hpp"

namespace raysynapse::gpu::vk {
struct RayInputs {
    std::span<const render::shadows::State> casters;
    std::span<const uint8_t> levels;
    std::span<const clusters::Choice> choices;
};

// The structures and memory of passes::rays::Trees. The top-level tree uses
// original draw IDs and includes shadow casters outside the camera.
class RayScene {
  public:
    // Indexed by CandidateInstanceIndex, not the draw's custom ID.
    struct Cut {
        uint32_t first, map;
        float least;
        uint32_t packed;
    };
    static_assert(sizeof(Cut) == 16);
    struct Look {
        bool ready{}, mapped{}, full{};
        bool empty{};             // No instance that rays can hit.
        std::string_view limit{}; // Reason why cutouts only use shadow maps on this device.
        std::span<const Cut> cuts{};
    };
    explicit RayScene(Context&);
    ~RayScene();
    Look prepare(const Geometry&, std::span<const render::Instance>, const RayInputs&,
                 std::span<const uint8_t> solidHosts, const Effects&, unsigned packed,
                 std::string_view cutoutObstacle);
    // Full transport reserves all immutable draw ranges before selecting its
    // profile. Every hit remains a candidate for per-pixel alpha testing.
    void reserveHits(const Geometry&);
    void prepareHits(std::span<const render::Instance>, std::span<const uint8_t> masks);
    void bind(VkDescriptorSet, unsigned binding = 3) const;
    // Record after deformation. A frame may build a batch of bottom-level
    // trees while shadow maps still draw. Publish only after submission.
    [[nodiscard]] bool pending() const noexcept;
    void encode(VkCommandBuffer) const;
    void submitted() noexcept;
    // Call after every edit, with the vertex and index counts from before it.
    void edited(const render::SceneEdit&, std::size_t vertices, std::size_t indices, const render::Scene&);
    // Call when the animated vertices changed, even if this view traces no rays.
    void posed();
    [[nodiscard]] uint64_t bytes() const noexcept;
    [[nodiscard]] uint64_t triangles() const noexcept;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace raysynapse::gpu::vk
