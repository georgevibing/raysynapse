// SPDX-License-Identifier: MIT
// A CPU regression for the starter. Pass the built robot.pack and an unused output folder.
#include "host/world.hpp"
#include "host/resolution.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
// Plays seconds of frames on a display of hz. cost is the milliseconds of a frame at the first step. fixed is the part
// that no step makes shorter. Returns the steps in the order in which they were chosen.
static std::vector<unsigned> play(host::Pace& pace, float seconds, float hz, float cost, float fixed = 0) {
    std::vector<unsigned> chosen;
    const float refresh = 1000 / hz;
    for (float time = 0; time < seconds * 1000;) {
        const float work = std::max(fixed, cost * host::steps[pace.step()].work);
        const float ms = std::ceil(work / refresh - .001f) * refresh;
        time += ms;
        if (pace.frame(ms))
            chosen.push_back(pace.step());
    }
    return chosen;
}
static void checkQuality() {
    using R = host::Preset;
    using Steps = std::vector<unsigned>;
    static_assert(host::firstStep(R::high) == 0 && host::firstStep(R::medium) == 2 && host::firstStep(R::low) == 4);
    for (const auto& step : host::steps) { // Each step takes less time than the one above it.
        check(step.picture > 0 && step.picture <= 1 && step.rate >= 60, "A step has an unusable size or rate");
        check(&step == host::steps || (step.work < (&step - 1)->work && step.preset <= (&step - 1)->preset), "Steps are out of order");
    }
    for (const auto preset : {R::low, R::medium, R::high}) // A chosen preset has the pixels of the window.
        check(host::steps[host::firstStep(preset)].picture == 1, "A preset draws fewer pixels than the window has");
    check(host::renderSize(3840, 2160) == std::pair{3840u, 2160u}, "A 4K window must keep its pixels");
    check(host::renderSize(2160, 3840, .5f) == std::pair{1080u, 1920u}, "A share applies to each side");
    check(host::renderSize(16384, 4096) == std::pair{8192u, 2048u}, "A picture stays inside the texture limit");
    check(host::renderSize(4, 4, .67f) == std::pair{16u, 16u}, "A picture keeps the smallest size");
    const double most = host::mostPixels(std::nullopt); // As in a browser.
    check(host::renderSize(5120, 2880, 1, most) == std::pair{5120u, 2880u}, "A 5K window must keep its pixels");
    const auto [width, height] = host::renderSize(6016, 3384, 1, most);
    check(width > 5000 && double(width) * height * 54 <= double(raysynapse::gpu::detail::targetBudget), "The images of a 6K window must fit the memory");
    check(host::renderSize(6016, 3384, 1, host::mostPixels(4ull << 30)) == std::pair{6016u, 3384u}, "With free memory a 6K window keeps its pixels");

    host::Pace fast(0, 120);
    check(play(fast, 60, 120, 7).empty(), "A fast card keeps High at 120 Hz");
    host::Pace middle(0, 120);
    check(play(middle, 300, 120, 12) == Steps{1, 0, 1}, "High gives up one step for 120 frames a second and tries again once");
    host::Pace limited(0, 120);
    check(play(limited, 60, 120, 5, 15) == Steps{1, 0}, "The step returns where fewer pixels do not help");
    host::Pace paced(0, 60); // The processor takes 24 ms, which the display shows as one and two refreshes in turn.
    unsigned changes = 0;
    for (unsigned i = 0; i < 7200; ++i) // Three minutes. The second try comes after one.
        changes += paced.frame(i % 2 ? 1000 / 30.f : 1000 / 60.f);
    check(changes == 4 && paced.step() == 0, "A processor that sets the pace must not make the quality swing");
    host::Pace usual(0, 60);
    check(play(usual, 60, 60, 12).empty(), "The same card keeps High at 60 Hz");
    host::Pace slow(0, 60);
    check(play(slow, 8, 60, 40) == Steps{1, 3}, "A slow card draws a smaller scene, then the first lower preset that fits");
    check(play(slow, 60, 60, 12) == Steps{2}, "Once it is fast again, the scene gets its size back and the preset stays");
    host::Pace guess(2, 60);
    check(play(guess, 60, 60, 12).empty() && guess.step() == 2, "Auto never goes up to another preset during play");
    host::Pace steep(0, 60);
    check(play(steep, 5, 60, 25) == Steps{1} && play(steep, 60, 60, 25) == Steps{0, 1}, "A step that fails is tried once");
    check(play(steep, 300, 60, 25).empty(), "A step that failed is not tried again");
    steep.resize(60);
    check(play(steep, 60, 60, 25) == Steps{0, 1}, "Another window size allows one more try");
    host::Pace upscaled(0, 60); // A smaller scene changes nothing then.
    upscaled.upscaling(true);
    check(play(upscaled, 60, 60, 25) == Steps{4} && upscaled.step() == 4, "With an upscaler Auto goes on to the next preset");
    upscaled.upscaling(false);
    check(upscaled.step() == 4, "The preset stays when the player turns the upscaler off");
    host::Pace smaller(1, 60);
    smaller.upscaling(true);
    check(smaller.step() == 1, "An upscaler changes no step");
    smaller.upscaling(false);
    check(smaller.step() == 1, "The size of the scene stays when the player turns the upscaler off");
    host::Pace paused(0, 60);
    for (unsigned i = 0; i < 1000; ++i) { // Programs compile, or the window is minimized.
        paused.pause();
        check(!paused.frame(200), "A frame after a pause counts");
    }
    check(!paused.frame(5000) && !paused.frame(5000) && paused.step() == 0, "Two long gaps are not a slow card");
}
// Plays the frame times of pace.txt, as reach.test.mjs does with pacer() of the browser page.
static void checkSameRules() {
    std::ifstream file(fs::path(__FILE__).parent_path() / "pace.txt");
    std::optional<host::Pace> pace;
    std::vector<std::pair<unsigned, unsigned>> chosen;
    unsigned frame = 0, runs = 0;
    for (std::string line; std::getline(file, line);) {
        std::istringstream words(line);
        std::string word;
        words >> word;
        if (word == "display") {
            float hz = 60;
            unsigned first = 0;
            words >> hz >> first;
            pace.emplace(first, hz);
            pace->upscaling(bool(words >> word));
            chosen.clear();
            frame = 0;
        } else if (word == "frames") {
            unsigned times = 0;
            words >> times;
            std::vector<float> list;
            for (float ms = 0; words >> ms;)
                list.push_back(ms);
            for (; times; --times)
                for (const float ms : list) {
                    ++frame;
                    if (pace->frame(ms))
                        chosen.emplace_back(frame, pace->step());
                }
        } else if (word == "changes") {
            std::vector<std::pair<unsigned, unsigned>> expected;
            unsigned at = 0, step = 0;
            for (char colon = 0; words >> at >> colon >> step;)
                expected.emplace_back(at, step);
            check(chosen == expected, ("Other steps than in pace.txt, run " + std::to_string(++runs)).c_str());
        }
    }
    check(runs == 9, "pace.txt was not read");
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
    checkQuality();
    checkSameRules();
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
    check(wetting() == raysynapse::render::Wetting::foliage, "Wetting edit missed");
    write(scene, hero);
    w.reload(content, false);
    check(wetting() == raysynapse::render::Wetting::automatic, "The wetting of the file did not come back");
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
