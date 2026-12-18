#pragma once

#include "animation.hpp"
#include "../assets/pack.hpp"
#include <concepts>

namespace engine::animation {
struct ReadOptions {
    std::string_view signature = "SKIN0001";
    std::string_view meshSignature = "SCENE001";
    float coordinateLimit = std::numeric_limits<float>::max();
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
} // namespace engine::animation
