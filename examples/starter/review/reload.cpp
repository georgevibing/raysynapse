// SPDX-License-Identifier: MIT
// A CPU regression for the starter. Pass the built robot.pack and an unused output folder.
#include "host/world.hpp"
#include "host/resolution.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace fs = std::filesystem;
static void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
static void write(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    check(bool(out), "Could not write fixture");
}
int main(int argc, char** argv) try {
    using R = host::Preset;
    static_assert(!host::parseQuality(L"auto"));
    static_assert(host::parseQuality(L"low") == R::low);
    static_assert(host::parseQuality(L"medium") == R::medium && host::parseQuality(L"balanced") == R::medium);
    static_assert(host::parseQuality(L"high") == R::high && host::parseQuality(L"full") == R::high);
    bool rejectedQuality = false;
    try {
        (void)host::parseQuality(L"unknown");
    } catch (const std::invalid_argument&) {
        rejectedQuality = true;
    }
    check(rejectedQuality, "Unknown quality should be rejected");
    static_assert(host::chooseResolution(std::nullopt) == R::medium);
    static_assert(host::chooseResolution(0) == R::low);
    static_assert(host::chooseResolution(1ull << 30) == R::medium);
    static_assert(host::chooseResolution(4ull << 30) == R::high);
    check(host::renderSize(3840, 2160, R::low) == std::pair{1280u, 720u}, "Low cap changed");
    check(host::renderSize(2560, 1440, R::medium) == std::pair{1920u, 1080u}, "Medium cap changed");
    check(host::renderSize(2160, 3840, R::high) == std::pair{1440u, 2560u}, "Portrait cap changed");
    check(host::renderSize(320, 180, R::medium) == std::pair{320u, 180u}, "Small windows must stay small");
    check(argc == 3, "Usage: starter-reload <compiled robot.pack> <new directory>");
    const auto data = host::readFile(argv[1]);
    check(!data.empty(), "Use the starter's compiled robot.pack");
    const std::string robot(reinterpret_cast<const char*>(data.data()), data.size());
    const auto walk = robot.find("Walk");
    check((robot.starts_with("SKIN0001") || robot.starts_with("SKIN0002")) && walk != std::string::npos &&
              robot.find("Walk", walk + 4) == std::string::npos,
          "Expected the starter's original robot.pack with one Walk clip");
    auto revised = robot;
    revised.replace(walk, 4, "Pace");
    const fs::path content(argv[2]), models = content / "models";
    check(fs::create_directory(content) && fs::create_directory(models), "Use a fresh output directory");
    const std::string hero = "scene 1\nmodel\t1.6 0 0 0 0\trobot.pack\tidle=0\twalk=1\twave=1\n";
    const std::string prop = "model\t1.2 -1 0 0 0\tprop.pack\n";
    const auto scene = models / "scene.txt";
    write(models / "robot.pack", robot);
    write(scene, hero);
    host::World w(content);
    const auto player = w.models.at(0).object;
    const auto model = w.models[0].model;
    check(w.stage.clip(model, "Idle") == 0 && w.stage.clip(model, "Walk") == 1, "Expected Idle then Walk");

    // A second world has identical slot numbers. Its handles must never mutate this world.
    host::World other(content);
    const auto foreign = other.models.at(0).model;
    const auto foreignPlayer = other.models[0].object;
    check(foreign.slot == model.slot && foreign.version == model.version && foreignPlayer.slot == player.slot &&
              foreignPlayer.version == player.version,
          "The test needs matching slots and versions");
    auto isolated = [&] {
        check(!w.stage.loaded(foreign) && !w.stage.alive(foreignPlayer) && !w.stage.remove(foreignPlayer) &&
                  !w.stage.unload(foreign),
              "A foreign handle reached the running game");
        bool refused = false;
        try {
            (void)w.stage.spawn(foreign);
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        check(refused && other.stage.alive(foreignPlayer), "A model belongs to the stage that loaded it");
    };
    isolated();
    const auto left = w.stage.spawn(w.models[0].model, w.placed(w.models[0], {1, 0, 0}, .3f));
    check(w.stage.tint(left, {.5f, .75f, 1}), "Space copy");
    w.play(w.models[0], "wave", 0);
    w.animate(.125f);
    check(w.stage.player(player) && w.stage.player(player)->time() > 0, "Custom action did not advance");
    const auto time = w.stage.player(player)->time();
    const auto where = w.stage.where(left);
    auto retained = [&] {
        check(w.stage.alive(left) && w.stage.where(left) == where, "Space copy lost");
        check(w.models.at(0).model == model && w.models[0].object == player && w.stage.alive(player), "Player replaced");
        const auto* playing = w.stage.player(player);
        check(playing && playing->clip() == 1 && playing->time() == time, "Action or time changed");
    };

    // Shader rebuilds ask for a file reload even when no pack changed.
    w.reload(content, true);
    isolated();
    retained();
    const auto normal = w.stage.budget();
    auto tight = normal;
    tight.draws = w.stage.stats().draws;
    w.stage.budget(tight);
    const auto remap = "scene 1\nmodel\t1.1 0 0 0 0\trobot.pack\tidle=0\twalk=1\twave=0\n";
    write(scene, remap);
    w.reload(content, false);
    check(w.models[0].clipOf("wave") == 0 && w.models[0].size == 1.1f, "Action or size edit missed");
    retained();
    const auto wetting = [&] { return w.stage.materials(model)[0].wetting; };
    write(scene, hero + "material\t0 1 1 1 1 0 0 0 0 0\trobot.pack\t" + w.stage.materials(model)[0].name + "\t3\n");
    w.reload(content, false);
    check(wetting() == engine::render::Wetting::foliage, "Wetting edit missed");
    write(scene, hero);
    w.reload(content, false);
    check(wetting() == engine::render::Wetting::automatic, "The wetting of the file did not come back");
    check(w.models[0].clipOf("wave") == 1, "Original action was not restored");
    retained();
    w.stage.budget(normal);

    write(models / "prop.pack", robot);
    write(scene, hero + prop + prop);
    w.reload(content, true);
    retained();
    const auto first = w.models.at(1).object, second = w.models.at(2).object;
    check(first != second, "Duplicate placements aliased");
    w.reload(content, true);
    check(first == w.models[1].object && second == w.models[2].object, "Repeated placement changed");
    write(models / "prop.pack", revised);
    w.reload(content, true);
    retained();
    check(!w.stage.alive(first) && !w.stage.alive(second), "Same-size prop edit missed");
    check(w.stage.clip(w.models[1].model, "Pace") == 1, "New prop was not used");

    // A later rejection must leave both the old and reused entries alive.
    const auto old = w.models[1].object;
    const auto count = w.stage.stats();
    write(models / "prop.pack", robot);
    write(scene, hero + prop + "model\t1 0 0 0 0\tmissing.pack\n");
    bool refused = false;
    try {
        w.reload(content, true);
    } catch (const std::runtime_error& error) {
        refused = std::string_view(error.what()).contains("missing.pack");
    }
    const auto after = w.stage.stats();
    check(refused && w.stage.alive(old) && count.objects == after.objects && count.models == after.models,
          "Partial reload leaked a model or dropped an old one");
    retained();
    write(scene, hero);
    w.reload(content, true);
    retained();
    check(!w.stage.alive(old), "Removed model survived");
    write(models / "robot.pack", revised);
    w.reload(content, true);
    check(!w.stage.alive(left) && !w.stage.alive(player) && !w.stage.loaded(model), "Changed player kept stale handles");
    isolated();
    check(w.stage.clip(w.models[0].model, "Pace") == 1, "Replacement did not load");
    std::cout << "Stage isolation, shader reload, duplicate placements, changed prop, rollback and replacement passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
