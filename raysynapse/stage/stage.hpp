#pragma once
// Put models on screen and change them while the game runs. A Stage owns one scene, loads
// models into it at any time, and gives each copy a handle that moves, recolours, animates
// and removes it. Nothing is sized in advance: storage grows as models arrive, and what a
// removed model used is handed to the next one. The device that draws the scene is told
// what changed through its edit() call.
//
// This layer is optional. It only fills a render::Scene and describes edits, so the same
// can be done by hand. See docs/stage.md.

#include "../animation/face.hpp"
#include "../animation/import.hpp"
#include "../animation/limbs.hpp"
#include "../animation/skinning.hpp"
#include "../animation/swing.hpp"
#include "images.hpp"
#include "../assets/pack.hpp"
#include "../render/bindings.hpp"
#include "../render/cornea.hpp"
#include "../render/error-scale.hpp"
#include "../render/map-charges.hpp"
#include "../render/mesh.hpp"
#include "../render/profile.hpp"
#include "../render/renderer.hpp"
#include "../render/thickness.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace raysynapse::stage {
// A slot and its version identify a handle only inside the stage that issued it.
// Keep the full handle. Another stage can reuse both numbers, even at the same address.
struct Model {
    std::uint32_t slot = UINT32_MAX, version = 0;
    std::uint64_t owner = 0;
    bool operator==(const Model&) const = default;
};
struct Object {
    std::uint32_t slot = UINT32_MAX, version = 0;
    std::uint64_t owner = 0;
    bool operator==(const Object&) const = default;
};

// Upper bounds on what a stage holds at once. Raise or lower them for your game. Loading or
// spawning past one throws Full, which names the member, and changes nothing.
struct Budget {
    std::uint64_t vertexBytes = 256ull << 20;  // 64 bytes a vertex. Every animated copy has its own.
    std::uint64_t indexBytes = 128ull << 20;   // 4 bytes an index.
    std::uint64_t textureBytes = 512ull << 20; // Resolved GPU texture bytes (mip levels included).
    std::uint32_t draws = 1u << 16;            // Parts on the stage: one for each material of each copy.
    std::uint32_t materials = 4096;
    // Bulk bytes in one sync, including relocations. Refusal keeps the entire edit queued.
    std::uint64_t editBytes = UINT64_MAX;
    // GPU deformation tail, including gaps. Free ranges can be reused without growth.
    std::uint32_t gpuVertices = std::uint32_t(render::Skinning::MAX_VERTICES);
};

class Full : public std::length_error {
  public:
    Full(std::string name, const std::string& message) : std::length_error(message), budget(std::move(name)) {}
    std::string budget; // The Budget member that was reached, for example "vertexBytes".
};

enum class Motion { continuous, teleport };

enum class UpdateError { none, invalidTime, invalidPlayer, invalidPose };

// A copy that fails keeps its last valid pose. The other copies still advance.
struct UpdateReport {
    UpdateError error = UpdateError::none;
    Object first{}; // First failing copy. Empty for an invalid frame time.
    std::uint32_t failed = 0;
    explicit operator bool() const noexcept { return error == UpdateError::none; }
    [[nodiscard]] std::string_view message() const noexcept {
        switch (error) {
        case UpdateError::none:
            return {};
        case UpdateError::invalidTime:
            return "Stage update needs finite, nonnegative seconds";
        case UpdateError::invalidPlayer:
            return "Restore this copy's original player or spawn it again";
        case UpdateError::invalidPose:
            return "The pose is invalid. Seek to a good key or play another clip";
        }
        return {};
    }
};

// Texture slot of a material: colour, normal map, occlusion with roughness and metalness, or subsurface
// scattering (render::MaterialLobes::scatterMap).
enum class Map { colour, normal, surface, scatter };

// Where animated copies are posed. On the CPU every vertex is computed and sent each frame.
// On the GPU only the skeleton is sent, which suits crowds. That needs the skinning shader
// (raysynapse_stage_skinning in CMake) and Quality::skinning = stage.skinning() on the device.
enum class Skin { cpu, gpu };

struct Stats {
    std::uint32_t models = 0, objects = 0;
    std::uint32_t draws = 0, drawSlots = 0; // Parts shown, and scene draws held for them.
    std::uint64_t vertexBytes = 0, indexBytes = 0, textureBytes = 0; // In use by loaded models.
    std::uint64_t sceneBytes = 0;                                    // Vertex and index bytes the scene holds.
    std::uint32_t moves = 0; // Times animated storage moved up to make room for other models.
    std::uint32_t simplified = 0; // Parts the last frame drew with fewer triangles. See Stage::detail().
};

// Read-only snapshot of one live object on a stage. Borrowed string_views (modelName,
// clipName) remain valid across other load(), spawn(), move() and remove() calls until the
// owning model is unloaded or the stage is destroyed.
struct ObjectInfo {
    Object object{};
    Model model{};
    std::string_view modelName;
    glm::mat4 world{1};
    bool visible = true;
    bool animated = false;
    bool driven = false;
    int clip = -1;
    std::string_view clipName;
    double clipTime = 0;
};

// One part of a live object: what it is made of and how much of it was drawn. The pointers stay valid until
// the next call that changes the stage.
struct PartInfo {
    std::uint32_t parts = 0;     // Of the model.
    std::uint32_t triangles = 0; // At its finest.
    std::uint32_t drawn = 0;     // In the last frame of the window, at `level`. Equal to `triangles` for an animated copy.
    std::uint32_t level = 0, levels = 0; // Level of detail in the last frame, 0 is the finest, and the number of simpler levels.
    bool clusters = false;       // Drawn as virtual geometry, which selects its own triangles.
    const render::Material* material = nullptr;
    const render::Texture* colour = nullptr; // Null without one, as the next two.
    const render::Texture* normal = nullptr;
    const render::Texture* surface = nullptr; // Roughness and metal.
};

// What Stage::pick() found, in world space.
struct Hit {
    Object object{};        // The copy that was hit.
    std::uint32_t part = 0; // Which of the model's draws, in load order.
    float distance = 0;     // From Ray::origin, in metres.
    glm::vec3 position{0};  // Where the ray meets the surface.
    glm::vec3 normal{0};    // Unit normal of the triangle, facing the ray.
    glm::vec2 uv{0};        // Texture coordinate at that point.
};

class Stage;

// Pass stage.policy() to the device's draw call. It places and colours every copy.
class Policy {
  public:
    inline void begin(const render::FrameView& frame, const render::Frustum&) const;
    inline const glm::mat4& world(const render::Scene&, unsigned id) const;
    inline void configure(unsigned id, const render::Material&, render::DrawStyle& style) const;
    inline std::uint64_t history(const render::Scene& scene, unsigned id) const;

  private:
    friend class Stage;
    explicit Policy(const Stage& owner) : stage(&owner) {}
    // Of the frame being prepared.
    mutable render::ErrorScale scale;
    mutable glm::vec3 eye{0};
    mutable render::Frustum frustum{glm::mat4(1)};
    mutable unsigned picture = 0;
    const Stage* stage;
};

class Stage {
    static constexpr std::uint32_t none = UINT32_MAX;
    using Range = render::SceneEdit::Range;

    // Free ranges inside a region that grows at its end. First fit, joined when returned.
    class Arena {
        std::vector<Range> spare;

      public:
        [[nodiscard]] bool take(std::uint32_t count, std::uint32_t& first) {
            for (auto it = spare.begin(); it != spare.end(); ++it) {
                if (it->count < count)
                    continue;
                first = it->first;
                it->first += count;
                it->count -= count;
                if (!it->count)
                    spare.erase(it);
                return true;
            }
            return false;
        }
        [[nodiscard]] bool fits(std::uint32_t count) const {
            return std::ranges::any_of(spare, [count](Range r) { return r.count >= count; });
        }
        void give(Range r) {
            if (!r.count)
                return;
            auto it = std::ranges::lower_bound(spare, r.first, {}, &Range::first);
            it = spare.insert(it, r);
            if (it + 1 != spare.end() && it->first + it->count == (it + 1)->first) {
                it->count += (it + 1)->count;
                spare.erase(it + 1);
            }
            if (it != spare.begin() && (it - 1)->first + (it - 1)->count == it->first) {
                (it - 1)->count += it->count;
                spare.erase(it);
            }
        }
        void shift(std::uint32_t by) {
            for (auto& r : spare)
                r.first += by;
        }
    };

    struct Part {
        std::uint32_t firstIndex = 0, indexCount = 0, material = 0;
        glm::vec3 minimum{0}, maximum{0};
        std::uint32_t low = UINT32_MAX, high = 0; // Vertices its indices use, found by reshape().
        glm::mat4 rest{1};
        bool placed = false;              // rest is not the identity.
        std::vector<Range> chunks;        // Scene draws holding copies of this part.
        std::vector<std::uint32_t> spare; // Unused draws in those chunks, lowest last.
        // The same for mirrored copies, which draw the model's triangles in the opposite order.
        std::vector<Range> flippedChunks;
        std::vector<std::uint32_t> flippedSpare;
        // Simpler versions from fine to coarse, as scene indices. Those of an animated model count from the start of
        // the triangles of a copy.
        std::vector<render::MeshLevel> simpler;
        std::uint32_t clusters = render::clusters::NONE; // Its mesh in Scene::clusters.
        bool shaped = false;              // Shape keys move it, so it has none.
        // Its streamed images, as numbered by ImageLevels, and their texel density on this part.
        std::vector<std::uint32_t> images;
        float density = 0;
    };
    struct Asset {
        std::uint32_t version = 0;
        bool alive = false;
        std::unique_ptr<std::string> name; // Heap-stable so modelName() views survive assets vector growth.
        std::vector<Part> parts;
        Range vertices, indices, materials; // Static models own vertices and indices.
        Range flipped;                      // Reversed triangles, made for the first mirrored copy.
        std::vector<std::uint32_t> textures; // Scene indices, one for each texture of the model. Counted in shared_.
        std::vector<std::uint32_t> clusters; // Meshes in Scene::clusters.
        std::uint32_t objects = 0;
        // Animated models keep one skeleton and their mesh. Every copy gets its own vertices.
        std::unique_ptr<animation::Rig> rig;
        std::vector<std::uint32_t> triangles, simplerTriangles;
        struct Repaint {
            std::uint32_t material, texture; // Scene indices. Counted in given_.
            Map map;
        };
        std::vector<Repaint> repaints;            // Textures given later with retexture().
        std::vector<render::SkinWeights> weights; // With GPU skinning.
        bool shapes = false;                      // Some shape key moves vertices,
        std::vector<render::SkinRun> shapeRuns;   // namely these.
        std::vector<animation::Limb> limbs;       // Capsules of fitBodyShade().
        // Parts and capsules of the last swing(), reused by later copies with the same parts.
        std::vector<animation::SwingPart> swingParts;
        std::shared_ptr<const animation::SwingSetup> swing;
    };
    struct Look {
        glm::vec3 tint{1};
        float opacity = 1;
        glm::vec3 glow{0};
        bool visible = true;
        std::uint32_t layers = 1, outline = 0;
        bool cutaway = false, weathers = true;
        std::optional<glm::vec4> parameters; // Without them it has those of its material.
    };
    struct Pose {
        animation::Player player;
        Range vertices, indices, draws;
        float restExtent = 1; // GPU only. Largest absolute rest coordinate, at least one.
        bool rested = false; // Time passed while it was hidden, so its last pose is old.
        bool jumped = true;  // New or teleported, so it has no motion history.
        std::shared_ptr<animation::Finish> own; // Of finish(). Runs before the face and the swinging parts.
        std::unique_ptr<animation::Finish> face, swing;
        std::uint32_t actor = none; // With GPU skinning.
        std::vector<float> shaped;  // Shape key weights its rest vertices were made with.
        bool levelled = false;           // Its triangles end with the simpler versions.
        std::vector<glm::mat4> matrices; // Without GPU skinning, those of its last pose when something needs them.
    };
    struct Thing {
        std::uint32_t version = 0;
        bool alive = false;
        std::uint32_t model = none;
        glm::mat4 at{1};
        Look look;
        std::vector<std::uint32_t> slots; // One scene draw for each part of a static model.
        std::vector<std::uint8_t> hidden; // Parts hidden by show(object, part, false). Empty: none.
        std::unique_ptr<Pose> pose;
        bool mirrored = false; // Its transform has a negative determinant, so its triangles are reversed.
    };
    struct Shown {
        glm::vec3 tint{1};
        float opacity = 1;
        glm::vec3 glow{0};
        std::uint32_t on = 0;
        std::uint32_t layers = 1, outline = 0;
        bool cutaway = false, weathers = true;
        std::optional<glm::vec4> parameters;
    };

    // Each stage issues its own identity at construction. Zero is reserved for empty handles.
    static std::uint64_t nextOwner() noexcept {
        static std::atomic<std::uint64_t> counter{0};
        return counter.fetch_add(1, std::memory_order_relaxed) + 1;
    }
    const std::uint64_t owner = nextOwner();
    render::Scene scene_;
    Budget budget_;
    std::optional<render::Skinning> gpu_;
    std::vector<render::Vertex> scratch; // One pending CPU pose or GPU morph, shared across copies.
    std::vector<Asset> assets;
    std::vector<Thing> things;
    std::vector<std::uint32_t> spareAssets, spareThings, posed;
    std::vector<std::pair<float, std::uint32_t>> shadeOrder; // Scratch of bodyShade().
    std::vector<render::shade::Capsule> shadeCapsules;
    // Static models come first and animated copies last, in both vertices and draws: devices
    // treat everything from the start of the animated part as changing every frame.
    Arena fixedVertices, movingVertices, triangles, fixedDraws, movingDraws, materialSlots, textureSlots;
    std::uint32_t firstMovingVertex = none, firstMovingDraw = none;
    // What the policy reads, one entry for each scene draw.
    std::vector<glm::mat4> worlds;
    std::vector<Shown> shown;
    std::vector<std::uint64_t> stamps;
    std::uint64_t stamp = 0;
    // The part whose clusters and simpler versions a scene draw can use. Each animated copy has a pose and its own
    // triangles, from `first` on, and its joints stretch the mesh by `stretch` at most.
    struct Source {
        std::uint32_t model = none, part = 0;
        bool mirrored = false;
        const Pose* pose = nullptr;
        std::uint32_t first = 0;
        float stretch = 1;
    };
    std::vector<Source> sources;
    // Rigid draws keep the world-space inputs to ErrorScale::pixels across cameras.
    // Only the animated tail moves when the stage grows, and it always uses live bounds.
    struct DetailSphere {
        glm::dvec3 center{0};
        double radius = 0, stretch = 1;
    };
    std::vector<DetailSphere> rigidDetail;
    // The part of a model that a scene draw shows, for static and animated copies.
    struct Shows {
        std::uint32_t model = none, part = 0;
    };
    std::vector<Shows> shows;
    mutable detail::ImageLevels images_; // The policy records what the views need.
    mutable std::vector<render::ErrorScale> viewed; // By FrameView::picture, as each was drawn last.
    // Level of each scene draw in the last frame of the window, for the hysteresis. Each render target has
    // levels of its own, so a distant view does not change the window. Shadow pages select by their own texel
    // size, without hysteresis.
    mutable std::vector<std::uint8_t> drawn;
    mutable std::vector<std::vector<std::uint8_t>> drawnBeside; // By FrameView::picture - 1. Empty before it draws.
    mutable unsigned besideSet = 0;                             // The FrameView::pictureSet they belong to.
    mutable std::uint32_t simplified = 0;
    float detailError = 1;

    // Records how large the images of a draw are in this view. Visits each draw once every ImageLevels::ROUND
    // frames.
    void look(std::uint32_t id, const render::ErrorScale& scale, glm::vec3 eye, const render::Frustum& view) const {
        if (images_.empty())
            return;
        images_.looked();
        if ((id + images_.clock()) % detail::ImageLevels::ROUND || shows[id].model == none)
            return;
        const auto& part = assets[shows[id].model].parts[shows[id].part];
        if (part.images.empty())
            return;
        const auto& draw = scene_.draws[id];
        const auto& world = worlds[id];
        const auto texels = float(scale.pixels(world, draw.minimum, draw.maximum, eye) / part.density);
        const glm::vec3 half = .5f * (draw.maximum - draw.minimum);
        const glm::mat3 axes(world);
        const bool inView = view.intersects({glm::vec3(world * glm::vec4(draw.minimum + half, 1)),
                                             glm::abs(axes[0]) * half.x + glm::abs(axes[1]) * half.y + glm::abs(axes[2]) * half.z});
        for (const auto image : part.images)
            images_.ask(image, texels, inView);
    }
    // Memory that streamed images can release for a new model or image in the next sync.
    [[nodiscard]] std::uint64_t spareImageBytes() const {
        return images_.empty() ? 0 : images_.used(textureSupport_) - images_.least(textureSupport_);
    }
    template <class Device> static bool editable(const Device& device) {
        if constexpr (requires { device.editable(); })
            return device.editable();
        return true;
    }
    // `edit` is the rest of Budget::editBytes that is available to them.
    template <class Device> void streamImages(const Device& device, std::uint64_t edit) {
        const auto first = editTextures.size();
        constexpr bool converts = requires(const render::Texture& t) { device.prepareTexture(t); };
        const auto prepare = [&](const render::Texture& image) {
            if constexpr (converts)
                return device.prepareTexture(image);
            else
                return image;
        };
        const auto others = usedTextures - images_.used(textureSupport_);
        detail::ImageLimits limits{budget_.textureBytes - std::min(budget_.textureBytes, others), budget_.editBytes, edit};
        if constexpr (requires { device.limits().texture; })
            if (const auto side = device.limits().texture)
                limits.side = side;
        images_.turn(scene_.textures, limits, textureSupport_, converts, prepare, editTextures);
        // The list can still hold some of them from a refused edit.
        const auto again = std::ranges::remove_if(std::span(editTextures).subspan(first), [&](std::uint32_t id) {
            return std::ranges::find(std::span(editTextures).first(first), id) != std::span(editTextures).first(first).end();
        });
        editTextures.resize(editTextures.size() - again.size());
        countImages();
    }
    // Updates the memory in use by the images of the next edit, at their current levels.
    void countImages() {
        for (std::size_t i = 0; i < editTextures.size(); ++i)
            if (const auto image = std::ranges::find(shared_, editTextures[i], &SharedImage::texture); image != shared_.end()) {
                usedTextures -= image->bytes;
                usedTextures += image->bytes = gpuTextureBytes(scene_.textures[image->texture]);
            }
    }

    // The simpler version a draw can use while its error stays below detailError pixels, or null.
    const render::MeshLevel* simpler(std::uint32_t id, const render::ErrorScale& scale, unsigned picture) const {
        const auto& source = sources[id];
        if (source.model == none || detailError <= 0)
            return nullptr;
        const auto& part = assets[source.model].parts[source.part];
        if (part.simpler.empty())
            return nullptr;
        double unit;
        if (source.pose) {
            const auto& draw = scene_.draws[id];
            unit = source.stretch * scale.pixels(worlds[id], .5f * (draw.minimum + draw.maximum),
                                                  .5f * glm::length(draw.maximum - draw.minimum));
        } else {
            const auto& sphere = rigidDetail[id];
            unit = sphere.stretch * scale.pixels(sphere.center, sphere.radius);
        }
        const auto fits = [&](std::size_t level, double limit) {
            const double error = part.simpler[level].error;
            return error <= 0 || error * unit <= limit;
        };
        std::size_t best = 0;
        while (best < part.simpler.size() && fits(best, detailError))
            ++best;
        // Hysteresis: refine at the limit, coarsen at 75 % of it.
        auto& last = (picture ? drawnBeside[picture - 1] : drawn)[id];
        std::size_t level = std::min<std::size_t>(last, best);
        while (level < best && fits(level, .75 * detailError))
            ++level;
        last = std::uint8_t(level);
        return level ? &part.simpler[level - 1] : nullptr;
    }
    // Changes that the device has not received yet.
    std::vector<Range> editVertices, editIndices, editDraws;
    std::vector<std::uint32_t> editTextures;
    std::uint64_t spawnedSkinBytes = 0;
    bool grown = false;
    std::uint64_t usedVertices = 0, usedIndices = 0, usedTextures = 0;
    std::uint32_t usedDraws = 0, usedMaterials = 0, liveObjects = 0, liveModels = 0, shownDraws = 0, moves = 0;
    // Defaults conservatively to uncompressed GPU bytes until setTextureSupport() or sync()
    // reports hardware BC/ASTC compression, so fallback devices never under-charge budgets.
    render::CompressionSupport textureSupport_{};

    // Images of loaded models. Models that bring the same image share one, so scenery made of a few
    // materials holds each map once.
    struct SharedImage {
        std::uint64_t hash, bytes;   // Of the content, and resolved GPU bytes.
        std::uint32_t texture, uses; // Scene index, and how many model textures point there.
    };
    std::vector<SharedImage> shared_;
    // Images set later with retexture(), shared the same way. Hash 0 marks one that was overwritten in place.
    // It may change every frame, so it is not shared.
    std::vector<SharedImage> given_;

    [[nodiscard]] SharedImage& given(std::uint32_t texture) noexcept { return *std::ranges::find(given_, texture, &SharedImage::texture); }
    // Releases one use. The last one frees the texture.
    void takeBack(std::uint32_t texture) noexcept {
        const auto image = std::ranges::find(given_, texture, &SharedImage::texture);
        if (--image->uses)
            return;
        usedTextures -= image->bytes;
        given_.erase(image);
        scene_.textures[texture] = blank(); // The blank texture makes devices release the image.
        editTextures.push_back(texture);
        textureSlots.give({texture, 1});
    }

    static bool sameImage(const render::Texture& a, const render::Texture& b) noexcept {
        const auto finer = [&] {
            if (!a.finer || !b.finer)
                return !a.finer && !b.finer;
            return a.finer->width == b.finer->width && a.finer->height == b.finer->height && a.finer->source == b.finer->source &&
                   std::ranges::equal(a.finer->away, b.finer->away, [](const auto& x, const auto& y) { return x.at == y.at && x.words == y.words && x.sum == y.sum; });
        };
        return a.width == b.width && a.height == b.height && a.levels == b.levels && a.format == b.format && finer() && a.bytes == b.bytes;
    }
    static std::uint64_t imageHash(const render::Texture& t) noexcept {
        std::uint64_t h = 0xcbf29ce484222325ull ^ t.bytes.size();
        const auto mix = [&](std::uint64_t word) {
            h = (h ^ word) * 0x9e3779b97f4a7c15ull;
            h ^= h >> 32;
        };
        mix(std::uint64_t(t.width) << 32 | t.height);
        mix(std::uint64_t(t.levels) << 32 | std::uint32_t(t.format));
        std::size_t at = 0;
        for (std::uint64_t word; at + sizeof(word) <= t.bytes.size(); at += sizeof(word)) {
            std::memcpy(&word, t.bytes.data() + at, sizeof(word));
            mix(word);
        }
        for (; at < t.bytes.size(); ++at)
            mix(t.bytes[at]);
        return h;
    }
    [[nodiscard]] SharedImage* sharedImage(const render::Texture& t, std::uint64_t hash) noexcept {
        for (auto& image : shared_)
            if (const auto* loaded = image.hash == hash ? images_.loaded(image.texture) : nullptr;
                image.hash == hash && sameImage(loaded ? *loaded : scene_.textures[image.texture], t))
                return &image;
        return nullptr;
    }

    [[nodiscard]] std::uint64_t gpuTextureBytes(const render::Texture& t) const noexcept {
        if (!t.width || !t.height || !t.levels || !render::isKnownFormat(t.format))
            return t.bytes.size();
        const auto target = render::selectTextureFormat(t.format, textureSupport_);
        return render::textureByteSize(target, t.width, t.height, t.levels);
    }

    void recountTextures() noexcept {
        usedTextures = 0;
        for (auto& image : shared_)
            usedTextures += image.bytes = gpuTextureBytes(scene_.textures[image.texture]);
        for (auto& image : given_)
            usedTextures += image.bytes = gpuTextureBytes(scene_.textures[image.texture]);
    }

    friend class Policy;

    template <class T> static void room(std::vector<T>& v, std::size_t more) {
        if (v.capacity() - v.size() < more)
            v.reserve(std::max(v.capacity() * 2, v.size() + more));
    }
    [[noreturn]] static void full(const char* name, const char* what, std::uint64_t limit, std::uint64_t used,
                                  std::uint64_t wanted, std::string_view unit) {
        const auto show = [&](std::uint64_t v) {
            return unit == "MiB" ? std::to_string((v + (1u << 20) - 1) >> 20) : std::to_string(v);
        };
        throw Full(name, std::string("The ") + what + " budget of " + show(limit) + " " + std::string(unit) +
                             " is full: " + show(used) + " in use and " + show(wanted) +
                             " more needed. Remove something or raise Budget::" + name);
    }
    template <class Limit>
    static void fits(const char* name, const char* what, Limit limit, Limit used, std::uint64_t wanted,
                     std::string_view unit) {
        if (wanted > limit - std::min(limit, used))
            full(name, what, limit, used, wanted, unit);
    }
    static render::Texture blank() { return {"free", 1, 1, 1, render::Format::rgba8, {255, 255, 255, 255}}; }

    [[nodiscard]] Asset* find(Model m) {
        return m.owner == owner && m.slot < assets.size() && assets[m.slot].alive && assets[m.slot].version == m.version
                   ? &assets[m.slot]
                   : nullptr;
    }
    [[nodiscard]] const Asset* find(Model m) const { return const_cast<Stage*>(this)->find(m); }
    [[nodiscard]] Thing* find(Object o) {
        return o.owner == owner && o.slot < things.size() && things[o.slot].alive && things[o.slot].version == o.version
                   ? &things[o.slot]
                   : nullptr;
    }
    [[nodiscard]] const Thing* find(Object o) const { return const_cast<Stage*>(this)->find(o); }

    void uniqueTextures() {
        std::ranges::sort(editTextures);
        editTextures.erase(std::unique(editTextures.begin(), editTextures.end()), editTextures.end());
    }
    void touchDraws(Range r) {
        if (r.count)
            editDraws.push_back(r);
    }
    void resizeDraws(std::size_t count) {
        room(scene_.draws, count - scene_.draws.size());
        room(worlds, count - worlds.size());
        const auto hidden = scene_.draws.front();
        scene_.draws.resize(count, hidden);
        worlds.resize(count, glm::mat4(1));
        shown.resize(count);
        stamps.resize(count);
        sources.resize(count);
        shows.resize(count);
        drawn.resize(count);
        for (auto& beside : drawnBeside)
            if (!beside.empty())
                beside.resize(count);
        grown = true;
    }
    void keepVersion(std::uint32_t from, std::uint32_t to) {
        drawn[to] = drawn[from];
        for (auto& beside : drawnBeside)
            if (!beside.empty())
                beside[to] = beside[from];
    }
    void forgetVersion(std::uint32_t id) {
        drawn[id] = 0;
        for (auto& beside : drawnBeside)
            if (!beside.empty())
                beside[id] = 0;
    }
    void clearDraws(Range r) {
        for (auto id = r.first; id < r.first + r.count; ++id) {
            scene_.draws[id] = scene_.draws.front();
            sources[id] = {};
            shows[id] = {};
            shownDraws -= shown[id].on;
            shown[id] = {};
        }
        touchDraws(r);
    }

    // Geometric growth of the room below the animated part, so that it is rarely moved.
    static std::uint32_t growth(std::uint32_t count, std::uint32_t split) {
        return std::max({count, split / 2, std::uint32_t(256)});
    }
    void moveVertices(std::uint32_t by) {
        const auto old = firstMovingVertex, end = std::uint32_t(scene_.vertices.size());
        room(scene_.vertices, by);
        scene_.vertices.resize(end + by);
        std::copy_backward(scene_.vertices.begin() + old, scene_.vertices.begin() + end, scene_.vertices.end());
        for (const auto id : posed) {
            auto& pose = *things[id].pose;
            pose.vertices.first += by;
            for (auto i = pose.indices.first; i < pose.indices.first + pose.indices.count; ++i)
                scene_.indices[i] += by;
            editIndices.push_back(pose.indices);
        }
        movingVertices.shift(by);
        firstMovingVertex = scene_.deform.firstVertex = old + by;
        if (gpu_)
            gpu_->follow(); // The device skins the moved vertices again.
        else
            editVertices.push_back({old + by, end - old});
        fixedVertices.give({old, by});
        grown = true;
        ++moves;
    }
    void moveDraws(std::uint32_t by) {
        const auto old = firstMovingDraw, end = std::uint32_t(scene_.draws.size());
        resizeDraws(end + by);
        for (auto id = end; id-- > old;) {
            scene_.draws[id + by] = scene_.draws[id];
            worlds[id + by] = worlds[id];
            shown[id + by] = shown[id];
            shows[id + by] = shows[id];
            sources[id + by] = sources[id];
            keepVersion(id, id + by);
            stamps[id + by] = ++stamp;
        }
        for (auto id = old; id < old + by; ++id) {
            scene_.draws[id] = scene_.draws.front();
            shown[id] = {};
            shows[id] = {};
            sources[id] = {};
            forgetVersion(id);
        }
        for (const auto id : posed)
            things[id].pose->draws.first += by;
        movingDraws.shift(by);
        firstMovingDraw = scene_.deform.firstDraw = old + by;
        touchDraws({old, end + by - old});
        fixedDraws.give({old, by});
        ++moves;
    }
    std::uint32_t takeFixedVertices(std::uint32_t count) {
        std::uint32_t first = 0;
        if (fixedVertices.take(count, first))
            return first;
        if (firstMovingVertex == none) {
            first = std::uint32_t(scene_.vertices.size());
            room(scene_.vertices, count);
            scene_.vertices.resize(first + count);
            grown = true;
            return first;
        }
        moveVertices(growth(count, firstMovingVertex));
        (void)fixedVertices.take(count, first);
        return first;
    }
    std::uint32_t takeFixedDraws(std::uint32_t count) {
        std::uint32_t first = 0;
        if (fixedDraws.take(count, first))
            return first;
        if (firstMovingDraw == none) {
            first = std::uint32_t(scene_.draws.size());
            resizeDraws(first + count);
            return first;
        }
        moveDraws(growth(count, firstMovingDraw));
        (void)fixedDraws.take(count, first);
        return first;
    }
    template <class T>
    std::uint32_t takeEnd(Arena& arena, std::vector<T>& items, std::uint32_t count, const T& fill) {
        std::uint32_t first = 0;
        if (arena.take(count, first))
            return first;
        first = std::uint32_t(items.size());
        room(items, count);
        items.resize(first + count, fill);
        grown = true;
        return first;
    }

    void show(std::uint32_t id, const Thing& thing, bool part = true) {
        const std::uint32_t on = part && thing.look.visible && thing.look.opacity > 0 ? 1 : 0;
        shownDraws += on;
        shownDraws -= shown[id].on;
        shown[id] = {thing.look.tint, thing.look.opacity, thing.look.glow, on, thing.look.layers, thing.look.outline,
                     thing.look.cutaway, thing.look.weathers, thing.look.parameters};
    }
    void restyle(const Thing& thing) {
        for (std::size_t i = 0; i < thing.slots.size(); ++i)
            show(thing.slots[i], thing, i >= thing.hidden.size() || !thing.hidden[i]);
        if (thing.pose)
            for (auto id = thing.pose->draws.first; id < thing.pose->draws.first + thing.pose->draws.count; ++id)
                show(id, thing);
        if (thing.pose && gpu_) // The device poses only copies that can be seen.
            (void)gpu_->show(thing.pose->actor, thing.look.visible && thing.look.opacity > 0);
    }
    void place(const Thing& thing, bool restart) {
        const auto& asset = assets[thing.model];
        for (std::size_t i = 0; i < thing.slots.size(); ++i) {
            const auto id = thing.slots[i];
            const auto& part = asset.parts[i];
            worlds[id] = part.placed ? thing.at * part.rest : thing.at;
            if (!part.simpler.empty()) {
                // Match ErrorScale's float local sphere and double world transform. A reshape
                // discards the levels. A reused or mirrored slot always passes through place.
                const glm::dvec3 local(.5f * (part.minimum + part.maximum));
                const float radius = .5f * glm::length(part.maximum - part.minimum);
                const double stretch = render::ErrorScale::stretch(worlds[id]);
                rigidDetail[id] = {glm::dvec3(glm::dmat4(worlds[id]) * glm::dvec4(local, 1)), radius * stretch, stretch};
            }
            if (restart)
                stamps[id] = ++stamp;
        }
        if (thing.pose) {
            thing.pose->jumped |= restart;
            for (auto id = thing.pose->draws.first; id < thing.pose->draws.first + thing.pose->draws.count; ++id) {
                worlds[id] = thing.at;
                if (restart)
                    stamps[id] = ++stamp;
            }
        }
    }
    static void checkPlace(const glm::mat4& at) {
        const float d = glm::determinant(glm::mat3(at));
        if (!std::isfinite(d) || std::abs(d) < 1e-30f || !std::isfinite(at[3].x + at[3].y + at[3].z))
            throw std::invalid_argument("An object needs a finite transform that keeps its volume");
    }
    // A transform with a negative determinant shows a mirror image. Its triangles wind the other
    // way on screen, so a mirrored copy draws them in the opposite order to keep its front faces.
    static bool mirrors(const glm::mat4& at) { return glm::determinant(glm::mat3(at)) < 0; }
    // Give a static model the reversed copy of its triangles that mirrored copies share. Counts
    // against Budget::indexBytes. Throws Full before anything changes.
    void flip(Asset& asset) {
        if (asset.flipped.count || !asset.indices.count)
            return;
        const auto count = asset.indices.count;
        fits("indexBytes", "index", budget_.indexBytes, usedIndices, std::uint64_t(count) * sizeof(std::uint32_t), "MiB");
        const auto first = takeEnd(triangles, scene_.indices, count, 0u);
        for (std::uint32_t i = 0; i + 2 < count; i += 3) {
            const auto from = asset.indices.first + i;
            scene_.indices[first + i] = scene_.indices[from];
            scene_.indices[first + i + 1] = scene_.indices[from + 2];
            scene_.indices[first + i + 2] = scene_.indices[from + 1];
        }
        asset.flipped = {first, count};
        editIndices.push_back(asset.flipped);
        usedIndices += std::uint64_t(count) * sizeof(std::uint32_t);
    }
    // A scene draw for one copy of a part. Copies are adjacent, so a device can draw a run of them at once.
    // Mirrored copies have runs of their own.
    std::uint32_t takeSlot(const Asset& asset, Part& part, bool mirrored) {
        auto& spare = mirrored ? part.flippedSpare : part.spare;
        auto& chunks = mirrored ? part.flippedChunks : part.chunks;
        if (spare.empty()) {
            // Run lengths, which grow with the number of copies.
            constexpr std::uint32_t sizes[] = {1, 3, 4, 8, 16};
            const auto count = chunks.size() < std::size(sizes) ? sizes[chunks.size()] : 32u;
            const Range chunk{takeFixedDraws(count), count};
            if (!part.simpler.empty() && rigidDetail.size() < chunk.first + count)
                rigidDetail.resize(chunk.first + count);
            const auto firstIndex = mirrored ? part.firstIndex - asset.indices.first + asset.flipped.first : part.firstIndex;
            for (auto id = chunk.first + count; id-- > chunk.first;) {
                scene_.draws[id] = {0, part.material, firstIndex, part.indexCount, part.minimum, part.maximum};
                sources[id] = {std::uint32_t(&asset - assets.data()), std::uint32_t(&part - asset.parts.data()), mirrored};
                shows[id] = {sources[id].model, sources[id].part};
                forgetVersion(id);
                spare.push_back(id);
            }
            chunks.push_back(chunk);
            touchDraws(chunk);
        }
        const auto id = spare.back();
        spare.pop_back();
        return id;
    }
    // Reverse the triangles of an animated copy in place, after the sign of its determinant changed.
    void turnOver(Pose& pose) {
        pose.jumped = true;
        for (std::uint32_t i = 0; i + 2 < pose.indices.count; i += 3)
            std::swap(scene_.indices[pose.indices.first + i + 1], scene_.indices[pose.indices.first + i + 2]);
        editIndices.push_back(pose.indices);
    }
    static bool finite(const glm::vec3& value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }
    // Largest scale at the position of a copy in the views of the last frame. Infinite before the first one.
    [[nodiscard]] float pixelsPerMetre(const Thing& thing) const {
        if (viewed.empty())
            return std::numeric_limits<float>::infinity();
        const auto& draw = scene_.draws[thing.pose->draws.first];
        const glm::vec3 half = .5f * (draw.maximum - draw.minimum);
        const glm::dvec3 centre(thing.at * glm::vec4(draw.minimum + half, 1));
        const double radius = double(glm::length(half)) * render::ErrorScale::stretch(thing.at);
        double most = 0;
        for (const auto& view : viewed)
            most = std::max(most, view.pixels(centre, radius));
        return float(most);
    }
    // How far the joints stretch the mesh, for the errors of its simpler versions.
    void stretched(const Pose& pose, std::span<const glm::mat4> palette) {
        double most = 0;
        for (const auto& matrix : palette)
            most = std::max(most, render::ErrorScale::stretch(matrix));
        for (auto id = pose.draws.first; id < pose.draws.first + pose.draws.count; ++id)
            sources[id].stretch = float(most);
    }
    // The matrices that its clusters follow.
    [[nodiscard]] std::span<const glm::mat4> matrices(const Pose& pose) const {
        return gpu_ ? gpu_->palette(pose.actor) : std::span<const glm::mat4>(pose.matrices);
    }
    bool skin(Pose& pose, bool restart) {
        // A late overflow can leave a partly written span. Pose in scratch and publish once.
        const auto candidate = std::span(scratch).first(pose.vertices.count);
        if (!pose.player.skin(candidate, true))
            return false;
        for (const auto& v : candidate)
            if (!finite(v.position) || !finite(v.normal) || !finite(glm::vec3(v.tangent)))
                return false;
        auto out = scene_.vertices.begin() + pose.vertices.first;
        for (auto& vertex : candidate) {
            // Previous positions come from this copy, never the prior user of scratch.
            vertex.color = glm::vec4(restart ? vertex.position : out->position, vertex.color.w);
            *out++ = vertex;
        }
        for (auto id = pose.draws.first; id < pose.draws.first + pose.draws.count; ++id) {
            scene_.draws[id].minimum = pose.player.minimum();
            scene_.draws[id].maximum = pose.player.maximum();
        }
        if (!pose.matrices.empty() && pose.player.writePalette(pose.matrices))
            stretched(pose, pose.matrices);
        return true;
    }
    static float extent(std::span<const render::Vertex> rest) {
        float value = 1;
        for (const auto& v : rest) {
            const auto p = glm::abs(v.position);
            value = std::max({value, p.x, p.y, p.z});
        }
        return value;
    }
    // A changed rest mesh and its palette are one publication. Validate both before
    // changing either. Skinning::writePalette commits only if the callback succeeds.
    bool skinOnDevice(const Asset& asset, Pose& pose) {
        const auto weights = pose.player.weights();
        const bool changed = asset.shapes && !std::ranges::equal(weights, pose.shaped);
        if (changed && !animation::morphRest(*asset.rig, pose.player, scratch, asset.shapeRuns))
            return false;
        float reach = pose.restExtent;
        if (changed)
            for (const auto& run : asset.shapeRuns)
                reach = std::max(reach, extent(std::span(scratch).subspan(run.first, run.count)));
        const auto commit = [&](std::span<glm::mat4> out) {
            if (!pose.player.writePalette(out))
                return false;
            // Each bound sums up to four affine terms. Leave room for the squared
            // length of the three-axis rounding pad in Skinning::bounds.
            const float limit = std::sqrt(std::numeric_limits<float>::max()) / (8.f * reach);
            for (const auto& matrix : out)
                for (int c = 0; c < 4; ++c)
                    if (glm::any(glm::greaterThan(glm::abs(glm::vec3(matrix[c])), glm::vec3(limit))))
                        return false;
            if (changed) {
                try {
                    if (!gpu_->reshape(pose.actor, scratch, asset.shapeRuns))
                        return false;
                } catch (const std::invalid_argument&) {
                    return false; // Non-finite rest attributes. reshape has not written anything.
                }
                std::ranges::copy(weights, pose.shaped.begin());
                pose.restExtent = reach;
            }
            stretched(pose, out);
            return true;
        };
        if (!gpu_->writePalette(pose.actor, commit))
            return false;
        const auto box = gpu_->bounds(pose.actor);
        for (auto id = pose.draws.first; id < pose.draws.first + pose.draws.count; ++id) {
            scene_.draws[id].minimum = box.minimum;
            scene_.draws[id].maximum = box.maximum;
        }
        return true;
    }
    void releasePose(Pose& pose) {
        if (gpu_ && pose.actor != none)
            (void)gpu_->remove(pose.actor);
        clearDraws(pose.draws);
        movingDraws.give(pose.draws);
        movingVertices.give(pose.vertices);
        triangles.give(pose.indices);
    }
    void release(Thing& thing) {
        auto& asset = assets[thing.model];
        const auto index = std::uint32_t(&thing - things.data());
        for (std::size_t i = 0; i < thing.slots.size(); ++i) {
            const auto id = thing.slots[i];
            shownDraws -= shown[id].on;
            shown[id].on = 0;
            (thing.mirrored ? asset.parts[i].flippedSpare : asset.parts[i].spare).push_back(id);
        }
        usedDraws -= std::uint32_t(thing.slots.size());
        if (thing.pose) {
            auto& pose = *thing.pose;
            releasePose(pose);
            usedDraws -= pose.draws.count;
            usedVertices -= std::uint64_t(pose.vertices.count) * sizeof(render::Vertex);
            usedIndices -= std::uint64_t(pose.indices.count) * sizeof(std::uint32_t);
            std::erase(posed, index);
        }
        const auto version = thing.version + 1; // Handles to the removed object stop matching.
        thing = Thing{};
        thing.version = version;
        spareThings.push_back(index);
        --asset.objects;
        --liveObjects;
    }

  public:
    explicit Stage(Budget budget = {}, Skin skin = Skin::cpu) : budget_(budget) {
        // Minimal scene for a device that is created before any model arrives: one hidden triangle, one plain
        // material and the fallback maps of the devices. A second device made from the scene then adds no
        // maps that the first one does not have.
        scene_.instanceRuns = true;
        scene_.nodes.push_back({"stage", -1});
        scene_.vertices.resize(3);
        scene_.indices = {0, 1, 2};
        scene_.materials.push_back({.name = "free"});
        scene_.textures.push_back({"white", 1, 1, 1, render::Format::rgba8, {255, 255, 255, 255}});
        scene_.textures.push_back({"flat", 1, 1, 1, render::Format::rgba8, {128, 128, 255, 255}});
        scene_.textures.push_back({render::lobeDirectionName, 1, 1, 1, render::Format::rgba16f, render::lobeDirectionBytes()});
        scene_.draws.push_back({0, 0, 0, 3, glm::vec3(0), glm::vec3(0)});
        worlds.assign(1, glm::mat4(1));
        shown.resize(1);
        stamps.resize(1);
        if (skin == Skin::gpu) {
            gpu_.emplace(scene_);
            scene_.poser = &*gpu_; // A device made without it refuses the scene.
        }
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    // Create devices from this scene. Change it only through the stage.
    [[nodiscard]] render::Scene& scene() noexcept { return scene_; }
    [[nodiscard]] const render::Scene& scene() const noexcept { return scene_; }
    [[nodiscard]] Policy policy() const noexcept { return Policy(*this); }
    // Level of detail: distant models use the simpler versions made by the importer. The surface moves by at
    // most `pixels` on screen, one by default. A shadow page selects its version by the size of its texels,
    // with the same number. Zero always draws every triangle.
    void detail(float pixels) {
        if (!std::isfinite(pixels) || pixels < 0)
            throw std::invalid_argument("Stage::detail takes a finite error of zero pixels or more");
        detailError = pixels;
    }
    [[nodiscard]] float detail() const noexcept { return detailError; }
    // With Skin::gpu, give this to Quality::skinning of every device that draws the scene.
    // Null with Skin::cpu.
    [[nodiscard]] const render::Skinning* skinning() const noexcept { return gpu_ ? &*gpu_ : nullptr; }
    [[nodiscard]] const Budget& budget() const noexcept { return budget_; }
    void budget(const Budget& next) noexcept { budget_ = next; }
    [[nodiscard]] render::CompressionSupport textureSupport() const noexcept { return textureSupport_; }
    void setTextureSupport(render::CompressionSupport support) noexcept {
        if (textureSupport_ == support)
            return;
        textureSupport_ = support;
        images_.reset(scene_.textures, editTextures);
        recountTextures();
    }

    // Reserve storage for models without a skeleton that are loaded later. While animated copies are on the
    // stage, a model that needs more than the free storage moves all of their vertices first, which takes
    // long with many copies. Call this before they are spawned, with the most vertex bytes and parts such
    // models hold at one time. The reservation counts against no budget until a model uses it. Past a budget
    // it throws Full and changes nothing.
    void reserve(std::uint64_t vertexBytes, std::uint32_t draws = 0) {
        fits("vertexBytes", "vertex", budget_.vertexBytes, usedVertices, vertexBytes, "MiB");
        fits("draws", "draw", budget_.draws, usedDraws, draws, "draws");
        if (const auto count = std::uint32_t(vertexBytes / sizeof(render::Vertex))) {
            const auto first = takeFixedVertices(count);
            fixedVertices.give({first, count});
        }
        if (draws) {
            const auto first = takeFixedDraws(draws);
            fixedDraws.give({first, draws});
        }
    }

    // Load a model compiled by the build: a scene pack, or a rigged pack with a skeleton and clips. The bytes
    // are not kept. A file that cannot be read or does not fit a budget throws and leaves the stage as it
    // was. A model that was imported with --stream also needs its other file, from assets::openPages().
    [[nodiscard]] Model load(std::span<const std::byte> pack, std::string name = {},
                             std::shared_ptr<render::clusters::Source> pages = {}) {
        const render::Zone zone("Load a model");
        const auto isRigMagic = [](std::span<const std::byte> bytes) {
            if (bytes.size() < 8)
                return false;
            const auto* chars = reinterpret_cast<const char*>(bytes.data());
            if (std::string_view(chars, 4) != "SKIN")
                return false;
            for (size_t i = 4; i < 8; ++i)
                if (chars[i] < '0' || chars[i] > '9')
                    return false;
            return true;
        };
        render::Scene source;
        if (isRigMagic(pack)) {
            animation::ActorDetail detail;
            auto actor = animation::appendActor(source, pack, {.sourceName = name, .pages = std::move(pages), .detail = &detail});
            source.clusters = std::move(detail.clusters);
            source.levels = std::move(detail.levels);
            source.levelIndices = std::move(detail.levelIndices);
            return admit(std::move(source), std::make_unique<animation::Rig>(std::move(actor.rig)), std::move(name));
        }
        auto scene = assets::loadScene(pack, {.sourceName = name, .pages = std::move(pages)});
        return admit(std::move(scene), nullptr, std::move(name));
    }
    // Load a mesh made in code, for example with render::MeshBuilder. It must not deform.
    [[nodiscard]] Model load(render::Scene&& mesh, std::string name = {}) {
        const render::Zone zone("Load a model");
        if (mesh.deform.firstDraw != UINT32_MAX || mesh.deform.firstVertex != UINT32_MAX)
            throw std::invalid_argument("Load an animated model from its rigged pack");
        render::checkTopology(mesh);
        render::checkLevels(mesh);
        for (const auto index : mesh.indices)
            if (index >= mesh.vertices.size())
                throw std::invalid_argument("The mesh has an index outside its vertices");
        for (const auto& m : mesh.materials) {
            for (const int map : {m.albedo, m.normal, m.orm})
                if (map < -1 || (map >= 0 && std::size_t(map) >= mesh.textures.size()))
                    throw std::invalid_argument("The mesh has a material without its texture");
            for (const int map : m.lobes.maps())
                if (map < -1 || (map >= 0 && std::size_t(map) >= mesh.textures.size()))
                    throw std::invalid_argument("Material '" + m.name + "': a MaterialLobes map is not a mesh texture");
        }
        return admit(std::move(mesh), nullptr, std::move(name));
    }

  private:
    // Streamed images of a material, and their texel density on these triangles.
    void measureImages(Part& part, const render::Material& material, std::span<const render::Vertex> vertices,
                       std::span<const std::uint32_t> indices) const {
        const auto add = [&](int map) {
            const auto id = map < 0 ? detail::ImageLevels::NONE : images_.find(std::uint32_t(map));
            if (id == detail::ImageLevels::NONE || std::ranges::find(part.images, id) != part.images.end())
                return;
            if (part.images.empty()) {
                const auto& finer = *scene_.textures[std::size_t(map)].finer;
                part.density = detail::texelDensity(vertices, indices, float(finer.width) / float(finer.height));
            }
            part.images.push_back(id);
        };
        for (const int map : {material.albedo, material.normal, material.orm})
            add(map);
        if (!(part.density > 0))
            part.images.clear(); // All vertices sample the same texel.
    }
    Model admit(render::Scene&& source, std::unique_ptr<animation::Rig> rig, std::string name) {
        // Stage compares, shares and sometimes edits image bytes. Do this before
        // changing any handles so a failed read leaves the existing scene intact.
        for (auto& texture : source.textures)
            if (texture.source) texture.materialize();
        const bool animated = rig != nullptr;
        Asset next;
        next.name = std::make_unique<std::string>(std::move(name));
        next.rig = std::move(rig);
        if (!animated)
            source.updateWorld();
        if (source.draws.empty() || source.materials.empty())
            throw std::runtime_error("The model has nothing to draw");
        // An image another model already brought, or the same one twice in this model, counts once.
        std::vector<std::uint64_t> hashes;
        std::uint64_t images = 0;
        for (std::size_t i = 0; i < source.textures.size(); ++i) {
            hashes.push_back(imageHash(source.textures[i]));
            bool fresh = !sharedImage(source.textures[i], hashes[i]);
            for (std::size_t k = 0; k < i && fresh; ++k)
                fresh = hashes[k] != hashes[i] || !sameImage(source.textures[k], source.textures[i]);
            if (fresh)
                images += gpuTextureBytes(source.textures[i]);
        }
        const std::uint64_t vertexBytes = animated ? 0 : source.vertices.size() * sizeof(render::Vertex);
        std::uint64_t indexBytes = animated ? 0 : source.indices.size() * sizeof(std::uint32_t);
        // Simpler versions are optional: without room for them the model draws at full detail.
        const std::uint64_t levelBytes = animated ? 0 : source.levelIndices.size() * sizeof(std::uint32_t);
        const bool levels = levelBytes && usedIndices + indexBytes + levelBytes <= budget_.indexBytes &&
                            source.indices.size() + source.levelIndices.size() <= UINT32_MAX;
        if (levels)
            indexBytes += levelBytes;
        fits("vertexBytes", "vertex", budget_.vertexBytes, usedVertices, vertexBytes, "MiB");
        fits("indexBytes", "index", budget_.indexBytes, usedIndices, indexBytes, "MiB");
        fits("textureBytes", "texture", budget_.textureBytes, usedTextures - spareImageBytes(), images, "MiB");
        fits("materials", "material", budget_.materials, usedMaterials, source.materials.size(), "materials");

        // From here on only an allocation can fail.
        next.materials = {takeEnd(materialSlots, scene_.materials, std::uint32_t(source.materials.size()), {}),
                          std::uint32_t(source.materials.size())};
        next.textures.reserve(source.textures.size());
        for (std::size_t i = 0; i < source.textures.size(); ++i) {
            auto* image = sharedImage(source.textures[i], hashes[i]);
            if (!image) {
                const auto bytes = gpuTextureBytes(source.textures[i]);
                const auto slot = takeEnd(textureSlots, scene_.textures, 1, blank());
                scene_.textures[slot] = std::move(source.textures[i]);
                editTextures.push_back(slot);
                (void)images_.add(slot, scene_.textures[slot]);
                image = &shared_.emplace_back(SharedImage{hashes[i], bytes, slot, 0});
            }
            ++image->uses;
            next.textures.push_back(image->texture);
        }
        for (std::uint32_t i = 0; i < next.materials.count; ++i) {
            auto material = std::move(source.materials[i]);
            for (auto* map : {&material.albedo, &material.normal, &material.orm})
                if (*map >= 0)
                    *map = int(next.textures[std::size_t(*map)]);
            for (auto* map : material.lobes.mapSlots())
                if (*map >= 0)
                    *map = int(next.textures[std::size_t(*map)]);
            scene_.materials[next.materials.first + i] = std::move(material);
        }
        next.parts.resize(source.draws.size());
        if (!images_.empty())
            for (std::size_t i = 0; i < source.draws.size(); ++i) {
                const auto& draw = source.draws[i];
                measureImages(next.parts[i], scene_.materials[next.materials.first + draw.material],
                              animated ? std::span<const render::Vertex>(next.rig->vertices) : source.vertices,
                              std::span(source.indices).subspan(draw.firstIndex, draw.indexCount));
            }
        std::uint32_t firstIndex = 0;
        if (animated) {
            next.triangles = std::move(source.indices);
            next.simplerTriangles = std::move(source.levelIndices); // Each copy stores its own, see spawn().
            if (gpu_)
                next.weights = animation::skinWeights(*next.rig);
            next.shapeRuns = animation::morphRuns(*next.rig);
            next.shapes = !next.shapeRuns.empty();
        } else {
            next.vertices = {takeFixedVertices(std::uint32_t(source.vertices.size())),
                             std::uint32_t(source.vertices.size())};
            std::ranges::copy(source.vertices, scene_.vertices.begin() + next.vertices.first);
            if (levels)
                source.indices.insert(source.indices.end(), source.levelIndices.begin(), source.levelIndices.end());
            next.indices.count = std::uint32_t(source.indices.size());
            next.indices.first = firstIndex = takeEnd(triangles, scene_.indices, next.indices.count, 0u);
            for (std::uint32_t i = 0; i < next.indices.count; ++i)
                scene_.indices[firstIndex + i] = source.indices[i] + next.vertices.first;
            editVertices.push_back(next.vertices);
            editIndices.push_back(next.indices);
        }
        for (std::size_t i = 0; i < source.draws.size(); ++i) {
            const auto& draw = source.draws[i];
            auto& part = next.parts[i];
            part.firstIndex = draw.firstIndex + firstIndex;
            part.indexCount = draw.indexCount;
            part.material = draw.material + next.materials.first;
            part.minimum = draw.minimum;
            part.maximum = draw.maximum;
            if (!animated) {
                part.rest = source.nodes[draw.node].world;
                part.placed = part.rest != glm::mat4(1);
            }
        }
        if (levels || !next.simplerTriangles.empty()) {
            const auto first = animated ? std::uint32_t(next.triangles.size())
                                        : firstIndex + std::uint32_t(source.indices.size() - source.levelIndices.size());
            for (const auto& level : source.levels)
                if (auto& simpler = next.parts[level.draw].simpler; simpler.size() < UINT8_MAX)
                    simpler.push_back({first + level.firstIndex, level.indexCount, level.error});
        }
        if (!source.clusters.empty()) {
            std::vector<std::uint32_t> places(source.clusters.meshes.size(), render::clusters::NONE);
            auto& meshes = scene_.clusters.meshes;
            for (std::size_t i = 0; i < next.parts.size(); ++i) {
                const auto mesh = source.clusters.draws[i];
                if (mesh == render::clusters::NONE)
                    continue;
                if (places[mesh] == render::clusters::NONE) {
                    const auto gap = std::ranges::find(meshes, nullptr);
                    places[mesh] = std::uint32_t(gap - meshes.begin());
                    if (gap == meshes.end())
                        meshes.emplace_back();
                    meshes[places[mesh]] = std::move(source.clusters.meshes[mesh]);
                    next.clusters.push_back(places[mesh]);
                }
                next.parts[i].clusters = places[mesh];
            }
        }
        if (animated && !next.simplerTriangles.empty() && next.shapes) {
            std::vector<bool> moved(next.rig->vertices.size());
            for (const auto& shape : next.rig->morphs)
                for (const auto& delta : shape.deltas)
                    moved[delta.vertex] = true;
            for (auto& part : next.parts)
                part.shaped = part.clusters == render::clusters::NONE &&
                              std::ranges::any_of(std::span(next.triangles).subspan(part.firstIndex, part.indexCount), [&](auto v) { return moved[v]; });
        }
        usedVertices += vertexBytes;
        usedIndices += indexBytes;
        usedTextures += images;
        usedMaterials += next.materials.count;
        std::uint32_t slot = 0;
        if (spareAssets.empty()) {
            slot = std::uint32_t(assets.size());
            assets.emplace_back();
        } else {
            slot = spareAssets.back();
            spareAssets.pop_back();
        }
        next.version = assets[slot].version;
        next.alive = true;
        assets[slot] = std::move(next);
        ++liveModels;
        return {slot, assets[slot].version, owner};
    }

  public:
    // Remove a model, every copy of it and what they stored. Returns false for a model that
    // is already gone.
    bool unload(Model model) {
        auto* asset = find(model);
        if (!asset)
            return false;
        for (auto& thing : things)
            if (thing.alive && thing.model == model.slot)
                release(thing);
        for (auto& part : asset->parts)
            for (const auto* chunks : {&part.chunks, &part.flippedChunks})
                for (const auto chunk : *chunks) {
                    clearDraws(chunk);
                    fixedDraws.give(chunk);
                }
        for (const auto slot : asset->textures) {
            const auto image = std::ranges::find(shared_, slot, &SharedImage::texture);
            if (--image->uses)
                continue; // Another model still shows it.
            usedTextures -= image->bytes;
            shared_.erase(image);
            images_.remove(slot);
            scene_.textures[slot] = blank(); // The blank texture makes devices release the image.
            editTextures.push_back(slot);
            textureSlots.give({slot, 1});
        }
        for (const auto& paint : asset->repaints)
            takeBack(paint.texture);
        for (auto i = asset->materials.first; i < asset->materials.first + asset->materials.count; ++i)
            scene_.materials[i] = {.name = "free"};
        for (const auto mesh : asset->clusters)
            scene_.clusters.meshes[mesh].reset(); // Devices release its storage when the entry is empty.
        fixedVertices.give(asset->vertices);
        triangles.give(asset->indices);
        triangles.give(asset->flipped);
        materialSlots.give(asset->materials);
        usedVertices -= std::uint64_t(asset->vertices.count) * sizeof(render::Vertex);
        usedIndices -= std::uint64_t(asset->indices.count + asset->flipped.count) * sizeof(std::uint32_t);
        usedMaterials -= asset->materials.count;
        const auto version = asset->version + 1;
        *asset = Asset{};
        asset->version = version;
        spareAssets.push_back(model.slot);
        --liveModels;
        return true;
    }

    // Add a copy of a model. Copies of a static model share its mesh and are drawn together.
    // Every animated copy has its own skeleton pose and vertices.
    [[nodiscard]] Object spawn(Model model, const glm::mat4& at = glm::mat4(1)) {
        auto* asset = find(model);
        if (!asset)
            throw std::invalid_argument("Load the model on this stage before spawning it");
        checkPlace(at);
        const auto parts = std::uint32_t(asset->parts.size());
        fits("draws", "draw", budget_.draws, usedDraws, parts, "draws");
        Thing thing;
        thing.alive = true;
        thing.model = model.slot;
        thing.at = at;
        thing.mirrored = mirrors(at);
        if (thing.mirrored && !asset->rig)
            flip(*asset);
        const std::uint32_t slot = spareThings.empty() ? std::uint32_t(things.size()) : spareThings.back();
        if (asset->rig) {
            const auto vertices = std::uint32_t(asset->rig->vertices.size());
            auto indices = std::uint32_t(asset->triangles.size());
            const std::uint64_t vertexBytes = std::uint64_t(vertices) * sizeof(render::Vertex);
            std::uint64_t indexBytes = std::uint64_t(indices) * sizeof(std::uint32_t);
            fits("vertexBytes", "vertex", budget_.vertexBytes, usedVertices, vertexBytes, "MiB");
            fits("indexBytes", "index", budget_.indexBytes, usedIndices, indexBytes, "MiB");
            if (gpu_) {
                const auto limit = std::min<std::size_t>(budget_.gpuVertices, render::Skinning::MAX_VERTICES);
                const auto tail = firstMovingVertex == none ? 0 : scene_.vertices.size() - firstMovingVertex;
                if (vertices > limit - std::min(limit, tail) && !movingVertices.fits(vertices))
                    throw Full("gpuVertices", "The GPU skinning tail cannot grow past " +
                                                  std::to_string(limit) + " vertices (Budget::gpuVertices, " +
                                                  std::to_string(render::Skinning::MAX_VERTICES) +
                                                  " maximum). Free a contiguous range or pose on the CPU");
            }
            auto pose = std::make_unique<Pose>();
            if (!pose->player.bind(*asset->rig))
                throw std::runtime_error("The skeleton of " + *asset->name + " cannot be played");
            if (!asset->rig->clips.empty())
                (void)pose->player.play(0);
            if (gpu_) {
                pose->restExtent = extent(asset->rig->vertices);
                if (asset->shapes)
                    scratch.reserve(vertices);
            } else if (scratch.size() < vertices) {
                scratch.resize(vertices);
            }
            if (firstMovingVertex == none) {
                firstMovingVertex = scene_.deform.firstVertex = std::uint32_t(scene_.vertices.size());
                scene_.packedMotion = true;
                firstMovingDraw = scene_.deform.firstDraw = std::uint32_t(scene_.draws.size());
            }
            // Optional, as for a static model.
            const std::uint64_t levelBytes = asset->simplerTriangles.size() * sizeof(std::uint32_t);
            if (levelBytes && usedIndices + indexBytes + levelBytes <= budget_.indexBytes &&
                indices + asset->simplerTriangles.size() <= UINT32_MAX) {
                pose->levelled = true;
                indices += std::uint32_t(asset->simplerTriangles.size());
                indexBytes += levelBytes;
            }
            if (!gpu_ && (pose->levelled || !asset->clusters.empty()))
                pose->matrices.resize(asset->rig->bindings.size());
            pose->vertices = {takeEnd(movingVertices, scene_.vertices, vertices, render::Vertex{}), vertices};
            pose->indices = {takeEnd(triangles, scene_.indices, indices, 0u), indices};
            pose->draws.count = parts;
            if (!movingDraws.take(parts, pose->draws.first)) {
                pose->draws.first = std::uint32_t(scene_.draws.size());
                resizeDraws(pose->draws.first + parts);
            }
            auto index = scene_.indices.begin() + pose->indices.first;
            for (const auto i : asset->triangles)
                *index++ = i + pose->vertices.first;
            for (const auto i : pose->levelled ? std::span(asset->simplerTriangles) : std::span<const std::uint32_t>())
                *index++ = i + pose->vertices.first;
            if (thing.mirrored)
                for (std::uint32_t i = 0; i + 2 < indices; i += 3)
                    std::swap(scene_.indices[pose->indices.first + i + 1], scene_.indices[pose->indices.first + i + 2]);
            for (std::uint32_t i = 0; i < parts; ++i) {
                const auto& part = asset->parts[i];
                scene_.draws[pose->draws.first + i] = {0, part.material, part.firstIndex + pose->indices.first,
                                                       part.indexCount, part.minimum, part.maximum};
                shows[pose->draws.first + i] = {model.slot, i};
                if (!part.simpler.empty() || part.clusters != render::clusters::NONE || part.shaped)
                    sources[pose->draws.first + i] = {model.slot, i, thing.mirrored, pose.get(), pose->indices.first};
                forgetVersion(pose->draws.first + i);
            }
            if (gpu_) {
                std::ranges::copy(asset->rig->vertices, scene_.vertices.begin() + pose->vertices.first);
                pose->shaped.assign(asset->rig->morphs.size(), 0.f);
                try {
                    pose->actor = std::uint32_t(
                        gpu_->add(animation::skinActor(*asset->rig, asset->weights, pose->vertices.first)));
                } catch (...) {
                    releasePose(*pose);
                    throw;
                }
                // A new actor has no earlier pose, so it starts without motion.
                if (!skinOnDevice(*asset, *pose)) {
                    releasePose(*pose);
                    throw std::runtime_error("The animation of " + *asset->name + " cannot be played");
                }
                // The device reads both streams at draw time. Charge them to the spawn batch.
                spawnedSkinBytes += vertexBytes + std::uint64_t(vertices) * sizeof(render::SkinInfluence);
            } else if (!skin(*pose, true)) {
                releasePose(*pose);
                throw std::runtime_error("The animation of " + *asset->name + " cannot be played");
            } else {
                editVertices.push_back(pose->vertices);
            }
            editIndices.push_back(pose->indices);
            touchDraws(pose->draws);
            usedVertices += vertexBytes;
            usedIndices += indexBytes;
            thing.pose = std::move(pose);
            posed.push_back(slot);
        } else {
            thing.slots.reserve(parts);
            for (auto& part : asset->parts)
                thing.slots.push_back(takeSlot(*asset, part, thing.mirrored));
        }
        usedDraws += parts;
        for (const auto& part : asset->parts)
            for (const auto image : part.images)
                images_.worn(image);
        if (slot == things.size())
            things.emplace_back();
        else
            spareThings.pop_back();
        thing.version = things[slot].version;
        things[slot] = std::move(thing);
        place(things[slot], true);
        restyle(things[slot]);
        ++asset->objects;
        ++liveObjects;
        return {slot, things[slot].version, owner};
    }

    // Every call below returns false, and does nothing, for an object that was removed.
    bool remove(Object object) {
        auto* thing = find(object);
        if (!thing)
            return false;
        release(*thing);
        return true;
    }
    [[nodiscard]] bool alive(Object object) const noexcept { return find(object) != nullptr; }
    [[nodiscard]] bool loaded(Model model) const noexcept { return find(model) != nullptr; }
    [[nodiscard]] bool visible(Object object) const noexcept {
        const auto* thing = find(object);
        return thing != nullptr && thing->look.visible && thing->look.opacity > 0;
    }
    [[nodiscard]] Model modelOf(Object object) const noexcept {
        const auto* thing = find(object);
        return thing ? Model{thing->model, assets[thing->model].version, owner} : Model{};
    }
    // Returned string_views remain valid across other load(), spawn(), move() and remove()
    // calls until the owning model is unloaded or this stage is destroyed. Empty on stale or
    // foreign handles.
    [[nodiscard]] std::string_view modelName(Model model) const noexcept {
        const auto* asset = find(model);
        return asset && asset->name ? std::string_view(*asset->name) : std::string_view{};
    }
    [[nodiscard]] std::string_view clipName(Model model, int clip) const noexcept {
        const auto* asset = find(model);
        if (asset && asset->rig && clip >= 0 && std::size_t(clip) < asset->rig->clips.size())
            return asset->rig->clips[std::size_t(clip)].name;
        return {};
    }
    // Snapshot every live object on the stage in slot order. Allocates only when called.
    // Borrowed string_views stay valid until each object's owning model is unloaded or the stage
    // is destroyed.
    [[nodiscard]] std::vector<ObjectInfo> objects() const {
        std::vector<ObjectInfo> out;
        out.reserve(liveObjects);
        for (std::uint32_t slot = 0; slot < things.size(); ++slot)
            if (things[slot].alive)
                out.push_back(infoOf(slot));
        return out;
    }
    // The same for one object. Empty for a stale or foreign handle.
    [[nodiscard]] std::optional<ObjectInfo> info(Object object) const {
        return find(object) ? std::optional(infoOf(object.slot)) : std::nullopt;
    }
    // One part of an object, for example Hit::part. Empty for a stale handle or a part that it does not have.
    [[nodiscard]] std::optional<PartInfo> part(Object object, std::uint32_t number) const {
        const auto* thing = find(object);
        if (!thing || number >= assets[thing->model].parts.size())
            return std::nullopt;
        const auto& source = assets[thing->model].parts[number];
        const auto id = thing->pose ? thing->pose->draws.first + number : thing->slots[number];
        PartInfo out;
        out.parts = std::uint32_t(assets[thing->model].parts.size());
        out.triangles = out.drawn = source.indexCount / 3;
        out.clusters = source.clusters != render::clusters::NONE;
        out.levels = std::uint32_t(source.simpler.size());
        if (!thing->pose && detailError > 0 && drawn[id] && drawn[id] <= source.simpler.size())
            out.level = drawn[id], out.drawn = source.simpler[out.level - 1].indexCount / 3;
        const auto& material = scene_.materials[scene_.draws[id].material];
        const auto image = [&](int texture) { return texture < 0 ? nullptr : &scene_.textures[std::size_t(texture)]; };
        out.material = &material;
        out.colour = image(material.albedo), out.normal = image(material.normal), out.surface = image(material.orm);
        return out;
    }

    // A teleport draws no motion blur or reprojection across the jump.
    bool move(Object object, const glm::mat4& at, Motion motion = Motion::continuous) {
        auto* thing = find(object);
        if (!thing)
            return false;
        checkPlace(at);
        if (const bool mirrored = mirrors(at); mirrored != thing->mirrored) {
            // The sign of the determinant changed: reverse the triangles and restart the motion history.
            auto& asset = assets[thing->model];
            if (thing->pose) {
                turnOver(*thing->pose);
            } else {
                if (mirrored)
                    flip(asset); // Throws Full before anything changed.
                for (std::size_t i = 0; i < thing->slots.size(); ++i) {
                    auto& part = asset.parts[i];
                    const auto old = thing->slots[i];
                    shownDraws -= shown[old].on;
                    shown[old].on = 0;
                    (thing->mirrored ? part.flippedSpare : part.spare).push_back(old);
                    thing->slots[i] = takeSlot(asset, part, mirrored);
                }
            }
            thing->mirrored = mirrored;
            thing->at = at;
            place(*thing, true);
            restyle(*thing);
            return true;
        }
        thing->at = at;
        place(*thing, motion == Motion::teleport);
        return true;
    }
    [[nodiscard]] glm::mat4 where(Object object) const {
        const auto* thing = find(object);
        return thing ? thing->at : glm::mat4(1);
    }
    // Multiplies the model's colour. {1, 1, 1} shows it as authored. Each channel is limited to 0 to 1, because a larger
    // factor could reflect more light than arrives. glow() adds light.
    bool tint(Object object, glm::vec3 colour) {
        auto* thing = find(object);
        if (!thing)
            return false;
        thing->look.tint = glm::clamp(colour, glm::vec3(0), glm::vec3(1));
        restyle(*thing);
        return true;
    }
    // Added light, in the units of Material::emissive.
    bool glow(Object object, glm::vec3 light) {
        auto* thing = find(object);
        if (!thing)
            return false;
        thing->look.glow = glm::max(light, glm::vec3(0));
        restyle(*thing);
        return true;
    }
    // Light layers it is in, one bit for each of 16. A light reaches it when they share a bit with
    // render::lights::Light::layers or gpu::Lighting::layers. Every copy starts in the first layer,
    // which is 1. Throws std::invalid_argument for a higher bit. See docs/many-lights.md.
    bool layers(Object object, std::uint32_t mask) {
        if (mask > render::lights::LAYERS)
            throw std::invalid_argument("Stage::layers takes the lowest 16 bits");
        auto* thing = find(object);
        if (!thing)
            return false;
        thing->look.layers = mask;
        restyle(*thing);
        return true;
    }
    // Which of gpu::Effects::outlines it shows, from 1 to 7. 0 is none. Throws std::invalid_argument
    // for a higher number. See docs/outlines.md.
    bool outline(Object object, std::uint32_t number) {
        if (number > render::OUTLINES)
            throw std::invalid_argument("Stage::outline takes a number from 0 to " + std::to_string(render::OUTLINES));
        auto* thing = find(object);
        if (!thing)
            return false;
        thing->look.outline = number;
        restyle(*thing);
        return true;
    }
    // Whether it is cut open where it hides one of gpu::Effects::cutaways from the camera, for example a
    // roof. Its shadow stays whole. The setting stays until it is changed. See docs/cutaways.md.
    bool cutaway(Object object, bool opens) {
        auto* thing = find(object);
        if (!thing)
            return false;
        thing->look.cutaway = opens;
        restyle(*thing);
        return true;
    }
    // Whether gpu::Effects::weather makes it wet and covers it with snow. True by default. Surfaces below a
    // roof are sheltered automatically. Clear it for an object indoors and for water. See
    // docs/rain-and-snow.md.
    bool weathers(Object object, bool takes) {
        auto* thing = find(object);
        if (!thing)
            return false;
        thing->look.weathers = takes;
        restyle(*thing);
        return true;
    }
    // Four values that a custom surface shader reads, for this copy alone, for example the progress of a
    // dissolve. Every copy starts with Material::parameters, and std::nullopt goes back to them. See
    // docs/shaders.md.
    bool parameters(Object object, std::optional<glm::vec4> numbers) {
        auto* thing = find(object);
        if (!thing)
            return false;
        thing->look.parameters = numbers;
        restyle(*thing);
        return true;
    }
    // 1 is solid and 0 is hidden. Anything between is drawn blended and casts no shadow.
    bool opacity(Object object, float value) {
        auto* thing = find(object);
        if (!thing)
            return false;
        thing->look.opacity = std::clamp(value, 0.f, 1.f);
        restyle(*thing);
        return true;
    }
    bool show(Object object, bool visible) {
        auto* thing = find(object);
        if (!thing)
            return false;
        thing->look.visible = visible;
        restyle(*thing);
        return true;
    }
    // Hide or show one part of a copy of a static model, in the order of the model's draws,
    // for example a terrain chunk that is not drawn. The copy's own show() still applies.
    // False for a copy that is gone, an animated copy or a part it does not have.
    bool show(Object object, std::uint32_t part, bool visible) {
        auto* thing = find(object);
        if (!thing || part >= thing->slots.size())
            return false;
        if (thing->hidden.empty())
            thing->hidden.assign(thing->slots.size(), 0);
        thing->hidden[part] = visible ? 0 : 1;
        show(thing->slots[part], *thing, visible);
        return true;
    }

    // Write new vertices into a static model in place, for geometry the game rebuilds during
    // play, such as terrain chunks. `first` counts from the model's first vertex. Indices,
    // materials and the vertex count stay. Each part that uses a written vertex gets bounds
    // that enclose its vertices again, and every copy shows the new shape after the next sync,
    // which sends the vertices and restarts the parts' motion history and cached shadows.
    // The vertices are copied. Costs 64 bytes a vertex in the next sync. False for a model
    // that is gone. Throws std::invalid_argument for an animated model, a range outside the
    // model or a vertex that is not finite, before anything changes.
    bool reshape(Model model, std::uint32_t first, std::span<const render::Vertex> vertices) {
        auto* asset = find(model);
        if (!asset)
            return false;
        if (asset->rig)
            throw std::invalid_argument("Stage::reshape takes a static model. " + *asset->name + " is animated");
        if (first > asset->vertices.count || vertices.size() > asset->vertices.count - first)
            throw std::invalid_argument("Stage::reshape range lies outside the " +
                                        std::to_string(asset->vertices.count) + " vertices of " + *asset->name);
        for (const auto& v : vertices)
            if (!finite(v.position) || !finite(v.normal) || !finite(glm::vec3(v.tangent)) || !std::isfinite(v.tangent.w) ||
                !std::isfinite(v.uv.x) || !std::isfinite(v.uv.y))
                throw std::invalid_argument("Stage::reshape vertices of " + *asset->name + " must be finite");
        if (vertices.empty())
            return true;
        const auto begin = asset->vertices.first + first, end = begin + std::uint32_t(vertices.size());
        std::ranges::copy(vertices, scene_.vertices.begin() + begin);
        editVertices.push_back({begin, std::uint32_t(vertices.size())});
        for (auto& part : asset->parts) {
            part.simpler.clear(); // Their error was measured on the old shape.
            part.clusters = render::clusters::NONE;
            const auto indices = std::span(scene_.indices).subspan(part.firstIndex, part.indexCount);
            if (part.low == UINT32_MAX)
                for (const auto i : indices) {
                    part.low = std::min(part.low, i);
                    part.high = std::max(part.high, i);
                }
            if (part.high < begin || part.low >= end)
                continue;
            glm::vec3 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
            for (const auto i : indices) {
                low = glm::min(low, scene_.vertices[i].position);
                high = glm::max(high, scene_.vertices[i].position);
            }
            part.minimum = low;
            part.maximum = high;
            for (const auto* chunks : {&part.chunks, &part.flippedChunks})
                for (const auto chunk : *chunks) {
                    for (auto id = chunk.first; id < chunk.first + chunk.count; ++id) {
                        scene_.draws[id].minimum = low;
                        scene_.draws[id].maximum = high;
                    }
                    touchDraws(chunk);
                }
        }
        return true;
    }

    // The materials of a model, shared by all its copies. Change values freely. Keep the
    // three map indices as they are.
    [[nodiscard]] std::span<render::Material> materials(Model model) {
        const auto* asset = find(model);
        return asset ? std::span(scene_.materials).subspan(asset->materials.first, asset->materials.count)
                     : std::span<render::Material>{};
    }
    [[nodiscard]] render::Material* material(Model model, std::string_view name) {
        for (auto& m : materials(model))
            if (m.name == name)
                return &m;
        return nullptr;
    }

    // Give one material of a model another texture at run time. Every copy of the model shows it after the
    // next sync, and the model keeps it until it is unloaded or the map is replaced again. Models that get
    // the same image share one. Use an sRGB image for Map::colour and a linear one for the others.
    // Map::scatter needs lobes.scatter above 0 first. An image that cannot be used throws
    // std::invalid_argument and a full texture budget throws Full. Neither changes anything. False for a
    // model that is gone or a material it does not have.
    bool retexture(Model model, std::string_view material, render::Texture&& image, Map map = Map::colour) {
        auto* asset = find(model);
        if (!asset)
            return false;
        std::uint32_t index = none;
        for (auto i = asset->materials.first; i < asset->materials.first + asset->materials.count && index == none; ++i)
            if (scene_.materials[i].name == material)
                index = i;
        if (index == none)
            return false;
        (void)render::map_detail::charge(image); // Checks the size, the format and the mip bytes.
        const bool srgb = render::isSrgbFormat(image.format);
        if (srgb != (map == Map::colour))
            throw std::invalid_argument("Use an sRGB image for the colour and a linear one for the other maps");
        if (map == Map::scatter && !(scene_.materials[index].lobes.scatter > 0))
            throw std::invalid_argument("Material '" + std::string(material) + "': set lobes.scatter before its scatter map");
        const auto known = std::ranges::find_if(
            asset->repaints, [&](const auto& paint) { return paint.material == index && paint.map == map; });
        const bool again = known != asset->repaints.end();
        // Overwrite a texture that only this material uses. Otherwise share an equal image or add a new one.
        if (auto* own = again ? &given(known->texture) : nullptr; own && own->uses == 1) {
            const auto bytes = gpuTextureBytes(image);
            fits("textureBytes", "texture", budget_.textureBytes, usedTextures - own->bytes - spareImageBytes(), bytes, "MiB");
            scene_.textures[own->texture] = std::move(image);
            editTextures.push_back(own->texture);
            usedTextures += bytes - own->bytes;
            own->bytes = bytes;
            own->hash = 0;
        } else {
            const auto hash = imageHash(image);
            const auto same = std::ranges::find_if(given_, [&](const auto& other) {
                return hash && other.hash == hash && sameImage(scene_.textures[other.texture], image);
            });
            if (!again)
                asset->repaints.reserve(asset->repaints.size() + 1);
            std::uint32_t texture = 0;
            if (same != given_.end()) {
                texture = same->texture;
                ++same->uses;
            } else {
                const auto bytes = gpuTextureBytes(image);
                fits("textureBytes", "texture", budget_.textureBytes, usedTextures - spareImageBytes(), bytes, "MiB");
                given_.reserve(given_.size() + 1);
                texture = takeEnd(textureSlots, scene_.textures, 1, blank());
                given_.push_back({hash, bytes, texture, 1});
                scene_.textures[texture] = std::move(image);
                editTextures.push_back(texture);
                usedTextures += bytes;
            }
            auto& target = scene_.materials[index];
            const int old = std::exchange(map == Map::colour    ? target.albedo
                                          : map == Map::normal  ? target.normal
                                          : map == Map::surface ? target.orm
                                                                : target.lobes.scatterMap,
                                          int(texture));
            if (again) {
                takeBack(known->texture);
                known->texture = texture;
            } else {
                asset->repaints.push_back({index, texture, map});
                // No view needs the detail of the old one here any more.
                if (const auto id = old < 0 ? detail::ImageLevels::NONE : images_.find(std::uint32_t(old));
                    id != detail::ImageLevels::NONE && target.albedo != old && target.normal != old && target.orm != old)
                    for (auto& part : asset->parts)
                        if (part.material == index)
                            std::erase(part.images, id);
            }
        }
        // Submit the draws again, because shadows of cutout materials depend on the image.
        for (std::size_t part = 0; part < asset->parts.size(); ++part) {
            if (asset->parts[part].material != index)
                continue;
            for (const auto chunk : asset->parts[part].chunks)
                touchDraws(chunk);
            for (const auto chunk : asset->parts[part].flippedChunks)
                touchDraws(chunk);
            for (const auto id : posed)
                if (things[id].model == model.slot)
                    touchDraws({things[id].pose->draws.first + std::uint32_t(part), 1});
        }
        return true;
    }

    // Transmission through the thin parts of a scattering material, such as ears: computes the thickness of
    // the resting model below each texel and sets it as the scatter map and lobes.thickness of the material.
    // `most` is the largest thickness, in the units of the placed model. 0 takes twenty times the widest
    // lobes.scatterDistance, in metres. Runs on the CPU for about a second, so call it while a level loads.
    // Its texture coordinates must not overlap. Throws as retexture() and render::thicknessMap() do, and then
    // changes nothing. False for a model that is gone or a material it does not have.
    bool bakeThickness(Model model, std::string_view material, float most = 0, unsigned size = 256) {
        const auto* asset = find(model);
        auto* target = this->material(model, material);
        if (!asset || !target)
            return false;
        const auto index = std::uint32_t(target - scene_.materials.data());
        if (!(target->lobes.scatter > 0))
            throw std::invalid_argument("Material '" + std::string(material) + "': set lobes.scatter before you bake its thickness");
        if (target->lobes.iris > 0)
            throw std::invalid_argument("Material '" + std::string(material) + "': an eye has no thickness. Set lobes.iris to 0 or leave out bakeThickness");
        const auto& reach = target->lobes.scatterDistance;
        if (most == 0)
            most = 20 * std::max({reach.r, reach.g, reach.b});
        std::vector<render::Vertex> resting;
        if (asset->rig) {
            animation::Player player;
            resting.resize(asset->rig->vertices.size());
            if (!player.bind(*asset->rig) || !player.skin(resting))
                throw std::invalid_argument("The model cannot be posed");
        }
        // Every part where it stands in the model. A material holds its thickness in the units of the mesh
        // that shows it, so the smallest of them needs the largest number.
        std::vector<render::Vertex> vertices;
        std::vector<std::uint32_t> indices;
        std::vector<float> units; // For each triangle, what one unit of its mesh is in the model.
        float smallest = std::numeric_limits<float>::infinity();
        for (const auto& part : asset->parts) {
            const float unit = std::cbrt(std::abs(glm::determinant(glm::mat3(part.rest))));
            if (part.material != index || !(unit > 0))
                continue;
            smallest = std::min(smallest, unit);
            units.insert(units.end(), part.indexCount / 3, unit);
            const auto normals = glm::transpose(glm::inverse(glm::mat3(part.rest)));
            for (std::uint32_t i = 0; i < part.indexCount; ++i) {
                auto v = asset->rig ? resting[asset->triangles[part.firstIndex + i]]
                                    : scene_.vertices[scene_.indices[part.firstIndex + i]];
                v.position = glm::vec3(part.rest * glm::vec4(v.position, 1));
                v.normal = normals * v.normal;
                indices.push_back(std::uint32_t(vertices.size()));
                vertices.push_back(v);
            }
        }
        if (indices.empty())
            return false;
        most /= smallest;
        if (!retexture(model, material, render::thickness_detail::bake(vertices, indices, units, most, size), Map::scatter))
            return false;
        scene_.materials[index].lobes.thickness = most;
        return true;
    }

    // Fit the cornea of an eye to a model: reads lobes.corneaShape of one material from the resting mesh
    // where its texture coordinates lie in the iris. Set lobes.iris and irisCentre first. Where the mesh
    // bulges so little or so much that the iris would stick out, lobes.irisDepth moves down to it. Runs
    // on the CPU in well under a millisecond. Throws as render::corneaShape() does, and then changes
    // nothing. False for a model that is gone or a material it does not have.
    bool fitCornea(Model model, std::string_view material) {
        const auto* asset = find(model);
        auto* target = this->material(model, material);
        if (!asset || !target)
            return false;
        const auto index = std::uint32_t(target - scene_.materials.data());
        const auto named = "Material '" + std::string(material) + "': ";
        if (!(target->lobes.iris > 0))
            throw std::invalid_argument(named + "set lobes.iris before you fit its cornea");
        std::vector<render::Vertex> resting;
        if (asset->rig) {
            animation::Player player;
            resting.resize(asset->rig->vertices.size());
            if (!player.bind(*asset->rig) || !player.skin(resting))
                throw std::invalid_argument("The model cannot be posed");
        }
        std::vector<render::Vertex> vertices;
        std::vector<std::uint32_t> indices;
        for (const auto& part : asset->parts)
            for (std::uint32_t i = 0; part.material == index && i < part.indexCount; ++i) {
                auto v = asset->rig ? resting[asset->triangles[part.firstIndex + i]]
                                    : scene_.vertices[scene_.indices[part.firstIndex + i]];
                v.position = glm::vec3(part.rest * glm::vec4(v.position, 1));
                indices.push_back(std::uint32_t(vertices.size()));
                vertices.push_back(v);
            }
        if (indices.empty())
            return false;
        try {
            const auto shape = render::corneaShape(vertices, indices, target->lobes);
            const float depth = std::max(target->lobes.irisDepth, render::lobes::corneaFall(shape));
            if (depth > 2)
                throw std::invalid_argument("the mesh bulges by more than 2 radii of the iris. Check iris");
            target->lobes.corneaShape = shape;
            target->lobes.irisDepth = depth;
        } catch (const std::invalid_argument& e) {
            throw std::invalid_argument(named + e.what());
        }
        return true;
    }

    // Clips of an animated model. -1 when the model has no clip of that name.
    [[nodiscard]] int clip(Model model, std::string_view name) const {
        const auto* asset = find(model);
        if (asset && asset->rig)
            for (std::size_t i = 0; i < asset->rig->clips.size(); ++i)
                if (asset->rig->clips[i].name == name)
                    return int(i);
        return -1;
    }
    [[nodiscard]] std::size_t clips(Model model) const {
        const auto* asset = find(model);
        return asset && asset->rig ? asset->rig->clips.size() : 0;
    }
    // Let a model play the clips of another one with the same skeleton, matched by joint name.
    // They follow the model's own clips. travelScale is its hip height over that of the library
    // model. False unless both are animated. Throws what animation::shareClips throws and
    // leaves the model unchanged. Call it before building an animation::Graph for the model,
    // and again when a reload replaced it.
    bool shareClips(Model model, Model library, float travelScale = 1) {
        auto* asset = find(model);
        const auto* from = find(library);
        if (!asset || !asset->rig || !from || !from->rig)
            return false;
        (void)animation::shareClips(*asset->rig, *from->rig, travelScale);
        return true;
    }
    // Fit at most `most` capsules, 1 to 16, to an animated model. Its copies then occlude the ambient light
    // around them. Takes some milliseconds, so call it after loading, and again when a reload replaced the
    // model. False for other models. See docs/body-shade.md.
    bool fitBodyShade(Model model, unsigned most = 15) {
        auto* asset = find(model);
        if (!asset || !asset->rig)
            return false;
        asset->limbs = animation::fitLimbs(*asset->rig, asset->triangles, most);
        return true;
    }
    // The capsules alone, for a ragdoll or another shape that follows the joints. None for a model without joints.
    // Takes some milliseconds.
    [[nodiscard]] std::vector<animation::Limb> limbs(Model model, unsigned most = 15) const {
        const auto* asset = find(model);
        return asset && asset->rig ? animation::fitLimbs(*asset->rig, asset->triangles, most) : std::vector<animation::Limb>{};
    }
    // The capsules of every visible copy of a fitted model within `distance` metres of the eye,
    // as last posed. At most 64 copies, nearest first. Give them to Pipeline::setBodyShade after
    // update(). The view stays valid until the next call.
    [[nodiscard]] std::span<const render::shade::Capsule> bodyShade(glm::vec3 eye, float distance = 40) {
        shadeOrder.clear();
        shadeCapsules.clear();
        for (const auto id : posed) {
            const auto& thing = things[id];
            const float away = glm::distance(glm::vec3(thing.at[3]), eye);
            if (!assets[thing.model].limbs.empty() && shown[thing.pose->draws.first].on && away <= distance)
                shadeOrder.push_back({away, id});
        }
        std::ranges::sort(shadeOrder);
        if (shadeOrder.size() > render::shade::MAX_BODIES)
            shadeOrder.resize(render::shade::MAX_BODIES);
        for (const auto& [away, id] : shadeOrder)
            (void)animation::appendCapsules(assets[things[id].model].limbs, things[id].pose->player, things[id].at, id, shadeCapsules);
        return shadeCapsules;
    }
    // Seconds. 0 when the model has no such clip.
    [[nodiscard]] double duration(Model model, int clip) const {
        const auto* asset = find(model);
        return asset && asset->rig && clip >= 0 && std::size_t(clip) < asset->rig->clips.size()
                   ? double(asset->rig->clips[std::size_t(clip)].duration)
                   : 0;
    }
    bool play(Object object, int clip, bool loop = true, float fadeSeconds = .2f) {
        auto* thing = find(object);
        return thing && thing->pose && thing->pose->player.play(clip, loop, fadeSeconds);
    }
    bool play(Object object, std::string_view name, bool loop = true, float fadeSeconds = .2f) {
        const auto* thing = find(object);
        return thing &&
               play(object, clip({thing->model, assets[thing->model].version, owner}, name), loop, fadeSeconds);
    }
    // The player of an animated copy, for layers, aiming and reaching. Null for others.
    [[nodiscard]] animation::Player* player(Object object) {
        auto* thing = find(object);
        return thing && thing->pose ? &thing->pose->player : nullptr;
    }
    // Facial animation of an animated copy: expressions, blinks, gaze and speech, applied over its clips. The
    // first call creates it from the names in the model or from the given setup, and starts the blinks. Null
    // for a copy without joints. The address stays valid until the copy is removed or another setup replaces
    // it. See docs/faces.md.
    [[nodiscard]] animation::Face* face(Object object) {
        auto* thing = find(object);
        if (!thing || !thing->pose)
            return nullptr;
        if (!thing->pose->face)
            thing->pose->face = std::make_unique<animation::Face>(*assets[thing->model].rig);
        return static_cast<animation::Face*>(thing->pose->face.get());
    }
    animation::Face* face(Object object, animation::FaceSetup setup) {
        auto* thing = find(object);
        if (!thing || !thing->pose)
            return nullptr;
        thing->pose->face = std::make_unique<animation::Face>(*assets[thing->model].rig, std::move(setup));
        return static_cast<animation::Face*>(thing->pose->face.get());
    }
    // Secondary motion for parts of an animated copy, such as hair, ears or a strap. Name the first joint of
    // each. They collide with capsules fitted to the body, which takes some milliseconds for the first copy
    // of a model. Without parts it uses the setup of the model file, for example of a VRM avatar. An empty
    // list turns it off. Null for a copy without joints. Throws std::invalid_argument for a joint that does
    // not exist. See docs/swinging-parts.md.
    animation::Swing* swing(Object object, std::span<const animation::SwingPart> parts) {
        auto* thing = find(object);
        if (!thing || !thing->pose)
            return nullptr;
        auto& asset = assets[thing->model];
        if (!asset.swing || !std::ranges::equal(asset.swingParts, parts)) {
            const bool collides = std::ranges::any_of(parts, [](const auto& part) { return part.collides; });
            const auto body = collides ? animation::fitLimbs(*asset.rig, animation::bodyTriangles(*asset.rig, asset.triangles, parts))
                                       : std::vector<animation::Limb>{};
            asset.swing = std::make_shared<const animation::SwingSetup>(animation::makeSwing(*asset.rig, parts, body));
            asset.swingParts.assign(parts.begin(), parts.end());
        }
        return swing(object, *asset.swing);
    }
    animation::Swing* swing(Object object, std::initializer_list<animation::SwingPart> parts) {
        return swing(object, std::span(parts.begin(), parts.size()));
    }
    // The same with custom chains and colliders.
    animation::Swing* swing(Object object, const animation::SwingSetup& setup) {
        auto* thing = find(object);
        if (!thing || !thing->pose)
            return nullptr;
        thing->pose->swing = std::make_unique<animation::Swing>(*assets[thing->model].rig, setup);
        return static_cast<animation::Swing*>(thing->pose->swing.get());
    }
    [[nodiscard]] animation::Swing* swing(Object object) {
        auto* thing = find(object);
        if (!thing || !thing->pose)
            return nullptr;
        return thing->pose->swing ? static_cast<animation::Swing*>(thing->pose->swing.get()) : swing(object, assets[thing->model].rig->swing);
    }
    // Custom change to every pose of an animated copy, applied after its clips and before its face and its
    // swinging parts. Ownership is shared. Null removes it. False for a copy without joints.
    bool finish(Object object, std::shared_ptr<animation::Finish> touch) {
        auto* thing = find(object);
        if (!thing || !thing->pose)
            return false;
        thing->pose->own = std::move(touch);
        return true;
    }
    // Skeleton and clips of an animated model, for building an animation::Graph. Null for
    // other models. The address stays valid until the model is unloaded or replaced by a reload.
    [[nodiscard]] const animation::Rig* rig(Model model) const {
        const auto* asset = find(model);
        return asset && asset->rig ? asset->rig.get() : nullptr;
    }
    [[nodiscard]] bool animated(Model model) const {
        const auto* asset = find(model);
        return asset && asset->rig;
    }
    // Bounds of an animated model at one moment of a clip, in its own space. Use it to size
    // a character by the pose it rests in. False for other models and clips.
    [[nodiscard]] bool bounds(Model model, int clip, double seconds, glm::vec3& minimum, glm::vec3& maximum) const {
        const auto* asset = find(model);
        if (!asset || !asset->rig)
            return false;
        animation::Player player;
        auto pose = asset->rig->vertices;
        if (!(player.bind(*asset->rig) && player.play(clip) && player.seek(seconds) && player.skin(pose)))
            return false;
        minimum = player.minimum();
        maximum = player.maximum();
        return true;
    }
    // Calls face(a, b, c, material) for each triangle of a static model, in its own space and counterclockwise from
    // the front. The material counts in materials(model). For colliders and tools. False for an animated model.
    template <std::invocable<glm::vec3, glm::vec3, glm::vec3, std::uint32_t> Face> bool faces(Model model, Face&& face) const {
        const auto* asset = find(model);
        if (!asset || asset->rig)
            return false;
        for (const auto& part : asset->parts) {
            const bool turned = glm::determinant(glm::mat3(part.rest)) < 0;
            const auto corner = [&](std::uint32_t i) {
                return glm::vec3(part.rest * glm::vec4(glm::vec3(scene_.vertices[scene_.indices[part.firstIndex + i]].position), 1));
            };
            for (std::uint32_t i = 0; i + 2 < part.indexCount; i += 3)
                face(corner(i), corner(i + (turned ? 2 : 1)), corner(i + (turned ? 1 : 2)), part.material - asset->materials.first);
        }
        return true;
    }
    // Bounds of the model in its own space, for placing and sizing it.
    [[nodiscard]] bool bounds(Model model, glm::vec3& minimum, glm::vec3& maximum) const {
        const auto* asset = find(model);
        if (!asset)
            return false;
        minimum = glm::vec3(std::numeric_limits<float>::max());
        maximum = -minimum;
        for (const auto& part : asset->parts)
            for (int corner = 0; corner < 8; ++corner) {
                const glm::vec3 p(corner & 1 ? part.maximum.x : part.minimum.x,
                                  corner & 2 ? part.maximum.y : part.minimum.y,
                                  corner & 4 ? part.maximum.z : part.minimum.z);
                const auto q = glm::vec3(part.rest * glm::vec4(p, 1));
                minimum = glm::min(minimum, q);
                maximum = glm::max(maximum, q);
            }
        return true;
    }

    // The nearest shown copy that a ray meets, tested against its triangles, for example with
    // Perspective::ray for a click. Animated copies are tested in the pose of the last update().
    // Hidden copies and parts are passed over. A cutout counts as solid. Empty when the ray meets
    // nothing. Throws std::invalid_argument unless the ray is finite with a unit direction and a
    // positive reach. Reads every triangle of a copy whose box the ray crosses, so call it for
    // clicks and aiming, not for thousands of rays a frame. Changes nothing.
    [[nodiscard]] std::optional<Hit> pick(const render::Ray& ray) {
        return pick(ray, [](Object) { return true; });
    }
    // The same among the copies for which `among(object)` is true, for example all but the player for a
    // camera collision test. A copy that is left out is not tested.
    template <std::predicate<Object> Among>
    [[nodiscard]] std::optional<Hit> pick(const render::Ray& ray, Among&& among) {
        const auto frame = render::mesh_detail::rayFrame(ray);
        double limit = ray.distance;
        std::optional<render::MeshHit> nearest;
        std::optional<Hit> hit;
        // Stage draws share node 0 and are placed by the policy. The shared triangle test reads a draw's
        // node, so it is set to the transform of each copy and restored afterwards.
        struct Lend {
            glm::mat4& node;
            const glm::mat4 kept;
            ~Lend() { node = kept; }
        } lend{scene_.nodes.front().world, scene_.nodes.front().world};
        const auto test = [&](std::uint32_t slot, const Thing& thing, std::uint32_t id, std::uint32_t part) {
            if (!shown[id].on)
                return;
            lend.node = worlds[id];
            const auto before = limit;
            render::mesh_detail::intersect(scene_, frame, id, limit, nearest);
            if (nearest && nearest->draw == id && limit <= before)
                hit = Hit{{slot, thing.version, owner}, part, nearest->distance, nearest->position, nearest->normal, nearest->uv};
        };
        std::vector<render::Vertex> posedVertices;
        for (std::uint32_t slot = 0; slot < things.size(); ++slot) {
            auto& thing = things[slot];
            if (!thing.alive || !among(Object{slot, thing.version, owner}))
                continue;
            for (std::uint32_t part = 0; part < thing.slots.size(); ++part)
                test(slot, thing, thing.slots[part], part);
            if (!thing.pose || !shown[thing.pose->draws.first].on)
                continue;
            auto& pose = *thing.pose;
            const auto rest = std::span(scene_.vertices).subspan(pose.vertices.first, pose.vertices.count);
            if (gpu_) {
                // The device holds this pose. Skin it here when the ray crosses the box.
                const auto& box = scene_.draws[pose.draws.first];
                if (!crosses(frame, worlds[pose.draws.first], box.minimum, box.maximum, limit))
                    continue;
                posedVertices.assign(assets[thing.model].rig->vertices.begin(), assets[thing.model].rig->vertices.end());
                if (!pose.player.skin(posedVertices))
                    continue;
                std::ranges::swap_ranges(posedVertices, rest);
            }
            for (std::uint32_t part = 0; part < pose.draws.count; ++part)
                test(slot, thing, pose.draws.first + part, part);
            if (gpu_)
                std::ranges::swap_ranges(posedVertices, rest);
        }
        return hit;
    }

  private:
    [[nodiscard]] ObjectInfo infoOf(std::uint32_t slot) const {
        const auto& thing = things[slot];
        const auto& asset = assets[thing.model];
        ObjectInfo info;
        info.object = {slot, thing.version, owner};
        info.model = {thing.model, asset.version, owner};
        info.modelName = asset.name ? std::string_view(*asset.name) : std::string_view{};
        info.world = thing.at;
        info.visible = thing.look.visible && thing.look.opacity > 0;
        if (thing.pose) {
            info.animated = true;
            info.driven = thing.pose->player.driven();
            info.clip = thing.pose->player.clip();
            info.clipTime = thing.pose->player.time();
            if (asset.rig && info.clip >= 0 && std::size_t(info.clip) < asset.rig->clips.size())
                info.clipName = asset.rig->clips[std::size_t(info.clip)].name;
        }
        return info;
    }
    // Whether a ray meets a box placed by `world` before `limit`.
    static bool crosses(const render::mesh_detail::RayFrame& ray, const glm::mat4& world, glm::vec3 minimum,
                        glm::vec3 maximum, double limit) {
        const glm::dmat4 local = glm::inverse(glm::dmat4(world));
        const glm::dvec3 origin(local * glm::dvec4(ray.origin, 1)), along(glm::dmat3(local) * ray.direction);
        double near = 0, far = limit;
        for (int axis = 0; axis < 3; ++axis) {
            const double low = minimum[axis] - origin[axis], high = maximum[axis] - origin[axis];
            if (along[axis] == 0) {
                if (low > 0 || high < 0)
                    return false;
                continue;
            }
            const double a = low / along[axis], b = high / along[axis];
            near = std::max(near, std::min(a, b));
            far = std::min(far, std::max(a, b));
        }
        return near <= far;
    }

  public:
    // Advance every animated copy and pose its vertices. Call once a frame before sync.
    // Invalid time rejects the whole step. A bad copy is reported independently.
    UpdateReport update(float seconds) {
        const render::Zone zone("Animate");
        const bool invalidTime = !std::isfinite(seconds) || seconds < 0;
        UpdateReport report;
        if (invalidTime)
            report.error = UpdateError::invalidTime;
        bool published = false;
        const auto publish = [&](const Pose& pose) {
            if (!published)
                ++scene_.deform.revision;
            published = true;
            (void)scene_.deform.record(pose.vertices.first, pose.vertices.count);
        };
        for (const auto id : posed) {
            auto& thing = things[id];
            auto& pose = *thing.pose;
            auto& asset = assets[thing.model];
            const auto fail = [&](UpdateError error) {
                if (report.failed++ == 0 && !invalidTime) {
                    report.first = {id, thing.version, owner};
                    report.error = error;
                }
                // A failed copy holds still. Do not replay the previous frame's motion.
                // GPU history uses the unchanged palette on the next draw automatically.
                if (!gpu_ && shown[pose.draws.first].on) {
                    bool changed = false;
                    for (auto& vertex :
                         std::span(scene_.vertices).subspan(pose.vertices.first, pose.vertices.count)) {
                        if (glm::vec3(vertex.color) != vertex.position) {
                            vertex.color = glm::vec4(vertex.position, vertex.color.w);
                            changed = true;
                        }
                    }
                    if (changed)
                        publish(pose);
                }
                pose.rested = true;
            };
            if (invalidTime) {
                fail(UpdateError::invalidTime);
                continue;
            }
            if (!pose.player.boundTo(*asset.rig) || !pose.player.advance(seconds)) {
                fail(UpdateError::invalidPlayer);
                continue;
            }
            if (!shown[pose.draws.first].on) {
                pose.rested = true;
                continue;
            }
            if (pose.own || pose.face || pose.swing) {
                const animation::Finish::Frame frame{.at = thing.at,
                                                     .seconds = seconds,
                                                     .jumped = std::exchange(pose.jumped, false) || pose.rested,
                                                     .pixels = pixelsPerMetre(thing)};
                for (auto* touch : {pose.own.get(), pose.face.get(), pose.swing.get()})
                    if (touch)
                        touch->apply(pose.player, frame);
            }
            if (!(gpu_ ? skinOnDevice(asset, pose) : skin(pose, pose.rested))) {
                fail(UpdateError::invalidPose);
                continue;
            }
            if (std::exchange(pose.rested, false)) {
                if (gpu_)
                    (void)gpu_->restart(pose.actor);
                for (auto draw = pose.draws.first; draw < pose.draws.first + pose.draws.count; ++draw)
                    stamps[draw] = ++stamp;
            }
            if (!gpu_)
                publish(pose);
        }
        return report;
    }

    // Bulk bytes in the next sync, including each GPU spawn's rest and influence data.
    // Count texture slots once and geometry ranges as submitted. Excludes GPU alignment,
    // buffer growth and per-frame posing (including shape edits).
    [[nodiscard]] std::uint64_t pendingEditBytes() {
        uniqueTextures();
        std::uint64_t bytes = spawnedSkinBytes;
        for (auto range : editVertices)
            bytes += std::uint64_t(range.count) * sizeof(render::Vertex);
        for (auto range : editIndices)
            bytes += std::uint64_t(range.count) * sizeof(std::uint32_t);
        for (auto slot : editTextures)
            bytes += gpuTextureBytes(scene_.textures[slot]);
        return bytes;
    }

    // Tell the device that draws this scene what changed since the last sync. Call it before
    // drawing. Returns what the device reports, or nothing when there was nothing to send. If
    // the device refuses the edit it throws, and the same edit is offered again next time.
    // A stage serves one device at a time. A device created later uploads the whole scene
    // itself, and the first sync sends it what was still pending again, which is harmless.
    template <class Device>
    auto sync(Device& device) -> std::optional<decltype(device.edit(render::SceneEdit{}))> {
        if constexpr (requires { device.compressionSupport(); })
            setTextureSupport(device.compressionSupport());
        const bool still = !grown && editVertices.empty() && editIndices.empty() && editDraws.empty() && editTextures.empty();
        bool levelsOnly = false;
        std::size_t before = editTextures.size();
        if (!images_.empty()) {
            auto room = budget_.editBytes;
            if (room != UINT64_MAX) {
                room -= std::min(room, pendingEditBytes());
                before = editTextures.size(); // Each once now.
            }
            if (editable(device))
                streamImages(device, room);
            else
                images_.refuse("This pipeline does not take scene edits, so images that stream stay blurred. Import the model without --stream");
            levelsOnly = still && editTextures.size() > before;
        }
        if (still && !levelsOnly)
            return std::nullopt;
        const render::Zone zone("Send changes of the scene");
        if (budget_.editBytes != UINT64_MAX) {
            const auto requested = pendingEditBytes();
            if (requested > budget_.editBytes)
                throw Full("editBytes", "The queued edit needs " + std::to_string(requested) +
                                            " bytes. Raise Budget::editBytes from " +
                                            std::to_string(budget_.editBytes) +
                                            " and retry sync before drawing");
        } else {
            uniqueTextures();
        }
        std::optional<decltype(device.edit(render::SceneEdit{}))> result;
        try {
            result = device.edit(render::SceneEdit{editVertices, editIndices, editTextures, editDraws, levelsOnly});
        } catch (const std::exception& error) {
            // Streamed images retry with fewer levels. The edits of the caller stay queued unchanged.
            if (images_.empty())
                throw;
            images_.refused(scene_.textures, editTextures, error.what());
            countImages();
            if (!levelsOnly)
                throw;
            return std::nullopt; // The last frame stays valid, and images() holds the reason.
        }
        editVertices.clear();
        editIndices.clear();
        editDraws.clear();
        editTextures.clear();
        spawnedSkinBytes = 0;
        grown = false;
        return result;
    }

    // The images of models that were imported with --stream, as the last sync left them.
    [[nodiscard]] const ImageState& images() const noexcept { return images_.report(); }
    [[nodiscard]] Stats stats() const noexcept {
        return {liveModels,
                liveObjects,
                shownDraws,
                std::uint32_t(scene_.draws.size()),
                usedVertices,
                usedIndices,
                usedTextures,
                scene_.vertices.size() * sizeof(render::Vertex) + scene_.indices.size() * sizeof(std::uint32_t),
                moves,
                simplified};
    }
};

inline const glm::mat4& Policy::world(const render::Scene&, unsigned id) const {
    return stage->worlds[id];
}
inline void Policy::configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
    const auto& look = stage->shown[id];
    if (!look.on) {
        style.visible = false;
        return;
    }
    style.base = glm::vec4(glm::vec3(style.base) * look.tint, style.base.a * look.opacity);
    style.emissive += look.glow;
    style.layers = look.layers;
    style.outline = look.outline;
    style.cutaway = look.cutaway;
    style.weathers = look.weathers;
    if (look.parameters)
        style.parameters = *look.parameters;
    if (look.opacity < 1) {
        style.cutoffScale *= look.opacity; // Match base alpha so a cutout keeps its mask.
        style.blend = true;
        style.castsShadow = false;
    }
    stage->look(id, scale, eye, frustum);
    const auto& source = stage->sources[id];
    if (source.model == Stage::none)
        return;
    const auto& asset = stage->assets[source.model];
    const auto& part = asset.parts[source.part];
    // Bounce light takes a simpler version even where the camera and the shadows draw every triangle.
    const bool simplifies = stage->detailError > 0;
    if (simplifies) {
        style.clusters = part.clusters;
        style.clusterError = style.levelError = stage->detailError;
        // The shadow scale has the transform of a draw but not the stretch of its joints.
        if (source.pose && source.stretch > 0)
            style.levelError /= source.stretch;
        if (source.pose && part.clusters != render::clusters::NONE)
            style.joints = stage->matrices(*source.pose);
        if (part.shaped)
            style.unclustered = "Shape keys move it";
    }
    if (part.simpler.empty() || (source.pose && !source.pose->levelled))
        return;
    // A mirrored copy uses the reversed triangles, which are stored separately.
    const std::uint32_t shift = source.pose       ? source.first
                                : source.mirrored ? asset.flipped.first - asset.indices.first
                                                  : 0;
    style.levels = part.simpler;
    style.levelShift = shift;
    if (const auto* level = simplifies ? stage->simpler(id, scale, picture) : nullptr) {
        style.firstIndex = level->firstIndex + shift;
        style.indexCount = level->indexCount;
        ++stage->simplified;
    }
}
inline void Policy::begin(const render::FrameView& frame, const render::Frustum& view) const {
    scale = render::ErrorScale(frame.viewProjection, glm::vec2(frame.screen));
    eye = glm::vec3(frame.eyeTime);
    frustum = view;
    picture = frame.picture;
    auto& beside = stage->drawnBeside;
    auto& viewed = stage->viewed;
    if (std::exchange(stage->besideSet, frame.pictureSet) != frame.pictureSet) {
        beside.clear(); // The targets were replaced. New ones start without a history.
        viewed.clear();
    }
    if (viewed.size() <= picture)
        viewed.resize(picture + 1);
    viewed[picture] = scale;
    if (beside.size() < picture)
        beside.resize(picture);
    if (picture)
        beside[picture - 1].resize(stage->scene_.draws.size());
    stage->simplified = 0;
}
inline std::uint64_t Policy::history(const render::Scene& scene, unsigned id) const {
    if (&scene != &stage->scene_)
        throw std::invalid_argument("Stage policy used with a device of another scene");
    return stage->stamps[id];
}
} // namespace raysynapse::stage
