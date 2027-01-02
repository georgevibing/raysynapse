// SPDX-License-Identifier: MIT
#pragma once

#include "../../passes/scene-draws.hpp"
#include <memory>
#include <stdexcept>

// The same lists of draws for the loop over a scene and for the recorder of each adapter.
namespace raysynapse::gpu::test {

inline void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

// Objects 0 to 2 are copies of a mesh, 3 is another mesh of their material, and 4 and 5 are copies in the next one. Each
// of 6 and 7 has a mesh of its own. The material of 8 has no program. 9 and 10 stand for the clusters of their kinds.
struct DrawLists {
    static constexpr unsigned missing = 3;
    render::Scene scene;
    std::vector<unsigned> all{0, 1, 2, 3, 4, 5, 6, 7, 8};
    hidden::Plan plan;
    std::vector<unsigned> bits, own, stand;
    clusters::Current now;
    FrameStats::Pass counts;
    static constexpr std::uint64_t argumentBytes = 1024;

    DrawLists() {
        scene.materials.resize(6);
        const auto add = [&](unsigned material, unsigned mesh) {
            scene.draws.push_back({.material = material, .firstIndex = 300 * mesh, .indexCount = 300});
        };
        for (const auto [material, mesh] : {std::pair{0u, 0u}, {0u, 0u}, {0u, 0u}, {0u, 1u}, {1u, 0u}, {1u, 0u}, {2u, 2u}, {2u, 3u},
                                            {missing, 0u}, {4u, 4u}, {5u, 4u}})
            add(material, mesh);
    }
    // A crowd. Each robot has 17 parts of five materials, in the order of its model, and each part is a mesh of its own.
    static constexpr std::array robotParts{0u, 0u, 1u, 0u, 2u, 2u, 4u, 0u, 1u, 4u, 4u, 5u, 0u, 1u, 5u, 2u, 2u};
    explicit DrawLists(unsigned robots) {
        scene.materials.resize(6);
        all.clear();
        for (unsigned robot = 0; robot < robots; ++robot)
            for (const auto material : robotParts) {
                const auto number = unsigned(scene.draws.size());
                scene.draws.push_back({.material = material, .firstIndex = 300 * number, .indexCount = 300});
                all.push_back(number);
            }
    }
    // The object test of a view whose last frame showed `shown`.
    void test(hidden::Round round, unsigned shown) {
        plan.begin(scene.draws.size());
        for (const auto id : all)
            plan.add(id, {}, 100);
        plan.expect(std::array{shown}, bits);
        plan.enter(round);
    }
    // The lists of a view with clusters: those of the camera, and one changed shadow page where 9 stands still and 10 moves.
    [[nodiscard]] clusters::Lists picked() const {
        auto mesh = std::make_shared<render::clusters::Data>();
        mesh->head.roots = mesh->head.depth = mesh->head.pages = 1;
        mesh->records.resize(3);
        mesh->words.resize(100);
        mesh->pages.push_back(100);
        render::clusters::Set set;
        set.meshes = {mesh};
        clusters::Store store(4 * 5000, 16);
        store.follow(set);
        store.turn(0);
        std::vector<clusters::Choice> choices(scene.draws.size(), clusters::Choice{.mesh = 1});
        choices[9].mesh = choices[10].mesh = 0;
        std::vector<render::Instance> instances(scene.draws.size());
        clusters::Lists lists;
        lists.begin(scene.draws.size(), scene.materials.size());
        auto ids = with();
        const auto add = [&](std::vector<unsigned>& some) { lists.add(store, 100, scene, instances, choices, some, [](unsigned) { return 0u; }); };
        add(ids);
        std::vector<unsigned> still{0, 9}, movers{10};
        lists.page(0, 10, 1000);
        add(still);
        add(movers);
        return lists;
    }
    void collect(clusters::Current::Rounds rounds) {
        const auto lists = picked();
        now.enter(lists, clusters::Lists::CAMERA, scene.draws.size(), rounds);
        require(now.any() && now.bin(9) == 0 && now.bin(10) == 1, "Two kinds have clusters");
    }
    // The numbers of what an adapter binds. Materials 0 and 1 share a program, as most of a scene does, and so do 2 and 4.
    static constexpr std::uint64_t collects = 100;
    [[nodiscard]] static constexpr std::uint64_t table(unsigned material, bool gathers) { return 1 + material + (gathers ? collects : 0); }
    [[nodiscard]] static constexpr std::uint64_t program(unsigned material, bool gathers) {
        return table(material == 1 ? 0 : material == 4 ? 2 : material, gathers);
    }
    // A pass draws one list for each program. 2 and 4 are terrain, with layers of their own beside the maps. All others find
    // the same there, as the pictures of a game or the copy of the scene.
    const std::vector<std::vector<unsigned>> runs{{0, 1, 2, 3, 4, 5}, {6, 7, 9}, {10}};
    [[nodiscard]] static constexpr std::uint64_t beside(unsigned material) { return material == 2 || material == 4 ? 300 + material : 200; }
    void fitsBeside(unsigned object, std::uint64_t bound) const {
        require(bound == beside(scene.draws.at(object).material), "Another surface's layers or pictures");
    }
    // What is bound when an object draws.
    void fits(unsigned object, std::uint64_t bound, std::uint64_t maps, bool gathers) const {
        const auto material = scene.draws.at(object).material;
        require(bound, "A draw without a program");
        require(bound == program(material, gathers), "The program of another material");
        require(maps == table(material, gathers), "The table of another material");
    }
    // The object that a command for clusters stands for.
    [[nodiscard]] static unsigned stands(std::uint64_t at) {
        require(at >= 4ull * clusters::DRAW_ARGS && at < 4ull * clusters::DRAW_ARGS + 80, "Another command");
        return 9 + unsigned((at - 4ull * clusters::DRAW_ARGS) / 20 % 2);
    }
    [[nodiscard]] std::vector<unsigned> with() const {
        auto ids = all;
        ids.insert(ids.end(), {9, 10});
        return ids;
    }
    // Record `ids` once. The counts begin anew.
    template<class To, class Select>
    void record(To& to, std::span<const unsigned> ids, Select&& select, bool tested = false, bool collected = false) {
        counts = {};
        const passes::GatheredDraws gathered{now, 2, argumentBytes, own, stand};
        passes::record(to, {scene.draws, true, tested ? &plan : nullptr, &counts, collected ? &gathered : nullptr}, ids,
                       [&](unsigned material, bool stands, auto& surface) { surface = select(material, stands); });
    }
};

// How often a recorder calls its API.
struct Calls {
    unsigned programs = 0, tables = 0, beside = 0, indices = 0, numbers = 0, constants = 0, draws = 0, indirect = 0;
    bool operator==(const Calls&) const = default;
};

} // namespace raysynapse::gpu::test
