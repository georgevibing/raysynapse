// SPDX-License-Identifier: MIT
#include "../lobe-maps.hpp"
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse;
using gpu::detail::LobePlan;
using Pair = LobePlan::Pair;
using Place = LobePlan::Place;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

int add(render::Scene& scene, std::string name, unsigned size, std::uint8_t value, render::Format format = render::Format::rgba8) {
    scene.textures.push_back({std::move(name), size, size, 1, format, std::vector<std::uint8_t>(size * size * 4, value)});
    return int(scene.textures.size()) - 1;
}
render::Scene prepared(unsigned materials) {
    render::Scene scene;
    scene.materials.resize(materials);
    for (unsigned m = 0; m < materials; ++m)
        scene.materials[m].name = "material " + std::to_string(m);
    return scene;
}
LobePlan planned(render::Scene& scene) {
    (void)render::bindMaterials(scene);
    (void)render::bindLobeMaps(scene);
    return LobePlan(scene);
}

void packed() {
    auto scene = prepared(5);
    const int cloth = add(scene, "cloth", 4, 10, render::Format::srgb8), rough = add(scene, "rough", 4, 20), glass = add(scene, "glass", 2, 30),
              coat = add(scene, "coat", 8, 40), coatRough = add(scene, "coat rough", 8, 50), bumps = add(scene, "bumps", 8, 60);
    auto& velvet = scene.materials[1].lobes;
    velvet.sheenColour = glm::vec3(.5f), velvet.sheenColourMap = cloth, velvet.sheenRoughnessMap = rough;
    auto& window = scene.materials[2].lobes;
    window.transmission = 1, window.transmissionMap = glass, window.specularMap = window.specularColourMap = rough;
    auto& car = scene.materials[3].lobes;
    car.coatRoughness = .2f, car.coatMap = coat, car.coatRoughnessMap = coatRough, car.coatNormalMap = bumps;
    auto& same = scene.materials[4].lobes;
    same = velvet, same.coatRoughness = .2f, same.coatRoughnessMap = coatRough, same.specularMap = rough;
    const auto plan = planned(scene);
    const auto none = render::plainLobeMaps(scene);
    require(plan.packed && !plan.coatsLimited && plan.rows.size() == 5, "Every pair fits one image");
    require(plan.plain == LobePlan::Row{{{none[0]}, {none[1]}, {none[3]}, {none[5]}, {none[6]}, {none[8]}}}, "The neutral maps by their places");
    require(plan.rows[0] == plan.plain, "A material without lobes binds the neutral maps");
    require(plan.pairs == std::vector<Pair>{{cloth, rough, false}, {coat, coatRough, true}, {-1, rough, false}}, "Two materials share a pair");
    require(plan.rows[1][1].pair == 0 && plan.rows[4][1].pair == 0 && plan.rows[4][3].pair == 2, "The place of a pair");
    require(plan.rows[2][0] == Place{unsigned(glass)} && plan.rows[2][3] == Place{unsigned(rough)}, "One image for two maps binds as it is");
    require(plan.rows[3][4].pair == 1 && plan.rows[3][5] == Place{unsigned(bumps)}, "A coat with all of its maps");
    require(plan.rows[4][4] == Place{unsigned(coatRough)} && plan.rows[4][5] == plan.plain[5], "The roughness of a coat alone");

    const auto both = plan.together(scene, plan.pairs[0]);
    require(both.format == render::Format::srgb8 && both.width == 4 && both.bytes[0] == 10 && both.bytes[2] == 10 && both.bytes[3] == 20,
            "The colour with the other map in its alpha");
    const auto alpha = plan.together(scene, plan.pairs[2]);
    require(alpha.bytes[0] == 255 && alpha.bytes[3] == 20, "A missing colour is white");
    const auto lacquer = plan.together(scene, plan.pairs[1]);
    require(lacquer.width == 8 && lacquer.bytes[0] == 40 && lacquer.bytes[1] == 50, "Strength in red and roughness in green");
}

void unpacked() {
    auto scene = prepared(3);
    const int small = add(scene, "small", 2, 1), large = add(scene, "large", 4, 2);
    auto& cloth = scene.materials[0].lobes;
    cloth.sheenColour = glm::vec3(1), cloth.sheenColourMap = small, cloth.sheenRoughnessMap = large;
    auto& window = scene.materials[1].lobes;
    window.transmission = 1, window.specularMap = large, window.specularColourMap = large;
    auto plan = planned(scene);
    require(!plan.packed && plan.pairs.empty() && !plan.coatsLimited, "Maps of two sizes never share an image");
    const auto maps = render::boundLobeMaps(scene);
    for (std::size_t m = 0; m < maps.size(); ++m)
        for (std::size_t i = 0; i < LobePlan::PLACES; ++i)
            require(plan.rows[m][i] == Place{maps[m][i]}, "Each of the first six maps has its own place");
    window.coatRoughness = .1f, window.coatNormalMap = small;
    plan = planned(scene);
    require(plan.coatsLimited, "No room for the maps of a coat");
    // A material without lobes decides nothing.
    cloth.sheenColour = glm::vec3(0);
    require(planned(scene).packed && !planned(scene).coatsLimited, "The rest fits");
}

// A compressed image that holds both maps of a pair binds as it is, like one of plain texels, and the coats keep their maps.
void compressed() {
    for (const auto format : {render::Format::rgba8, render::Format::bc7, render::Format::bc7srgb, render::Format::astc4x4}) {
        auto scene = prepared(3);
        const int both = add(scene, "both", 4, 200, format), other = add(scene, "other", 4, 100);
        auto& cloth = scene.materials[0].lobes;
        cloth.sheenColour = glm::vec3(1), cloth.sheenRoughness = .5f, cloth.sheenColourMap = cloth.sheenRoughnessMap = both;
        auto& window = scene.materials[1].lobes;
        window.transmission = 1, window.specularColourMap = window.specularMap = both;
        auto& car = scene.materials[2].lobes;
        car.coatRoughness = .2f, car.coatMap = car.coatRoughnessMap = both;
        auto plan = planned(scene);
        require(plan.packed && !plan.coatsLimited && plan.pairs.empty(), "One image for both maps shares nothing");
        require(plan.rows[0][1] == Place{unsigned(both)} && plan.rows[1][3] == Place{unsigned(both)} && plan.rows[2][4] == Place{unsigned(both)}, "It binds as it is");
        if (format == render::Format::rgba8)
            continue;
        cloth.sheenRoughnessMap = other;
        plan = planned(scene);
        require(!plan.packed && plan.coatsLimited, "Two images, one of them compressed, stay apart");
    }
}

void coats() {
    auto scene = prepared(2);
    const int small = add(scene, "small", 2, 1), large = add(scene, "large", 4, 2);
    auto& car = scene.materials[1].lobes;
    car.coatRoughness = .1f, car.coatMap = small, car.coatRoughnessMap = large, car.coatNormalMap = small;
    auto plan = planned(scene);
    require(plan.packed && plan.coatsLimited && plan.pairs.empty(), "Two maps of a coat that cannot share an image");
    require(plan.rows[1][4] == plan.plain[4] && plan.rows[1][5] == plan.plain[5], "Such a coat draws evenly");
    car.coatRoughnessMap = small;
    plan = planned(scene);
    require(!plan.coatsLimited && plan.pairs.empty() && plan.rows[1][4] == Place{unsigned(small)} && plan.rows[1][5] == Place{unsigned(small)}, "One image for both");
}

void edits() {
    auto scene = prepared(2);
    const int cloth = add(scene, "cloth", 4, 1), rough = add(scene, "rough", 4, 2), glass = add(scene, "glass", 4, 3), other = add(scene, "other", 4, 4);
    scene.materials[0].lobes.sheenColour = glm::vec3(1);
    scene.materials[0].lobes.sheenColourMap = cloth, scene.materials[0].lobes.sheenRoughnessMap = rough;
    scene.materials[0].lobes.transmissionMap = glass;
    const auto first = planned(scene);
    const auto reads = [&](int map) { return first.reads([&](unsigned id) { return id == unsigned(map); }); };
    require(reads(cloth) && reads(rough) && reads(glass) && !reads(other), "The maps that the materials show");
    require(planned(scene) == first && first.extends(first) && first.serves(scene), "Nothing changed");
    scene.materials.resize(4);
    require(planned(scene).extends(first) && planned(scene) != first && !first.serves(scene), "Plain materials more");
    const auto four = planned(scene);
    scene.materials[3].lobes.transmissionMap = glass;
    require(four.serves(scene) && planned(scene) == four, "A map that a material without lobes does not show");
    for (const int wrong : {-2, int(scene.textures.size())}) {
        scene.materials[3].lobes.transmissionMap = wrong;
        require(!four.serves(scene), "A plan hides a map that is not in the scene");
    }
    scene.materials[3].lobes.transmissionMap = glass;
    scene.materials[3].lobes.transmission = 1;
    require(!planned(scene).extends(first) && !four.serves(scene), "One with a map more");
    scene.materials.resize(1);
    require(!planned(scene).extends(first), "One material less");
    scene.materials.resize(2);
    scene.materials[0].lobes.transmissionMap = other;
    require(!planned(scene).extends(first) && !first.serves(scene), "Another map");
    scene.materials[0].lobes.transmissionMap = other + 1000;
    try {
        (void)LobePlan(scene);
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("A map that is not in the scene was accepted");
}

void images() {
    using Images = gpu::detail::LobeImages<int, std::string>;
    LobePlan plan;
    plan.pairs = {{0, 1, false}, {-1, 1, false}, {0, 1, true}};
    std::vector<int> views{10, 11, 12};
    std::vector<Pair> made;
    const auto shown = [&](unsigned map) { return views.at(map); };
    const auto make = [&](std::span<const Pair> pairs) {
        std::vector<std::string> result;
        for (const auto& pair : pairs) {
            made.push_back(pair);
            result.push_back("image " + std::to_string(made.size()));
        }
        return result;
    };
    const Images first(plan, {}, shown, make);
    require(made == plan.pairs && first.at(plan.pairs[0]) == "image 1" && first.at(plan.pairs[2]) == "image 3", "One image for each pair");
    const Images second(plan, first, shown, make);
    require(made.size() == 3 && second.at(plan.pairs[1]) == "image 2", "An image stays with its maps");
    views[0] = 20;
    const Images third(plan, second, shown, make);
    require(made.size() == 5 && made[3] == plan.pairs[0] && made[4] == plan.pairs[2] && third.at(plan.pairs[0]) == "image 4" && third.at(plan.pairs[1]) == "image 2",
            "Another first map makes its pairs again and no others");
    views[1] = 21;
    const Images fourth(plan, third, shown, make);
    require(made.size() == 8 && fourth.at(plan.pairs[1]) == "image 7", "Another second map");
    const auto dropped = plan.pairs[2];
    plan.pairs.pop_back();
    const Images fifth(plan, fourth, shown, make);
    try {
        (void)fifth.at(dropped);
    } catch (const std::out_of_range&) {
        return;
    }
    throw std::runtime_error("An image without a reader stayed");
}
} // namespace

int main() {
    try {
        packed();
        unpacked();
        compressed();
        coats();
        edits();
        images();
        std::cout << "Lobe map tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
