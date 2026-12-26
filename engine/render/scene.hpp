#pragma once

#include "baked.hpp"
#include "clusters.hpp"
#include "material.hpp"
#include "texture-format.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace engine::render {
struct Vertex {
    glm::vec3 position, normal;
    glm::vec2 uv;
    glm::vec4 tangent, color;
};
static_assert(sizeof(Vertex) == 64);
// Optional separate stream. Each active axis stores the outward unit vector
// and full width in mesh units. Two axes describe a small rectangular light.
struct ThinFeature {
    glm::vec4 across{}, secondary{};
};
static_assert(sizeof(ThinFeature) == 32);
struct Node {
    std::string name;
    int parent = -1; // parents precede children
    glm::mat4 local{1}, world{1};
    bool visible = true;
};
struct Draw {
    std::uint32_t node, material, firstIndex, indexCount; // indices address global vertex array
    glm::vec3 minimum, maximum;                           // local bounds
};
// A simpler version of a draw's triangles over the same vertices. `error` bounds how far its surface
// strays from the original, in the draw's local units.
struct DrawLevel {
    std::uint32_t draw, firstIndex, indexCount; // firstIndex addresses Scene::levelIndices.
    float error;
};
// The same after loading: triangles in Scene::indices.
struct MeshLevel {
    std::uint32_t firstIndex, indexCount;
    float error;
};
// The first mip levels of an image that a .pages file keeps. A Stage reads them when a view needs them.
struct FinerLevels {
    std::uint32_t width = 0, height = 0, levels = 0; // Of the whole image.
    Format format = Format::rgba8;
    std::shared_ptr<clusters::Source> source;
    std::vector<clusters::Away> away; // Level 0 first.
    std::vector<clusters::Away> bc7;  // The same levels in BC7 blocks. Only for universal blocks, and not always.
};
struct Texture {
    std::string name;
    std::uint32_t width, height, levels;
    Format format;
    std::vector<std::uint8_t> bytes; // tightly packed mip chain
    std::shared_ptr<const FinerLevels> finer{}; // Of an image that streams. The texture has only the levels behind those.
};

// The host supplies validated, parent-first storage. Node, draw and material
// indices remain stable for the lifetime of a scene.
struct Scene {
    std::vector<Node> nodes;
    std::vector<Draw> draws;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Material> materials;
    std::vector<Texture> textures;
    // Optional contiguous range of CPU-skinned geometry. Each device tracks
    // the most recent revision it uploaded independently.
    struct Deformation {
        std::uint32_t firstDraw = UINT32_MAX, firstVertex = UINT32_MAX;
        std::uint64_t revision{};

        // Optional bounded history of published vertex ranges. Producers increment
        // `revision` once per publication, then call record() for every vertex
        // range written under that revision. history[index(r)] describes revision
        // r only while r is within HISTORY of `recorded`, the last revision passed
        // to record(). Readers trust it only when `revision == recorded`. An
        // unrecorded (legacy `++revision`), skipped or rolled-back revision clears
        // the ring on the next record(), and an empty entry makes devices upload
        // the whole tail. Revisions must only increase. A rollback that restores
        // an unpublished revision number cannot be detected. Fixed storage, no
        // allocation, and aggregate initialization starts with an empty history.
        struct Change {
            std::uint32_t firstVertex{}, count{}; // count == 0: unrecorded or rejected
            bool operator==(const Change&) const = default;
        };
        static constexpr std::size_t HISTORY = 16;
        static_assert(HISTORY != 0 && HISTORY <= UINT32_MAX, "HISTORY must fit size_t on 32-bit targets");
        static constexpr Change POISONED{UINT32_MAX, 0};
        std::array<Change, HISTORY> history{};
        std::uint64_t recorded{};

        static constexpr std::size_t index(std::uint64_t r) noexcept {
            return static_cast<std::size_t>(r % std::uint64_t{HISTORY});
        }

        // Record [first, first + count) as changed by the current revision. Ranges
        // recorded twice for one revision are joined conservatively. Returns false
        // for an empty, before-tail or overflowing range and poisons the current
        // revision so that it, and later valid records under it, upload the
        // whole tail. Returns false without effect before any publication.
        bool record(std::uint32_t first, std::uint32_t count) noexcept {
            if (revision == 0 || firstVertex == UINT32_MAX)
                return false;
            const bool fresh = revision != recorded;
            if (fresh && revision != recorded + 1)
                history = {}; // A gap or rollback: no older entry may match.
            recorded = revision;
            auto& slot = history[index(revision)];
            if (count == 0 || first < firstVertex || count > UINT32_MAX - first) {
                slot = POISONED;
                return false;
            }
            if (fresh) {
                slot = {first, count};
                return true;
            }
            if (slot.count == 0)
                return false; // Already poisoned.
            const auto begin = first < slot.firstVertex ? first : slot.firstVertex;
            const auto a = first + count, b = slot.firstVertex + slot.count;
            slot = {begin, (a > b ? a : b) - begin};
            return true;
        }
    } deform;
    // The render::Skinning that poses the deformed part on the GPU, or null when the vertices
    // in the scene are the ones to draw. Never dereferenced. A device created without that
    // setup would draw the rest pose, so it refuses the scene instead.
    const void* poser = nullptr;

    // Opt in before constructing a renderer or device. Keep opaque submission
    // order so adjacent copies can use a single indexed instance range.
    bool instanceRuns = false;
    bool preserveOpaqueOrder = false; // Also keep submission order for individual draws.

    bool packedMotion = false; // Producer stores previous positions in the dynamic tail's COLOR.
    std::vector<ThinFeature> thin; // Empty, or one record per vertex. See thin.hpp.
    // Baked light in vertex order, drawn with Quality::bakedLight. Vertices past its end are
    // neutral: no bounce, all of the sky and every lamp. See baked.hpp.
    std::vector<BakedLight> baked;
    // Optional simpler versions of static draws, ordered by draw and then from fine to coarse. The
    // importer makes them. stage::Stage draws them at a distance and everything else ignores them.
    std::vector<DrawLevel> levels;
    std::vector<std::uint32_t> levelIndices;
    // Optional clusters of static draws, for Quality::virtualGeometry. The importer makes them.
    render::clusters::Set clusters;

    void updateWorld() {
        for (auto& n : nodes)
            n.world = n.parent < 0 ? n.local : nodes[static_cast<std::size_t>(n.parent)].world * n.local;
    }
    void updateVisibility(std::vector<bool>& visible) const {
        visible.resize(nodes.size());
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto& node = nodes[i];
            visible[i] = node.visible && (node.parent < 0 || visible[static_cast<std::size_t>(node.parent)]);
        }
    }
};

namespace detail {
// Scene::baked for a range of vertices, neutral past its end.
inline void bakedRange(const Scene& scene, std::size_t first, std::span<BakedLight> out) {
    const auto known = first < scene.baked.size() ? std::min(out.size(), scene.baked.size() - first) : 0;
    std::ranges::copy(std::span(scene.baked).subspan(known ? first : 0, known), out.begin());
    std::ranges::fill(out.subspan(known), BakedLight{});
}
inline std::vector<BakedLight> bakedRange(const Scene& scene, std::size_t first, std::size_t count) {
    std::vector<BakedLight> out(count);
    bakedRange(scene, first, std::span(out));
    return out;
}
} // namespace detail

// What the caller appended to a scene, or rewrote in place, since a device last saw it.
// Arrays may grow and never shrink. Nodes, draws and materials are small and are read
// again whole, so list only the bulk data to upload. A device that accepts edits keeps
// every earlier index valid, and frames already submitted finish with the old data.
struct SceneEdit {
    struct Range {
        std::uint32_t first = 0, count = 0;
    };
    // Appended or rewritten elements. Appended ones left out stay unwritten on the device
    // until a later edit lists them, so do not draw them before.
    std::span<const Range> vertices, indices;
    std::span<const std::uint32_t> textures;  // Appended or replaced images. Each index once.
    // Draws that now show another mesh, or whose vertices or simpler versions in
    // Scene::levelIndices were rewritten. Their motion history restarts and cached shadows
    // of them are drawn again. Appended draws are included automatically.
    std::span<const Range> draws;
    // Nothing changed but `textures`, and those show the same as before with more or fewer mip levels. A device then
    // keeps everything that does not depend on them.
    bool levelsOnly = false;
};
// Throws std::invalid_argument when the animated part of the scene is posed by a GPU
// skinning setup and `setup` is not that one. Devices call it with Quality::skinning.
inline void checkPoser(const Scene& scene, const void* setup) {
    if (scene.poser && scene.poser != setup)
        throw std::invalid_argument(
            "The animated part of this scene is posed on the GPU. Create the pipeline with Quality::skinning set to "
            "its skinning setup, for example stage.skinning(), or pose it on the CPU");
}
// Simpler versions of draws: ordered, inside their arrays and over the scene's vertices.
inline void checkLevels(const Scene& scene) {
    for (std::size_t i = 0; i < scene.levels.size(); ++i) {
        const auto& level = scene.levels[i];
        const bool follows = i && scene.levels[i - 1].draw == level.draw;
        if (level.draw >= scene.draws.size() || (i && scene.levels[i - 1].draw > level.draw) || !level.indexCount ||
            level.indexCount % 3 || level.firstIndex > scene.levelIndices.size() ||
            level.indexCount > scene.levelIndices.size() - level.firstIndex || !std::isfinite(level.error) ||
            level.error < (follows ? scene.levels[i - 1].error : 0.f))
            throw std::runtime_error("Invalid simpler version of a draw");
    }
    for (const auto index : scene.levelIndices)
        if (index >= scene.vertices.size())
            throw std::runtime_error("A simpler version of a draw uses a missing vertex");
}
} // namespace engine::render
