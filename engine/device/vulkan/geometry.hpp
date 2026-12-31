// SPDX-License-Identifier: MIT
#pragma once
#include "graphics.hpp"
#include "../transport.hpp"
#include "../map-set.hpp"

namespace engine::gpu::passes::scene_data {
enum class Stream : std::uint8_t;
struct Held;
} // namespace engine::gpu::passes::scene_data
namespace engine::gpu::vk {
class LobeMaps;
class Pictures;
class TerrainLayers;
using passes::scene_data::Stream;
struct Geometry {
    Context& owner;
    detail::SkinUpload skin;
    std::vector<render::Draw> draws;
    std::vector<render::MaterialMaps> maps;
    std::vector<uint8_t> twoSided;
    const render::Scene& source; // Pipeline material routing can change between draws.
    std::shared_ptr<Pictures> pictures;
    std::shared_ptr<TerrainLayers> terrain;
    std::shared_ptr<LobeMaps> lobes;
    Buffer vertices, indices, instances, baked, lamps, skinStaging;
    size_t vertexBytes{}, indexBytes{}, bakedBytes{}, lampBytes{};
    TextureSet textures;
    SetLayout materials;
    struct Bindings {
        TextureSet overlays;
        Pool pool;
        std::vector<VkDescriptorSet> sets;
    };
    Bindings original, edited;
    struct LobeRow { // What a material binds for Quality::lobes.
        std::array<int, render::MaterialLobes::mapCount> maps{};
        bool active = false;
        render::LobeMaps bound{};
        bool operator==(const LobeRow&) const = default;
    };
    std::vector<LobeRow> lobeRows;
    struct PendingWrite {
        Stream stream{};
        size_t source{}, destination{}, bytes{};
    };
    struct PendingBatch {
        std::vector<std::byte> data;
        std::vector<PendingWrite> ops;
    };
    std::vector<PendingBatch> pending;
    size_t pendingBytes = 0;
    bool runs = false, useEdited = true;
    const std::vector<VkDescriptorSet>& current() const {
        return useEdited && !edited.sets.empty() ? edited.sets : original.sets;
    }

    Geometry(Context& context, render::Scene& scene, const Config& config, const Quality* quality = nullptr);
    [[nodiscard]] static std::vector<LobeRow> lobesOf(const render::Scene& scene);
    void flush();
    void flushBatches(const PendingBatch* extra, Buffer* externalStaging = nullptr);
    [[nodiscard]] Buffer& buffer(Stream);
    [[nodiscard]] passes::scene_data::Held held() const;
    // Both the transfer-only and camera submissions consume the same snapshots.
    void stageEdits(Buffer&, const PendingBatch* extra = nullptr);
    void copyEdits(VkCommandBuffer, const Buffer&, const PendingBatch* extra = nullptr);
    void acceptedEdits() noexcept {
        pending.clear();
        pendingBytes = 0;
    }
    // Material descriptors are immutable for the life of a submission. Changing
    // a map builds a complete replacement before the old sets are retired.
    Bindings bind(Context&, std::span<const render::MaterialMaps> materialMaps, const TextureSet& textureSet,
                  const detail::MapSet* plan, const Config&,
                  std::span<const VkImageView> monitors = {}) const;
    Bindings bind(Context&, const detail::MapSet* plan, const Config&,
                  std::span<const VkImageView> monitors = {}) const;
    void updateBindings(Context&, const Bindings& target, std::span<const unsigned> dirty,
                        std::span<const VkImageView> monitors = {}) const;
    void upload(std::span<const render::Instance> values);
    void bindMesh(VkCommandBuffer) const;
    void bindLight(VkCommandBuffer) const;
};
struct SceneEditSummary {
    bool waitRequired = false;
    bool instancesGrew = false;
    bool materialsGrew = false;
    bool levelsOnly = false;
    size_t drawCount = 0;
    std::span<const unsigned> dirtyMaterials;
    std::span<const render::MaterialMaps> maps;
    const TextureSet* textures = nullptr;
    size_t vertices = 0, indices = 0; // Of the scene before the edit.
};
} // namespace engine::gpu::vk
