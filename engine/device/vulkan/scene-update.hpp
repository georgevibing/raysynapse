// SPDX-License-Identifier: MIT
#pragma once
#include "geometry.hpp"
#include "../passes/scene-data.hpp"

namespace engine::gpu::vk {
// Validate and allocate all replacement resources first. The live geometry does
// not change until the pass owner has also accepted the edit and invoked commit.
class SceneUpdate {
    Context& context;
    Geometry& old;
    const render::Scene& scene;
    const passes::scene_data::Update update;
    detail::SkinUpload nextSkin;
    Buffer uploads, flushStaging, nextInstances;
    passes::scene_data::Each<Buffer> next;         // Larger ones, for the streams that grow.
    passes::scene_data::Each<VkDeviceSize> prefix; // What moves over into them.
    passes::scene_data::Each<std::vector<VkBufferCopy>> packed; // The rows that wait in `uploads`.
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
    void put(Stream, Buffer& target);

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
                .levelsOnly = levelsOnly,
                .drawCount = scene.draws.size(),
                .dirtyMaterials = dirtyMaterials,
                .maps = maps(),
                .textures = &textures()};
    }
    void commit(bool waited);
};
} // namespace engine::gpu::vk
