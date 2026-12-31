// SPDX-License-Identifier: MIT
#pragma once
#include "geometry.hpp"

namespace engine::gpu::vk {
// Retain a layer per page across frames. The shared CPU scheduler selects
// the changed layers and the static and moving caster lists for each.
class ClusterPass;
class Pages {
    struct Worker;

  public:
    Pages(Context&, const Config&, const Quality&, const Geometry&);
    ~Pages();
    void bind(VkDescriptorSet, unsigned flight = 0) const;
    // For the tables of effects: the page table, then all layers of the depth and the number of their image.
    [[nodiscard]] const Buffer& table(unsigned flight) const;
    [[nodiscard]] std::pair<VkImageView, std::uint64_t> layers() const;
    void rebind(const Geometry&) noexcept;
    void rebind(const Buffer& instances, unsigned flight) noexcept;
    void prepare(std::span<const uint32_t>, std::span<const render::shadows::Update>, unsigned flight = 0);
    [[nodiscard]] bool changed() const;
    void encode(VkCommandBuffer, const detail::Constants&, const Geometry&, bool lobes, ClusterPass* picks);

    // The packet and its material tables are borrowed only until finish(),
    // or the guard's destructor if camera recording throws.
    class Recording {
        Worker* pending{};

      public:
        Recording(Context&, Pages*, const detail::Constants&, const Geometry&, bool lobes);
        Recording(const Recording&) = delete;
        Recording& operator=(const Recording&) = delete;
        ~Recording();
        [[nodiscard]] VkCommandBuffer commands() const;
        void finish();
    };

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::gpu::vk
