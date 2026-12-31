// SPDX-License-Identifier: MIT
#pragma once
#include "graphics.hpp"
#include "pictures.hpp"
#include "terrain.hpp"
#include "deform.hpp"
#include "../transport.hpp"
#include "../map-set.hpp"

namespace engine::gpu::vk {
class LobeMaps;
struct Geometry {
    Context& owner;
    detail::SkinUpload skin;
    std::unique_ptr<Deform> deformation;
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
    struct LobeKey {
        std::array<int, render::MaterialLobes::mapCount> maps{};
        bool active = false;
        bool operator==(const LobeKey&) const = default;
    };
    std::vector<LobeKey> lobeKeys;
    unsigned fallbackWhite = UINT32_MAX, fallbackFlat = UINT32_MAX, fallbackDirection = UINT32_MAX;
    struct PendingWrite {
        enum class Target : uint8_t { vertices, indices, baked, lamps };
        Target target{};
        size_t srcOffset{}, dstOffset{}, bytes{};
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
    void rememberLobes(const render::Scene& scene);
    void flush();
    void flushBatches(const PendingBatch* extra, Buffer* externalStaging = nullptr);
    // Both the transfer-only and camera submissions consume the same snapshots.
    Buffer& editTarget(PendingWrite::Target);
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
    void use(VkCommandBuffer) const;
    void bindMesh(VkCommandBuffer) const;
    void bindLight(VkCommandBuffer) const;
};
struct SceneEditSummary {
    bool waitRequired = false;
    bool instancesGrew = false;
    bool materialsGrew = false;
    bool texturesChanged = false;
    bool levelsOnly = false;
    size_t drawCount = 0;
    std::span<const unsigned> dirtyMaterials;
    std::span<const render::MaterialMaps> maps;
    const TextureSet* textures = nullptr;
};
// Validate and allocate all replacement resources first. The live geometry does
// not change until the pass owner has also accepted the edit and invoked commit.
class SceneUpdate {
    Context& context;
    Geometry& old;
    const render::Scene& scene;
    detail::SkinUpload nextSkin;
    Buffer uploads, flushStaging, nextVertices, nextIndices, nextBaked, nextLamps, nextInstances;
    struct {
        VkDeviceSize vertices, indices, baked, lamps;
    } prefix{};
    size_t nextVertexBytes{}, nextIndexBytes{}, nextBakedBytes{}, nextLampBytes{};
    std::optional<TextureSet> nextTextures;
    std::vector<render::MaterialMaps> nextMaps;
    std::vector<unsigned> dirtyMaterials;
    Geometry::Bindings nextOriginal;
    std::shared_ptr<LobeMaps> nextLobes;
    std::vector<Geometry::LobeKey> nextLobeKeys;
    unsigned nextFallbackWhite = UINT32_MAX, nextFallbackFlat = UINT32_MAX,
             nextFallbackDirection = UINT32_MAX;
    Geometry::PendingBatch deferred;
    bool defer{}, waitRequired{}, moved{}, materialsGrew{}, lobesDirty{}, levelsOnly{},
        packedUploads{};
    std::vector<VkBufferCopy> vertexCopies, indexCopies, bakedCopies, lampCopies;

  public:
    SceneStorage storage;
    SceneUpdate(Context&, Geometry&, render::Scene&, const render::SceneEdit&, const Quality&, const Config&);
    [[nodiscard]] bool texturesChanged() const noexcept { return nextTextures.has_value(); }
    [[nodiscard]] bool instancesGrew() const noexcept { return nextInstances.buffer != VK_NULL_HANDLE; }
    [[nodiscard]] const TextureSet& textures() const noexcept {
        return nextTextures ? *nextTextures : old.textures;
    }
    [[nodiscard]] std::span<const render::MaterialMaps> maps() const noexcept {
        return nextMaps.empty() ? std::span<const render::MaterialMaps>(old.maps)
                                : std::span<const render::MaterialMaps>(nextMaps);
    }
    [[nodiscard]] SceneEditSummary summary() const noexcept {
        return {.waitRequired = waitRequired,
                .instancesGrew = instancesGrew(),
                .materialsGrew = materialsGrew,
                .texturesChanged = texturesChanged(),
                .levelsOnly = levelsOnly,
                .drawCount = scene.draws.size(),
                .dirtyMaterials = dirtyMaterials,
                .maps = maps(),
                .textures = &textures()};
    }
    void commit(bool waited);
};
} // namespace engine::gpu::vk
