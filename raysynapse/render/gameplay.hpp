#pragma once

// Pooled actors, per-actor looks and indexed CPU picking over a caller-built
// scene. GLM only. Not thread safe. See docs/gameplay.md.

#include "mesh.hpp"
#include "renderer.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace raysynapse::render::game {

// Per-actor look. Applied by World::policy and honoured by Picker.
struct Style {
    glm::vec3 tint{1};         // Multiplies the material base colour. Each channel in [0, 1].
    glm::vec3 flash{0};        // Added to the material emission. Each channel in [0, 65504].
    float opacity = 1;         // [0, 1]. Below 1 draws transparent without shadows. 0 hides.
    std::uint32_t layers = 1u; // Shown and pickable when layers & mask is nonzero.
    bool visible = true;
    bool unlit = false; // true forces unlit shading. false keeps the material setting.
    friend bool operator==(const Style&, const Style&) = default;
};

// A teleport restarts the actor's motion history in every renderer.
enum class Motion { continuous, teleport };

class World;

// Value handles. They hold no pointers, so a handle that outlives its World
// is rejected as foreign by any later World.
class Pool {
    friend class World;
    std::uint64_t owner = 0;
    std::uint32_t index = 0;

  public:
    Pool() = default;
    friend bool operator==(const Pool&, const Pool&) = default;
};

class Actor {
    friend class World;
    std::uint64_t owner = 0;
    std::uint32_t index = 0, generation = 0;

  public:
    Actor() = default;
    [[nodiscard]] std::uint32_t slot() const noexcept { return index; }
    [[nodiscard]] std::uint32_t version() const noexcept { return generation; }
    friend bool operator==(const Actor&, const Actor&) = default;
};

// Pass to Renderer::prepare or gpu::Pipeline::draw. Borrows the World. To add
// host rules, derive and call game::Policy::configure first.
class Policy : public ScenePolicy {
    friend class World;
    const World* source;
    std::uint32_t layers;
    Policy(const World& world, std::uint32_t mask) noexcept : source(&world), layers(mask) {}

  public:
    [[nodiscard]] std::uint32_t mask() const noexcept { return layers; }
    [[nodiscard]] const World& world() const noexcept { return *source; }
    using ScenePolicy::world;
    void configure(unsigned id, const Material& material, DrawStyle& style) const;
    [[nodiscard]] std::uint64_t history(const Scene& scene, unsigned id) const;
};

namespace detail {
inline constexpr std::uint32_t none = UINT32_MAX;

// Process-wide, increasing and never zero. Issues World identities and motion
// history stamps, so a replacement World cannot repeat an earlier stamp.
inline std::uint64_t nextOwner() noexcept {
    static std::atomic<std::uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}
inline void check(bool valid, const char* message) {
    if (!valid)
        throw std::invalid_argument(message);
}
inline bool within(glm::vec3 v, float high) {
    return v.x >= 0 && v.y >= 0 && v.z >= 0 && v.x <= high && v.y <= high && v.z <= high; // NaN fails
}
inline void validate(const Style& s) {
    check(within(s.tint, 1) && within(s.flash, 65504) && s.opacity >= 0 && s.opacity <= 1,
          "Expected style tint in [0, 1], flash in [0, 65504] and opacity in [0, 1]");
}
// Whether a composed world is affine with a finite inverse, and therefore
// finite normals. Uses three cross products in place of a 4x4 inverse.
// Accepts reflections, which authored child nodes may contain.
inline bool invertible(const glm::mat4& m) {
    for (int i = 0; i < 4; ++i)
        if (!mesh_detail::bounded(m[i]) || m[i].w != (i == 3 ? 1.f : 0.f))
            return false;
    const glm::vec3 a(m[0]), b(m[1]), c(m[2]), t(m[3]);
    const auto x = glm::cross(b, c), y = glm::cross(c, a), z = glm::cross(a, b);
    const float scale = 1 / glm::dot(a, x); // Infinite for a singular matrix.
    return std::isfinite(scale) && mesh_detail::finite(x * scale) && mesh_detail::finite(y * scale) &&
           mesh_detail::finite(z * scale) &&
           mesh_detail::finite(glm::vec3(glm::dot(x, t), glm::dot(y, t), glm::dot(z, t)) * scale);
}
} // namespace detail

// Borrows a scene with fixed topology: node and draw counts, every node parent
// and every draw node. The constructor records it. pool() and update() compare
// the whole scene with that record. Other calls make constant-time checks of
// what they index. A mismatch throws std::invalid_argument.
//
// Gameplay calls stage changes. update() commits them to the scene and
// recomputes world matrices. Only pool(), which hides new slots, and
// sceneLayers() affect renderers and pickers without an update().
class World {
  public:
    explicit World(Scene& scene, std::uint32_t sceneLayers = 1u)
        : target(scene), fixedLayers(sceneLayers), owner(detail::nextOwner()) {
        detail::check(scene.nodes.size() < detail::none && scene.draws.size() < detail::none,
                      "Scene is too large for gameplay handles");
        for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
            const int p = scene.nodes[i].parent;
            detail::check(p >= -1 && (p < 0 || static_cast<std::size_t>(p) < i),
                          "Nodes must be parent first");
        }
        for (const auto& d : scene.draws)
            mesh_detail::checkDraw(scene, d);
        nodeSlot.assign(scene.nodes.size(), detail::none);
        drawSlot.assign(scene.draws.size(), detail::none);
        parents.reserve(scene.nodes.size());
        seen.reserve(scene.nodes.size());
        for (const auto& n : scene.nodes) {
            parents.push_back(n.parent);
            seen.push_back(n.world);
        }
        next = seen;
        drawNode.reserve(scene.draws.size());
        for (const auto& d : scene.draws)
            drawNode.push_back(static_cast<std::uint32_t>(d.node));
        deformSeen = scene.deform.revision;
    }
    World(Scene&&, std::uint32_t = 1u) = delete;
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    // Each index is the root of one preallocated slot. A slot owns its root
    // and every descendant. All slots in a pool share one node tree, draw
    // order and geometry ranges. Slots start inactive and hidden immediately.
    [[nodiscard]] Pool pool(std::span<const std::uint32_t> roots) {
        structure();
        const auto& nodes = target.nodes;
        const auto& draws = target.draws;
        detail::check(!roots.empty(), "A pool needs at least one slot root");
        detail::check(roots.size() < detail::none - slots.size() && pools.size() < detail::none - 1,
                      "Too many gameplay slots");
        const auto first = static_cast<std::uint32_t>(slots.size());
        const auto count = static_cast<std::uint32_t>(roots.size());
        const auto mine = [&](std::uint32_t s) { return s != detail::none && s >= first; };

        auto owners = nodeSlot; // Validate on a copy and commit only on success.
        for (std::uint32_t k = 0; k < count; ++k) {
            const auto r = roots[k];
            detail::check(r < nodes.size(), "Pool root index is out of range");
            detail::check(owners[r] == detail::none, "Pool root repeats or lies inside another slot");
            owners[r] = first + k;
        }
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const int p = nodes[i].parent;
            if (p < 0)
                continue;
            const auto s = owners[static_cast<std::size_t>(p)];
            if (s == detail::none)
                continue;
            if (owners[i] == detail::none)
                owners[i] = s;
            else
                detail::check(owners[i] == s, "Pool slots must not overlap or contain another slot");
        }

        // Group nodes and draws by new slot in ascending index order.
        std::vector<std::uint32_t> nodeStart(count + 1u), drawStart(count + 1u);
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (mine(owners[i]))
                ++nodeStart[owners[i] - first + 1];
        for (const auto& d : draws)
            if (mine(owners[d.node]))
                ++drawStart[owners[d.node] - first + 1];
        for (std::uint32_t k = 0; k < count; ++k) {
            nodeStart[k + 1] += nodeStart[k];
            drawStart[k + 1] += drawStart[k];
        }
        std::vector<std::uint32_t> nodeList(nodeStart[count]), drawList(drawStart[count]);
        std::vector<std::uint32_t> position(nodes.size(), detail::none);
        {
            auto cursor = nodeStart;
            for (std::size_t i = 0; i < nodes.size(); ++i)
                if (mine(owners[i])) {
                    const auto k = owners[i] - first;
                    position[i] = cursor[k] - nodeStart[k];
                    nodeList[cursor[k]++] = static_cast<std::uint32_t>(i);
                }
            cursor = drawStart;
            for (std::size_t i = 0; i < draws.size(); ++i)
                if (mine(owners[draws[i].node])) {
                    const auto k = owners[draws[i].node] - first;
                    drawList[cursor[k]++] = static_cast<std::uint32_t>(i);
                }
        }
        const auto parentAt = [&](std::uint32_t node) {
            const int p = nodes[node].parent;
            return p < 0 ? detail::none : position[static_cast<std::size_t>(p)];
        };
        for (std::uint32_t k = 0; k < count; ++k) {
            detail::check(drawStart[k + 1] > drawStart[k], "Every pool slot needs at least one draw");
            if (k == 0)
                continue;
            const auto nodesIn = [&](std::uint32_t s) { return nodeStart[s + 1] - nodeStart[s]; };
            const auto drawsIn = [&](std::uint32_t s) { return drawStart[s + 1] - drawStart[s]; };
            bool same = nodesIn(k) == nodesIn(0) && drawsIn(k) == drawsIn(0);
            for (std::uint32_t j = 1; same && j < nodesIn(k); ++j)
                same = parentAt(nodeList[nodeStart[k] + j]) == parentAt(nodeList[nodeStart[0] + j]);
            for (std::uint32_t j = 0; same && j < drawsIn(k); ++j) {
                const auto& a = draws[drawList[drawStart[k] + j]];
                const auto& b = draws[drawList[drawStart[0] + j]];
                same = position[a.node] == position[b.node] && a.firstIndex == b.firstIndex &&
                       a.indexCount == b.indexCount;
            }
            detail::check(same, "Pool slots must share one topology. Compare node trees, draw order and "
                                "geometry ranges");
        }

        slots.reserve(slots.size() + count);
        pools.reserve(pools.size() + 1);
        dirty.reserve(slots.size() + count);
        PoolData data{first, count, 0, std::vector<std::uint32_t>(count)};
        for (std::uint32_t k = 0; k < count; ++k)
            data.free[k] = first + count - 1 - k; // Lowest slot spawns first.
        for (std::uint32_t k = 0; k < count; ++k) {
            Slot s;
            s.root = roots[k];
            s.parent = nodes[roots[k]].parent;
            s.pool = static_cast<std::uint32_t>(pools.size());
            s.local = nodes[roots[k]].local;
            slots.push_back(s);
            target.nodes[roots[k]].visible = false;
        }
        for (auto d : drawList)
            drawSlot[d] = owners[draws[d].node];
        nodeSlot = std::move(owners);
        pools.push_back(std::move(data));
        ++version;
        Pool handle;
        handle.owner = owner;
        handle.index = static_cast<std::uint32_t>(pools.size() - 1);
        return handle;
    }

    // Returns no value only when the pool is full. Invalid input throws.
    [[nodiscard]] std::optional<Actor> trySpawn(const Pool& pool, const glm::mat4& local,
                                                const Style& style = {}) {
        auto& p = resolve(pool);
        detail::validate(style);
        mesh_detail::transform(local);
        if (p.free.empty())
            return std::nullopt;
        const auto i = p.free.back();
        auto& s = slots[i];
        placed(s, local);
        p.free.pop_back();
        ++p.live;
        s.alive = true;
        s.local = local;
        s.style = style;
        s.stamp = detail::nextOwner();
        mark(i);
        Actor a;
        a.owner = owner;
        a.index = i;
        a.generation = s.generation;
        return a;
    }
    [[nodiscard]] Actor spawn(const Pool& pool, const glm::mat4& local, const Style& style = {}) {
        auto a = trySpawn(pool, local, style);
        if (!a)
            throw std::length_error("Gameplay pool is full. Destroy an actor or register more slots");
        return *a;
    }

    // local is relative to the slot root's parent. A teleport also restarts
    // motion history so renderers draw no velocity across the jump.
    void move(const Actor& actor, const glm::mat4& local, Motion motion = Motion::continuous) {
        const auto i = resolve(actor);
        auto& s = slots[i];
        placed(s, local);
        s.local = local;
        if (motion == Motion::teleport)
            s.stamp = detail::nextOwner();
        mark(i);
    }
    void style(const Actor& actor, const Style& look) {
        const auto i = resolve(actor);
        detail::validate(look);
        slots[i].style = look;
        mark(i);
    }
    [[nodiscard]] const Style& style(const Actor& actor) const { return slots[resolve(actor)].style; }
    [[nodiscard]] const glm::mat4& local(const Actor& actor) const { return slots[resolve(actor)].local; }

    void destroy(const Actor& actor) {
        const auto i = resolve(actor);
        auto& s = slots[i];
        auto& p = pools[s.pool];
        s.alive = false;
        --p.live;
        mark(i);
        // A slot whose generation would wrap is retired so old handles stay invalid.
        if (++s.generation != detail::none)
            p.free.push_back(i);
    }

    [[nodiscard]] bool alive(const Actor& actor) const noexcept {
        return actor.owner == owner && actor.index < slots.size() && slots[actor.index].alive &&
               slots[actor.index].generation == actor.generation;
    }
    [[nodiscard]] std::uint32_t node(const Actor& actor) const { return slots[resolve(actor)].root; }
    [[nodiscard]] std::uint32_t capacity(const Pool& pool) const { return resolve(pool).count; }
    [[nodiscard]] std::uint32_t live(const Pool& pool) const { return resolve(pool).live; }

    // The current occupant of the slot that owns a draw. No value for scene
    // draws and empty slots.
    [[nodiscard]] std::optional<Actor> actor(std::size_t draw) const {
        detail::check(draw < drawSlot.size(), "Draw index is out of range");
        const auto i = drawSlot[draw];
        if (i == detail::none || !slots[i].alive)
            return std::nullopt;
        Actor a;
        a.owner = owner;
        a.index = i;
        a.generation = slots[i].generation;
        return a;
    }

    // Commit staged actor changes, then recompute every world matrix with the
    // same arithmetic as Scene::updateWorld. Use this in place of
    // Scene::updateWorld. Never allocates except to report an error.
    //
    // Checks the topology and the composed world of every live slot node that
    // moved or activates. Nodes outside pools remain the host's to validate.
    // A failure throws before any write, leaving the scene and committed state
    // as they were and the changes staged. Correct the offending transform or
    // destroy the actor, then call update() again.
    void update() {
        structure();
        auto& nodes = target.nodes;
        bool changed = target.deform.revision != deformSeen;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const Slot* s = nodeSlot[i] == detail::none ? nullptr : &slots[nodeSlot[i]];
            const bool staged = s && s->dirty && s->alive && s->root == i;
            const auto& local = staged ? s->local : nodes[i].local;
            next[i] = parents[i] < 0 ? local : next[static_cast<std::size_t>(parents[i])] * local;
            const bool moved = std::memcmp(&next[i], &seen[i], sizeof(glm::mat4)) != 0;
            changed = changed || moved;
            if (s && s->alive && (moved || !s->active))
                detail::check(detail::invertible(next[i]),
                              "An actor node has a nonfinite or singular world transform. Check its child "
                              "and parent transforms, and hide nodes with visible instead of zero scale");
        }

        // Nothing below throws.
        for (const auto i : dirty) {
            auto& s = slots[i];
            s.dirty = false;
            changed = changed || s.active != s.alive;
            s.active = s.alive;
            s.shown = s.style;
            s.shownStamp = s.stamp;
            auto& root = nodes[s.root];
            if (s.alive)
                root.local = s.local;
            root.visible = s.alive && s.style.visible && s.style.opacity > 0;
        }
        dirty.clear();
        seen.swap(next);
        for (std::size_t i = 0; i < nodes.size(); ++i)
            nodes[i].world = seen[i];
        deformSeen = target.deform.revision;
        if (changed)
            ++version;
    }

    // Changes whenever update() moves a draw, (de)activates a slot or sees a
    // new deformation revision. Call touch() after editing draw bounds or
    // vertices directly.
    [[nodiscard]] std::uint64_t revision() const noexcept { return version; }
    void touch() noexcept { ++version; }

    [[nodiscard]] Policy policy(std::uint32_t mask) const noexcept { return {*this, mask}; }

    // Layers of draws outside every pool. Applies at once.
    [[nodiscard]] std::uint32_t sceneLayers() const noexcept { return fixedLayers; }
    void sceneLayers(std::uint32_t layers) noexcept { fixedLayers = layers; }

    // The committed gameplay rule shared by rendering and picking. It
    // excludes node hierarchy visibility, which each consumer reads live.
    [[nodiscard]] bool shows(std::size_t draw, std::uint32_t mask) const {
        detail::check(draw < drawSlot.size(), "Draw index is out of range");
        const auto i = drawSlot[draw];
        if (i == detail::none)
            return (fixedLayers & mask) != 0;
        const auto& s = slots[i];
        return s.active && s.shown.visible && s.shown.opacity > 0 && (s.shown.layers & mask) != 0;
    }
    // shows() plus the node hierarchy, walked without allocation. Checks only
    // the links it follows against the recorded topology.
    [[nodiscard]] bool visible(std::size_t draw, std::uint32_t mask) const {
        topology();
        if (!shows(draw, mask))
            return false;
        if (target.draws[draw].node != drawNode[draw])
            changedTopology();
        for (auto n = static_cast<int>(drawNode[draw]); n >= 0;) {
            const auto i = static_cast<std::size_t>(n);
            const auto& node = target.nodes[i];
            if (node.parent != parents[i])
                changedTopology();
            if (!node.visible)
                return false;
            n = parents[i];
        }
        return true;
    }

    [[nodiscard]] const Scene& scene() const noexcept { return target; }

  private:
    friend class Policy;
    friend class Picker;
    struct Slot {
        glm::mat4 local{1};
        Style style{}, shown{};
        std::uint64_t stamp = 0, shownStamp = 0;
        std::uint32_t root = 0, pool = 0, generation = 1;
        int parent = -1;
        bool alive = false, active = false, dirty = false;
    };
    struct PoolData {
        std::uint32_t first, count, live;
        std::vector<std::uint32_t> free;
    };

    Scene& target;
    std::uint32_t fixedLayers;
    std::uint64_t owner, version = 1, deformSeen = 0;
    std::vector<Slot> slots;
    std::vector<PoolData> pools;
    std::vector<std::uint32_t> nodeSlot, drawSlot, dirty;
    std::vector<int> parents;            // Recorded topology, validated at construction.
    std::vector<std::uint32_t> drawNode; // Node of each draw, likewise.
    std::vector<glm::mat4> seen, next;   // Committed worlds and update() scratch.

    [[noreturn]] static void changedTopology() {
        throw std::invalid_argument(
            "Scene topology changed after World construction. Rebuild the World, pickers and renderers");
    }
    // Constant time. Makes every recorded index safe to use on the live scene.
    void topology() const {
        if (target.nodes.size() != parents.size() || target.draws.size() != drawNode.size())
            changedTopology();
    }
    // Linear. Also finds edited parents and draw nodes.
    void structure() const {
        topology();
        for (std::size_t i = 0; i < parents.size(); ++i)
            if (target.nodes[i].parent != parents[i])
                changedTopology();
        for (std::size_t i = 0; i < drawNode.size(); ++i)
            if (target.draws[i].node != drawNode[i])
                changedTopology();
    }
    PoolData& resolve(const Pool& pool) { return pools[poolIndex(pool)]; }
    const PoolData& resolve(const Pool& pool) const { return pools[poolIndex(pool)]; }
    std::size_t poolIndex(const Pool& pool) const {
        detail::check(pool.owner == owner && pool.index < pools.size(),
                      "Pool belongs to another World or was never created");
        return pool.index;
    }
    std::uint32_t resolve(const Actor& a) const {
        detail::check(a.owner == owner && a.index < slots.size(),
                      "Actor belongs to another World or was never spawned");
        const auto& s = slots[a.index];
        detail::check(s.alive && s.generation == a.generation,
                      "Stale actor handle. The actor was destroyed or its slot respawned");
        return a.index;
    }
    // Validates the slot root only. update() checks its descendants.
    void placed(const Slot& s, const glm::mat4& local) const {
        topology();
        if (target.nodes[s.root].parent != s.parent)
            changedTopology();
        mesh_detail::transform(local);
        if (s.parent >= 0)
            mesh_detail::transform(target.nodes[static_cast<std::size_t>(s.parent)].world * local);
    }
    void mark(std::uint32_t i) {
        if (!slots[i].dirty) {
            slots[i].dirty = true;
            dirty.push_back(i); // Capacity reserved for every slot.
        }
    }
    void apply(unsigned id, std::uint32_t mask, DrawStyle& style) const {
        if (!shows(id, mask)) {
            style.visible = false;
            return;
        }
        const auto i = drawSlot[id];
        if (i == detail::none)
            return;
        const auto& look = slots[i].shown;
        style.base = glm::vec4(glm::vec3(style.base) * look.tint, style.base.a * look.opacity);
        style.emissive += look.flash;
        if (look.opacity < 1) {
            style.cutoffScale *= look.opacity; // Match base alpha so a cutout keeps its mask.
            style.blend = true;
            style.castsShadow = false;
        }
        if (look.unlit)
            style.detail.w = 1;
    }
    std::uint64_t history(unsigned id) const {
        const auto i = drawSlot[id];
        return i == detail::none ? 0 : slots[i].shownStamp;
    }
};

inline void Policy::configure(unsigned id, const Material&, DrawStyle& style) const {
    source->apply(id, layers, style);
}
inline std::uint64_t Policy::history(const Scene& scene, unsigned id) const {
    detail::check(&scene == &source->target && id < source->drawSlot.size(),
                  "Gameplay policy used with a renderer of another scene");
    return source->history(id);
}

// Same draw, triangle and bitwise distance, or both empty.
[[nodiscard]] inline bool same(const std::optional<MeshHit>& a, const std::optional<MeshHit>& b) noexcept {
    if (!a || !b)
        return !a && !b;
    return a->draw == b->draw && a->triangle == b->triangle &&
           std::memcmp(&a->distance, &b->distance, sizeof(float)) == 0;
}

// Indexed nearest-triangle picking over one World. Storage is sized at
// construction and reused, so refit(), rebuild() and queries do not allocate
// except to report an error.
class Picker {
  public:
    struct Stats {
        std::size_t draws = 0, nodes = 0, depth = 0;
        std::uint64_t revision = 0;
        bool stale = true;
    };

    explicit Picker(const World& world)
        : source(&world), nodeCount(world.scene().nodes.size()), drawCount(world.scene().draws.size()) {
        // Tree links are 32-bit and a tree holds at most 2n - 1 nodes. The
        // limit also keeps 2n - 1 representable in a 32-bit size_t.
        if (drawCount > maxDraws)
            throw std::length_error("Picker supports at most " + std::to_string(maxDraws) +
                                    " draws, the scene has " + std::to_string(drawCount));
        items.reserve(drawCount);
        centers.resize(drawCount);
        bounds.resize(drawCount);
        tree.reserve(drawCount ? 2 * drawCount - 1 : 1);
    }
    Picker(const World&&) = delete;

    // Recompute bounds of every scene draw and active slot draw from the
    // committed world matrices and refit the tree bottom up in O(n), keeping
    // its leaves. Rebuilds instead when the set of picked draws changed since
    // the last build or no valid tree exists. A failure leaves the picker
    // unusable until a later refit() or rebuild() succeeds.
    void refit() {
        topology();
        ready = false;
        if (!shaped || membershipChanged()) {
            rebuildTree();
            return;
        }
        const auto& scene = source->scene();
        for (std::size_t id = 0; id < drawCount; ++id)
            if (bounds[id].count) {
                mesh_detail::checkDraw(scene, scene.draws[id]);
                measure(scene, id);
            }
        // Children follow their parent in the array, so a reverse pass sees
        // both children before the parent.
        for (auto i = tree.size(); i-- > 0;) {
            auto& node = tree[i];
            if (node.count) {
                node.lo = bounds[items[node.start]].lo;
                node.hi = bounds[items[node.start]].hi;
                for (auto k = node.start + 1; k < node.start + node.count; ++k) {
                    node.lo = glm::min(node.lo, bounds[items[k]].lo);
                    node.hi = glm::max(node.hi, bounds[items[k]].hi);
                }
            } else {
                const auto& a = tree[i + 1];
                const auto& b = tree[node.right];
                node.lo = glm::min(a.lo, b.lo);
                node.hi = glm::max(a.hi, b.hi);
            }
        }
        built = source->revision();
        ready = true;
    }

    // Rebuild the tree from the committed world. refit() keeps the tree
    // shape, so call this after large relocations to restore query speed.
    // Same failure rule as refit().
    void rebuild() {
        topology();
        ready = false;
        rebuildTree();
    }

    [[nodiscard]] bool stale() const noexcept {
        return !ready || built != source->revision() || nodeCount != source->scene().nodes.size() ||
               drawCount != source->scene().draws.size();
    }
    [[nodiscard]] Stats stats() const noexcept { return {items.size(), tree.size(), depth, built, stale()}; }
    // Completed tree builds by refit() and rebuild() since construction.
    [[nodiscard]] std::uint64_t rebuildCount() const noexcept { return rebuilds; }

    // Nearest visible triangle among draws whose layers meet mask. ignore(draw)
    // returning true skips a draw. Throws when stale. Results equal linear().
    template <class Ignore>
        requires std::predicate<Ignore&, std::size_t>
    [[nodiscard]] std::optional<MeshHit> raycast(const Ray& ray, std::uint32_t mask, Ignore&& ignore) const {
        const auto frame = mesh_detail::rayFrame(ray);
        require();
        std::optional<MeshHit> hit;
        if (tree.empty())
            return hit;
        double limit = ray.distance;
        // A zero component gets no reciprocal. enter() tests it by containment.
        const auto reciprocal = [](double d) { return d == 0 ? 0.0 : 1 / d; };
        const glm::dvec3 inverse(reciprocal(frame.direction.x), reciprocal(frame.direction.y),
                                 reciprocal(frame.direction.z));
        struct Entry {
            std::uint32_t node;
            double entryDistance;
        };
        std::array<Entry, maxDepth + 1> stack; // At most one pending sibling per level.
        std::size_t top = 0;
        double t = 0;
        if (!enter(tree[0], frame, inverse, limit, t))
            return hit;
        stack[top++] = {0, t};
        const auto& scene = source->scene();
        while (top) {
            const auto [index, entryDistance] = stack[--top];
            if (entryDistance > limit)
                continue;
            const auto& node = tree[index];
            if (node.count) {
                for (std::uint32_t k = node.start; k < node.start + node.count; ++k) {
                    const auto id = items[k];
                    if (!source->visible(id, mask) || ignore(static_cast<std::size_t>(id)))
                        continue;
                    mesh_detail::checkDraw(scene, scene.draws[id]);
                    mesh_detail::intersect(scene, frame, id, limit, hit);
                }
                continue;
            }
            const std::uint32_t a = index + 1, b = node.right;
            double ta = 0, tb = 0;
            const bool ha = enter(tree[a], frame, inverse, limit, ta),
                       hb = enter(tree[b], frame, inverse, limit, tb);
            if (ha && hb) {
                const bool swap = tb < ta;
                stack[top++] = swap ? Entry{a, ta} : Entry{b, tb};
                stack[top++] = swap ? Entry{b, tb} : Entry{a, ta};
            } else if (ha)
                stack[top++] = {a, ta};
            else if (hb)
                stack[top++] = {b, tb};
        }
        return hit;
    }
    [[nodiscard]] std::optional<MeshHit> raycast(const Ray& ray, std::uint32_t mask) const {
        return raycast(ray, mask, [](std::size_t) { return false; });
    }

    // Reference result. Visits every draw in ascending order with the same
    // filters and exact test. Reads the live scene and needs no refit.
    template <class Ignore>
        requires std::predicate<Ignore&, std::size_t>
    [[nodiscard]] std::optional<MeshHit> linear(const Ray& ray, std::uint32_t mask, Ignore&& ignore) const {
        const auto frame = mesh_detail::rayFrame(ray);
        topology();
        const auto& scene = source->scene();
        std::optional<MeshHit> hit;
        double limit = ray.distance;
        for (std::size_t id = 0; id < drawCount; ++id) {
            mesh_detail::checkDraw(scene, scene.draws[id]);
            if (source->visible(id, mask) && !ignore(id))
                mesh_detail::intersect(scene, frame, id, limit, hit);
        }
        return hit;
    }
    [[nodiscard]] std::optional<MeshHit> linear(const Ray& ray, std::uint32_t mask) const {
        return linear(ray, mask, [](std::size_t) { return false; });
    }

  private:
    struct Box {
        glm::vec3 lo;
        std::uint32_t start = 0;
        glm::vec3 hi;
        std::uint32_t count = 0, right = 0;
    };
    static constexpr std::size_t leafSize = 4, maxDepth = 62, maxDraws = UINT32_MAX / 2;

    const World* source;
    std::size_t nodeCount, drawCount, depth = 0;
    std::uint64_t built = 0, rebuilds = 0;
    bool ready = false, shaped = false; // shaped: tree and items match the membership flags.
    std::vector<std::uint32_t> items;
    std::vector<glm::vec3> centers;
    // Per-draw world boxes. count is 1 when the draw was in items at the
    // last build and 0 otherwise. The tree uses its own start and count.
    std::vector<Box> bounds, tree;

    void topology() const {
        const auto& scene = source->scene();
        if (scene.nodes.size() != nodeCount || scene.draws.size() != drawCount)
            throw std::invalid_argument(
                "Picker topology mismatch. The scene has " + std::to_string(scene.nodes.size()) +
                " nodes and " + std::to_string(scene.draws.size()) + " draws, the picker was built for " +
                std::to_string(nodeCount) + " and " + std::to_string(drawCount) +
                ". Rebuild the World and Picker");
        source->topology();
    }
    void require() const {
        topology();
        if (!ready)
            throw std::logic_error(
                "Picker has no tree. Call refit() after World::update(), or after a failed "
                "refit once the scene is valid");
        if (built != source->revision())
            throw std::logic_error("Picker is stale. It was refit at world revision " +
                                   std::to_string(built) + " and the world is at revision " +
                                   std::to_string(source->revision()) +
                                   ". Call refit() after World::update() or World::touch()");
    }

    void measure(const Scene& scene, std::size_t id) {
        const auto& d = scene.draws[id];
        detail::check(glm::all(glm::lessThanEqual(d.minimum, d.maximum)),
                      "Draw has inverted or nonfinite local bounds");
        const glm::dmat4 m(scene.nodes[d.node].world);
        const glm::dvec3 lo(d.minimum), hi(d.maximum), c = (lo + hi) * .5, h = (hi - lo) * .5;
        const auto center = glm::dvec3(m * glm::dvec4(c, 1));
        const auto half = glm::abs(glm::dvec3(m[0])) * h.x + glm::abs(glm::dvec3(m[1])) * h.y +
                          glm::abs(glm::dvec3(m[2])) * h.z;
        const auto a = glm::abs(center);
        const double scale = (std::max)({a.x, a.y, a.z, half.x, half.y, half.z});
        // Keep the box conservative against float storage and the exact test.
        const auto pad = half + 1e-6 * (1 + scale);
        const auto low = glm::vec3(center - pad), high = glm::vec3(center + pad);
        if (!(mesh_detail::finite(low) && mesh_detail::finite(high) && mesh_detail::bounded(low) &&
              mesh_detail::bounded(high)))
            throw std::invalid_argument("Draw " + std::to_string(id) +
                                        " has nonfinite world bounds. Check its node transforms");
        bounds[id].lo = low;
        bounds[id].hi = high;
        centers[id] = glm::vec3(center);
    }

    // Scene draws and draws of active slots are picked.
    [[nodiscard]] bool member(std::size_t id) const noexcept {
        const auto slot = source->drawSlot[id];
        return slot == detail::none || source->slots[slot].active;
    }
    // Compares each draw, so swaps that keep the count are caught.
    [[nodiscard]] bool membershipChanged() const noexcept {
        for (std::size_t id = 0; id < drawCount; ++id)
            if (member(id) != (bounds[id].count != 0))
                return true;
        return false;
    }
    // Callers run topology() and clear ready first. On failure shaped stays
    // false, so the next refit() rebuilds.
    void rebuildTree() {
        shaped = false;
        items.clear();
        tree.clear();
        depth = 0;
        const auto& scene = source->scene();
        for (std::size_t id = 0; id < drawCount; ++id) {
            const bool picked = member(id);
            bounds[id].count = picked ? 1u : 0u;
            if (!picked)
                continue;
            mesh_detail::checkDraw(scene, scene.draws[id]);
            measure(scene, id);
            items.push_back(static_cast<std::uint32_t>(id)); // Capacity reserved for every draw.
        }
        if (!items.empty())
            build(0, static_cast<std::uint32_t>(items.size()), 1);
        shaped = true;
        ++rebuilds;
        built = source->revision();
        ready = true;
    }

    std::uint32_t build(std::uint32_t from, std::uint32_t to, std::size_t level) {
        depth = (std::max)(depth, level);
        if (level > maxDepth)
            throw std::logic_error("Picker tree exceeded its depth limit");
        const auto index = static_cast<std::uint32_t>(tree.size());
        tree.push_back({}); // Capacity reserved for 2n - 1 nodes.
        glm::vec3 lo = bounds[items[from]].lo, hi = bounds[items[from]].hi;
        glm::vec3 cmin = centers[items[from]], cmax = cmin;
        for (auto k = from + 1; k < to; ++k) {
            const auto id = items[k];
            lo = glm::min(lo, bounds[id].lo);
            hi = glm::max(hi, bounds[id].hi);
            cmin = glm::min(cmin, centers[id]);
            cmax = glm::max(cmax, centers[id]);
        }
        tree[index].lo = lo;
        tree[index].hi = hi;
        const auto spread = cmax - cmin;
        if (to - from <= leafSize) {
            tree[index].start = from;
            tree[index].count = to - from;
            return index;
        }
        const int axis = spread.x >= spread.y && spread.x >= spread.z ? 0 : spread.y >= spread.z ? 1 : 2;
        const auto mid = from + (to - from) / 2;
        const auto at = [&](std::uint32_t k) { return items.begin() + static_cast<std::ptrdiff_t>(k); };
        // Median split. Ties break by draw ID so the tree is deterministic.
        std::nth_element(at(from), at(mid), at(to), [&](std::uint32_t a, std::uint32_t b) {
            const float ca = centers[a][axis], cb = centers[b][axis];
            return ca < cb || (ca == cb && a < b);
        });
        build(from, mid, level + 1);
        const auto right = build(mid, to, level + 1);
        tree[index].right = right;
        return index;
    }

    // Slab test in double precision. Zero direction components test containment.
    static bool enter(const Box& box, const mesh_detail::RayFrame& f, const glm::dvec3& inverse, double limit,
                      double& entryDistance) {
        double t0 = 0, t1 = limit;
        for (int axis = 0; axis < 3; ++axis) {
            const double lo = box.lo[axis], hi = box.hi[axis], o = f.origin[axis];
            if (f.direction[axis] == 0) {
                if (o < lo || o > hi)
                    return false;
                continue;
            }
            double a = (lo - o) * inverse[axis], b = (hi - o) * inverse[axis];
            if (a > b)
                std::swap(a, b);
            t0 = (std::max)(t0, a);
            t1 = (std::min)(t1, b);
            if (t0 > t1)
                return false;
        }
        entryDistance = t0;
        return true;
    }
};
} // namespace raysynapse::render::game
