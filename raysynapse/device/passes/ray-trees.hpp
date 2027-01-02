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

namespace raysynapse::gpu::passes::rays {

// Which acceleration structures (trees) the shadow rays of a view need, and what a frame does with each: build, refit to a
// pose, rebuild in place, keep or drop. Each mesh has one tree. An animated draw has its own, because its pose is unique.
// The structures, their memory and the barriers belong to the backend.
//
// Memory: what a backend stores per tree. Default-constructed means empty.
template<class Memory>
class Trees {
  public:
    static constexpr unsigned NONE = UINT32_MAX;

    // Whether one refitted tree per frame is rebuilt. Refitting alone makes tracing slower over time.
    explicit Trees(bool again = true) : again(again) {}

    struct Mesh {
        std::uint64_t key = 0;
        std::uint32_t first = 0, count = 0, uses = 0; // Triangles in Scene::indices, and the number of draws that use it.
        std::uint32_t from = 0, size = 0;             // Triangles of its tree: all of them, or those of a lower level of detail.
        std::uint32_t low = 0, high = 0;              // Range of vertices when the tree was built.
        unsigned version = 0;                         // Unique for every tree.
        bool body = false, wanted = false, behind = false;
        bool built = false; // A submitted or open list has built its tree.
        bool renew = false; // The tree has another level of detail than `from`. pose() rebuilds it in place.
        Memory memory{};
    };
    struct Found {
        bool mapped = false;                  // Some casters are only in the shadow maps.
        std::uint64_t missing = 0, whole = 0; // Triangles to build, and triangles that their memory is for.
    };

    [[nodiscard]] Mesh& at(unsigned mesh) { return meshes[mesh]; }
    [[nodiscard]] const Mesh& at(unsigned mesh) const { return meshes[mesh]; }
    [[nodiscard]] std::span<const Mesh> all() const { return meshes; }
    [[nodiscard]] std::span<const unsigned> objects() const { return owners; } // The mesh of every object, in the order of find().
    [[nodiscard]] std::span<const unsigned> posed() const { return bodies; }   // The animated meshes of the view.
    [[nodiscard]] std::uint64_t triangles() const {
        std::uint64_t sum = 0;
        for (const auto& mesh : meshes)
            sum += mesh.built ? mesh.size / 3 : 0;
        return sum;
    }
    // Memory of dropped trees. Frames in flight can still read it.
    [[nodiscard]] std::vector<Memory> dropped() { return std::exchange(old, {}); }

    // Call after every edit, with the scene size before it. The backend then takes dropped(), since no view with rays may
    // follow.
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
    // The animated vertices changed. Call it also when this view does not trace.
    void moved() {
        for (auto& mesh : meshes)
            mesh.behind |= mesh.body;
    }
    // Call after submitting a list with everything that build() and pose() returned since the last call.
    void sent() noexcept { open.clear(); }
    // Call if that list was abandoned. New trees are discarded. The others are unchanged and have to be refitted again.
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

    // Call before find(), in every view with ray-traced shadows.
    void begin(const render::Scene& scene) {
        if (remap)
            follow(scene);
        owners.clear(), wanted.clear(), bodies.clear();
        for (auto& mesh : meshes)
            mesh.wanted = false;
    }
    // Visits every object that casts a ray-traced shadow, in draw order. `levels` is the level of detail that the pipeline
    // chose for animated draws, see detail::rayDraw.
    //   kind(id, material, instance)          the Caster of a draw, which decides who draws its shadow
    //   measure(mesh)                         computes the sizes for the level of detail in `from`, which pose() needs, and
    //                                         returns whether the memory of the tree is large enough
    //   object(id, mesh, caster, instance)    writes the instance for the GPU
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
    // The trees to build in this frame, and the vertices that they use. Returns false if some have to wait for the next
    // frame.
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
    void refuse() { wanted.clear(); } // Call if there is no memory for new trees.
    // The list builds this tree.
    Mesh& build(unsigned i) {
        auto& mesh = meshes[i];
        open.push_back({.mesh = i, .version = ++mesh.version, .first = true});
        mesh.built = true, mesh.behind = mesh.renew = false;
        return mesh;
    }

    // Number of trees of the view that do not match their pose. Excludes trees built in this frame.
    [[nodiscard]] std::size_t late() {
        std::erase_if(bodies, [&](unsigned i) { return !meshes[i].built || (!meshes[i].behind && !meshes[i].renew); });
        return bodies.size();
    }
    // Call after late(). A tree with another level of detail is rebuilt in place, and so is one more per frame if
    // requested.
    //   write(mesh, refit)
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
    // Selects the level of detail of an animated mesh for this frame.
    template<class Measure>
    void take(Mesh& mesh, const render::Draw& version, const Measure& measure) {
        if (mesh.from == version.firstIndex && mesh.size == version.indexCount)
            return;
        mesh.from = version.firstIndex, mesh.size = version.indexCount;
        if (!mesh.built)
            return;
        if (measure(mesh))
            mesh.renew = true;
        else // A level that is larger than its mesh.
            forget(mesh);
    }
    // The mesh of a draw. An animated draw has its own, whatever it shows.
    [[nodiscard]] static std::uint64_t keyOf(const render::Scene& scene, std::size_t id) {
        const auto& draw = scene.draws[id];
        return id >= scene.deform.firstDraw ? BODY | id : std::uint64_t(draw.firstIndex) << 32 | draw.indexCount;
    }
    // Drops trees without draws. Looks only at the draws of the edit, because streaming makes many edits per frame. New
    // meshes are found in follow(), which visits all draws before the next view with rays.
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
        if (now < before) // The indices have changed.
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
            if (mesh.first != draw.firstIndex || mesh.count != draw.indexCount) { // An animated draw that now shows another mesh.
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

} // namespace raysynapse::gpu::passes::rays
