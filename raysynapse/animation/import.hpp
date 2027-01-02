#pragma once

#include "animation.hpp"
#include "../assets/pack.hpp"
#include <concepts>

namespace raysynapse::animation {
inline constexpr uint32_t kMinRigVersion = 1;
inline constexpr uint32_t kMaxRigVersion = 2;

namespace RigFeature {
inline constexpr uint32_t none = 0;
inline constexpr uint32_t knownMask = 0;
} // namespace RigFeature

struct RigPackInfo {
    assets::PackInfo rig;
    assets::PackInfo mesh;
};

// What a rig has beside its triangles. Draws, vertices and indices count from
// those of the actor. All of it is optional, and empty for the rig of an older importer.
struct ActorDetail {
    std::vector<render::DrawLevel> levels;   // Simpler versions of its draws, from fine to coarse.
    std::vector<std::uint32_t> levelIndices; // Their triangles, over the same vertices.
    render::clusters::Set clusters;          // Clusters that follow its bindings. See DrawStyle::joints.
};

struct ReadOptions {
    // Empty accepts standard RaySynapse rigs (SKIN0001 v1 and SKIN0002 v2) and diagnoses
    // newer SKIN#### versions by name. Supply a custom 8-byte signature for host-wrapped rigs.
    std::string_view signature = {};
    // Empty accepts standard RaySynapse scene payloads (SCENE001 v1 and SCENE002 v2).
    std::string_view meshSignature = {};
    // Optional file or asset label reported in error messages; appendActor(scene, path) fills
    // this from path.string() when empty.
    std::string_view sourceName = {};
    // 0 selects automatically (v1 for SKIN0001, v2 for SKIN0002, v2 for custom signatures).
    uint32_t formatVersion = 0;
    float coordinateLimit = std::numeric_limits<float>::max();
    RigPackInfo* info = nullptr;
    // The .pages file of a model that was imported with --stream, for its images. See assets::ReadOptions::pages.
    std::shared_ptr<render::clusters::Source> pages{};
    // Where to put the simpler versions of the rig. They are read and checked without it too.
    ActorDetail* detail = nullptr;
    // Same lifetime and fallback as assets::ReadOptions::deferTextureBytes.
    std::size_t deferTextureBytes = 0;
};

// Keep the imported ranges unchanged. They use indices so the scene may move
// before creating the renderer. Bounds are actor-local and conservative.
struct MeshRange {
    uint32_t node = 0, firstVertex = 0, firstDraw = 0, drawCount = 0;

  protected:
    template <class> friend class SkinCache;
    bool matches(const render::Scene&, const Rig&, const Player&) const;
    bool publish(render::Scene&, const Rig&, Player&, bool motion) const;
};

template <std::derived_from<Rig> Skeleton> struct SkinnedMesh : MeshRange {
    Skeleton rig;

    // Use the original scene or an identical-topology copy. The default preserves authored vertex colour.
    // Motion packing requires a compatible shader and previous pose in the output.
    [[nodiscard]] bool skin(render::Scene& scene, Player& player, bool motion = false) const {
        return publish(scene, rig, player, motion);
    }
};
using Actor = SkinnedMesh<Rig>;

namespace detail {
MeshRange append(render::Scene&, const std::filesystem::path&, Rig&, ReadOptions);
MeshRange append(render::Scene&, std::span<const std::byte>, Rig&, ReadOptions);
}

// Append any number of rigs after static meshes and before constructing a renderer or
// retaining scene storage. Hosts can supply a derived Rig with their own joint aliases.
template <std::derived_from<Rig> Skeleton = Rig>
[[nodiscard]] SkinnedMesh<Skeleton> appendActor(render::Scene& scene, const std::filesystem::path& path,
                                                ReadOptions options = {}) {
    SkinnedMesh<Skeleton> result;
    static_cast<MeshRange&>(result) = detail::append(scene, path, result.rig, options);
    return result;
}

// Same format and validation as the file overload. Reads the caller's bytes in place and keeps
// no reference. Any failure leaves the scene unchanged.
template <std::derived_from<Rig> Skeleton = Rig>
[[nodiscard]] SkinnedMesh<Skeleton> appendActor(render::Scene& scene, std::span<const std::byte> bytes,
                                                ReadOptions options = {}) {
    SkinnedMesh<Skeleton> result;
    static_cast<MeshRange&>(result) = detail::append(scene, bytes, result.rig, options);
    return result;
}
} // namespace raysynapse::animation
