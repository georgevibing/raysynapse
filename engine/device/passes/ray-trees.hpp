// SPDX-License-Identifier: MIT
#pragma once

#include "rays.hpp"
#include "../../render/scene.hpp"
#include "../../render/shadow-pages.hpp"
#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::gpu::passes::rays {

// Which trees the shadow rays of a view need, and what a frame does with each: build it, let it follow a pose, build it
// again in its place, keep it or drop it. Every different mesh has one tree. An animated draw has one of its own, because
// its pose is its own. The structures, their memory and the barriers are the adapter's.
//
// Memory is what an adapter keeps for one tree. A default one is empty.
template<class Memory>
class Trees {
  public:
    static constexpr unsigned NONE = UINT32_MAX;

    // Whether one tree of those that follow is built again each frame. A tree that only follows gets slower to trace.
    explicit Trees(bool again = true) : again(again) {}

    struct Mesh {
        std::uint64_t key = 0;
        std::uint32_t first = 0, count = 0, uses = 0; // Its triangles in Scene::indices, and how many draws have it.
        std::uint32_t from = 0, size = 0;             // Those that its tree has: all of them, or a simpler version of a body.
        std::uint32_t low = 0, high = 0;              // Its first and last vertex when the tree was built.
        unsigned version = 0;                         // Another one for every tree.
        bool body = false, wanted = false, behind = false;
        bool built = false; // A frame has built its tree.
        bool renew = false; // The tree still has another version than `from`. pose() has it built anew in the same place.
        Memory memory{};
    };
    struct Found {
        bool mapped = false;                  // The shadow maps alone hold some of the casters.
        std::uint64_t missing = 0, whole = 0; // Triangles to build, and those that their memory is for.
    };

    [[nodiscard]] Mesh& at(unsigned mesh) { return meshes[mesh]; }
    [[nodiscard]] const Mesh& at(unsigned mesh) const { return meshes[mesh]; }
    [[nodiscard]] std::span<const Mesh> all() const { return meshes; }
    [[nodiscard]] std::span<const unsigned> objects() const { return owners; } // The mesh of every object, as find() went.
    [[nodiscard]] std::span<const unsigned> posed() const { return bodies; }   // The bodies of the view.
    [[nodiscard]] std::uint64_t triangles() const {
        std::uint64_t sum = 0;
        for (const auto& mesh : meshes)
            sum += mesh.built ? mesh.size / 3 : 0;
        return sum;
    }
    // Memory that no tree needs any more. Frames on their way may still read it.
    [[nodiscard]] std::vector<Memory> dropped() { return std::exchange(old, {}); }

    // After every edit, with the size of the scene before it. An adapter then takes dropped(), as no view with rays may follow.
    void edited(const render::SceneEdit& change, std::size_t vertices, std::size_t indices, const render::Scene& scene) {
        remap = true;
        if (std::ranges::none_of(meshes, &Mesh::built))
            return;
        const auto touches = [](std::span<const render::SceneEdit::Range> ranges, std::uint64_t first, std::uint64_t end) {
            return std::ranges::any_of(ranges, [&](const auto& r) { return r.first < end && std::uint64_t(r.first) + r.count > first; });
        };
        const bool moved = touches(change.vertices, 0, vertices), other = touches(change.indices, 0, indices);
        if (moved || other || scene.vertices.size() < vertices)
            for (auto& mesh : meshes) {
                const bool shaped = moved && touches(change.vertices, mesh.low, std::uint64_t(mesh.high) + 1);
                if (mesh.built && ((other && (touches(change.indices, mesh.first, std::uint64_t(mesh.first) + mesh.count) ||
                                              touches(change.indices, mesh.from, std::uint64_t(mesh.from) + mesh.size))) ||
                                   (shaped && !mesh.body) || mesh.high >= scene.vertices.size()))
                    forget(mesh);
                mesh.behind |= mesh.body && shaped;
            }
        leave(change, scene);
    }
    // The animated vertices changed, whether or not this view traces.
    void moved() {
        for (auto& mesh : meshes)
            mesh.behind |= mesh.body;
    }
    // The list with everything that build() and pose() gave since the last call is on its way.
    void sent() noexcept { open.clear(); }
    // It never ran. The trees that it built from nothing are gone. The others are as they were, and have to follow again.
    void lost() {
        for (const auto& step : open) {
            auto& mesh = meshes[step.mesh];
            if (mesh.version != step.version)
                continue;
            if (step.first)
                forget(mesh);
            else
                mesh.behind = true, mesh.renew |= step.renews;
        }
        open.clear();
    }

    // Before find(), in every view that asks for rays.
    void begin(const render::Scene& scene) {
        if (remap)
            follow(scene);
        owners.clear(), wanted.clear(), bodies.clear();
        for (auto& mesh : meshes)
            mesh.wanted = false;
    }
    // Every object that throws a shadow of rays, in the order of the draws. `levels` is Pipeline's choice for the animated
    // draws, see detail::rayDraw.
    //   kind(id, material, instance)          the Caster of a draw, which says who holds its shadow
    //   measure(mesh)                         takes the measures of a body for the version that `from` tells now, which
    //                                         pose() needs, and says whether the memory of its tree has room for it
    //   object(id, mesh, caster, instance)    writes it for the graphics card
    template<class Kind, class Measure, class Object>
    [[nodiscard]] Found find(const render::Scene& scene, std::span<const render::Instance> instances,
                             std::span<const render::shadows::State> casters, std::span<const std::uint8_t> levels, const Kind& kind,
                             const Measure& measure, const Object& object) {
        Found found;
        for (unsigned id = 0; id < meshOf.size(); ++id) {
            if (meshOf[id] == NONE || !casters[id].visible || !casters[id].castsShadow)
                continue;
            const Caster chosen = kind(id, scene.materials[scene.draws[id].material], instances[id]);
            if (chosen.holder != Holder::rays) {
                found.mapped |= chosen.holder == Holder::maps;
                continue;
            }
            auto& mesh = meshes[meshOf[id]];
            if (!mesh.wanted) {
                mesh.wanted = true;
                if (mesh.body) {
                    bodies.push_back(meshOf[id]);
                    take(mesh, detail::rayDraw(scene, casters[id], levels, id), measure);
                }
                if (!mesh.built)
                    wanted.push_back(meshOf[id]), found.missing += mesh.size / 3, found.whole += mesh.count / 3;
            }
            owners.push_back(meshOf[id]);
            object(id, std::as_const(mesh), chosen, instances[id]);
        }
        return found;
    }
    // The trees that this frame builds, with the vertices that they reach. False when some have to wait for the next one.
    bool share(const render::Scene& scene, std::vector<unsigned>& still, std::vector<unsigned>& animated) {
        std::uint64_t sum = 0;
        bool all = true;
        for (const auto i : wanted) {
            auto& mesh = meshes[i];
            if (!admit(sum, mesh.size / 3)) {
                all = false;
                continue;
            }
            sum += mesh.size / 3;
            if (mesh.first > scene.indices.size() || mesh.count > scene.indices.size() - mesh.first)
                throw std::invalid_argument("The triangles of a ray tree lie outside of Scene::indices");
            const auto [low, high] = std::ranges::minmax(std::span(scene.indices).subspan(mesh.first, mesh.count));
            mesh.low = low, mesh.high = high;
            (mesh.body ? animated : still).push_back(i);
        }
        return all;
    }
    void refuse() { wanted.clear(); } // Without memory for new trees.
    // The list builds this one.
    Mesh& build(unsigned i) {
        auto& mesh = meshes[i];
        open.push_back({.mesh = i, .version = ++mesh.version, .first = true});
        mesh.built = true, mesh.behind = mesh.renew = false;
        return mesh;
    }

    // How many trees of the view are behind their pose. A tree that this frame has built is not.
    [[nodiscard]] std::size_t late() {
        std::erase_if(bodies, [&](unsigned i) { return !meshes[i].built || (!meshes[i].behind && !meshes[i].renew); });
        return bodies.size();
    }
    // After late(). A tree that takes another version is built again in its place, and so is one a frame when asked to.
    //   write(mesh, follows)
    template<class Write>
    void pose(const Write& write) {
        ++turn;
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            auto& mesh = meshes[bodies[i]];
            open.push_back({.mesh = bodies[i], .version = mesh.version, .renews = mesh.renew});
            write(mesh, !mesh.renew && !(again && i == turn % bodies.size()));
            mesh.behind = mesh.renew = false;
        }
    }

  private:
    static constexpr std::uint64_t BODY = 1ull << 63;
    struct Step { // What the open list does to a tree.
        unsigned mesh = 0, version = 0;
        bool first = false, renews = false;
    };

    std::unordered_map<std::uint64_t, unsigned> known;
    std::vector<Mesh> meshes;
    std::vector<unsigned> spare, meshOf, wanted, bodies, owners;
    std::vector<Memory> old;
    std::vector<Step> open;
    std::size_t turn = 0;
    bool again, remap = true;

    void forget(Mesh& mesh) {
        if (mesh.built)
            old.push_back(std::move(mesh.memory));
        mesh.memory = {};
        mesh.built = mesh.renew = false;
        ++mesh.version;
    }
    // The version of a body that this frame traces.
    template<class Measure>
    void take(Mesh& mesh, const render::Draw& version, const Measure& measure) {
        if (mesh.from == version.firstIndex && mesh.size == version.indexCount)
            return;
        mesh.from = version.firstIndex, mesh.size = version.indexCount;
        if (!mesh.built)
            return;
        if (measure(mesh))
            mesh.renew = true;
        else // A version that is larger than its mesh.
            forget(mesh);
    }
    // The mesh of a draw. An animated draw keeps its own, whatever it shows.
    [[nodiscard]] static std::uint64_t keyOf(const render::Scene& scene, std::size_t id) {
        const auto& draw = scene.draws[id];
        return id >= scene.deform.firstDraw ? BODY | id : std::uint64_t(draw.firstIndex) << 32 | draw.indexCount;
    }
    // Trees that lost their last draw go. This looks at the draws of the edit alone, as a world that streams has many edits in
    // a frame. Meshes that are new wait for follow(), which goes through all draws before the next view with rays.
    void leave(const render::SceneEdit& change, const render::Scene& scene) {
        std::vector<unsigned> left;
        const auto update = [&](std::size_t id) {
            if (const auto mesh = std::exchange(meshOf[id], NONE); mesh != NONE && !--meshes[mesh].uses)
                left.push_back(mesh);
            const auto& draw = scene.draws[id];
            const auto place = known.find(keyOf(scene, id));
            if (place == known.end() || meshes[place->second].first != draw.firstIndex || meshes[place->second].count != draw.indexCount)
                return;
            ++meshes[place->second].uses, meshOf[id] = place->second;
        };
        const auto before = meshOf.size(), now = scene.draws.size();
        if (now < before) // The numbers are other ones.
            return follow(scene);
        meshOf.resize(now, NONE);
        for (auto id = before; id < now; ++id)
            update(id);
        for (const auto& range : change.draws)
            for (std::size_t id = range.first, end = std::min<std::size_t>(id + range.count, now); id < end; ++id)
                update(id);
        for (const auto mesh : left)
            if (!meshes[mesh].uses)
                forget(meshes[mesh]);
    }
    void follow(const render::Scene& scene) {
        for (auto& mesh : meshes)
            mesh.uses = 0;
        meshOf.assign(scene.draws.size(), NONE);
        for (unsigned id = 0; id < scene.draws.size(); ++id) {
            const auto& draw = scene.draws[id];
            if (!draw.indexCount || draw.indexCount % 3)
                continue;
            const auto key = keyOf(scene, id);
            auto [place, added] = known.try_emplace(key, 0);
            if (added) {
                if (spare.empty())
                    spare.push_back(unsigned(meshes.size())), meshes.emplace_back();
                place->second = spare.back();
                spare.pop_back();
                auto& mesh = meshes[place->second];
                const auto version = mesh.version;
                mesh = {};
                mesh.key = key, mesh.version = version, mesh.body = id >= scene.deform.firstDraw;
                mesh.first = mesh.from = draw.firstIndex, mesh.count = mesh.size = draw.indexCount;
            }
            auto& mesh = meshes[place->second];
            if (mesh.first != draw.firstIndex || mesh.count != draw.indexCount) { // An animated draw that shows something else.
                forget(mesh);
                mesh.first = mesh.from = draw.firstIndex, mesh.count = mesh.size = draw.indexCount;
            }
            ++mesh.uses;
            meshOf[id] = place->second;
        }
        for (unsigned i = 0; i < meshes.size(); ++i)
            if (auto& mesh = meshes[i]; !mesh.uses && mesh.count) {
                known.erase(mesh.key);
                forget(mesh);
                mesh.count = 0;
                spare.push_back(i);
            }
        remap = false;
    }
};

} // namespace engine::gpu::passes::rays
