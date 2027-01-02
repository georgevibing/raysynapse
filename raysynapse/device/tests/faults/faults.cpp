// SPDX-License-Identifier: MIT
// Refuses, delays or loses one call of the graphics API at a time, then draws on and compares with a run that had no
// fault. Every case runs a second time without its fault and has to notice that.
#include "../../passes/visibility.hpp"
#include "../pictures/test-scene.hpp"
#include "../pictures/test-sky.hpp"
#include "../workers.hpp"
#include "calls.hpp"
#ifdef RAYSYNAPSE_VULKAN
#include "../../vulkan/surface.hpp"
#else
#include "../../d3d12/context.hpp"
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace calls = gpu::test::calls;
namespace fs = std::filesystem;
using calls::Call;
using Event = calls::Event;
using Kind = Event::Kind;
using Picture = std::vector<char>;
#ifdef RAYSYNAPSE_VULKAN
constexpr bool vulkan = true;
#else
constexpr bool vulkan = false;
#endif

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}
template <class... Values> void say(const char* format, Values... values) {
    std::printf("  ");
    std::printf(format, values...);
    std::printf("\n");
    std::fflush(stdout); // A crash would take it along.
}
// The message of the exception, or nothing.
std::string failure(const std::function<void()>& action) {
    try {
        action();
    } catch (const std::exception& error) {
        return *error.what() ? error.what() : "Unknown";
    }
    return {};
}
unsigned count(const std::vector<Event>& events, Kind kind, std::uint64_t owner = 0) {
    return unsigned(std::ranges::count_if(events, [&](const Event& e) { return e.kind == kind && (!owner || e.owner == owner); }));
}

struct Lab {
    gpu::Config config;
    fs::path output;
    bool faulty = true; // The control leaves the fault out.

    void refuse(Call call, unsigned skip = 0, long code = 0) const {
        if (faulty) calls::refuse(call, skip, code);
    }
    // No video memory is available until calls::refused().
    void fill() const {
        if (faulty) calls::refuse(Call::create, 0, 0, ~0u);
    }
    void hold() const {
        if (faulty) calls::hold();
    }
};

const gpu::Lighting light{.clear = {.025f, .05f, .08f, 1}, .ambient = glm::vec3(.08f), .direction = {1, 0, 1}, .radiance = glm::vec3(3)};
const gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0};

gpu::Quality stock() {
    return {.shadowResolution = 256, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false};
}

// Each frame blends into the history of those before it. A lost or a doubled frame changes the picture.
gpu::Quality lasting() {
    auto quality = stock();
    quality.temporalScale = gpu::TemporalScale::native;
    return quality;
}

Picture bytesOf(const fs::path& path) { // And removes the capture.
    std::ifstream in(path, std::ios::binary);
    Picture bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    in.close();
    fs::remove(path);
    require(!bytes.empty(), "The capture is empty");
    return bytes;
}

struct Game {
    explicit Game(const Lab& owner, gpu::Quality choice = lasting(), void* window = nullptr,
                  render::Scene world = gpu::test::receiverAndBlocker())
        : lab(owner), quality(std::move(choice)), scene(std::move(world)) {
        auto config = lab.config;
        config.window = window;
        view = gpu::test::camera(config);
        if (quality.upscale || quality.temporalScale != gpu::TemporalScale::off) view.sampling = render::Sampling::temporal;
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
    }
    void place(unsigned step) {
        scene.nodes[1].local[3].x = .4f - .05f * float(step);
        scene.updateWorld();
    }
    void draw(unsigned step, const gpu::Effects& chosen = effects) {
        place(step);
        pipeline->draw(view, light, chosen);
    }
    void draw(unsigned first, unsigned end) {
        for (; first < end; ++first) draw(first);
    }
    Picture picture() const {
        const auto path = lab.output / "frame.png";
        pipeline->capture(path);
        return bytesOf(path);
    }
    const Lab& lab;
    gpu::Quality quality;
    render::Scene scene;
    render::ViewInput view;
    std::unique_ptr<gpu::Pipeline> pipeline;
};

void same(const Picture& a, const Picture& b, const char* what) {
    if (a == b) return;
    std::size_t bytes = 0; // Captures are not compressed, so this says how much differs.
    for (std::size_t i = 0; i < (std::min)(a.size(), b.size()); ++i) bytes += a[i] != b[i];
    throw std::runtime_error(std::string(what) + " differs from the run without a fault in " + std::to_string(bytes) + " bytes");
}

constexpr unsigned frames = 6;
// A run without a fault. The library starts its history again after a frame that it reported as failed, because the game
// may go on elsewhere. `again` is the frame where this run does the same on request.
Picture run(const Lab& lab, unsigned again, unsigned first = 0) {
    Game game(lab);
    game.draw(first, again);
    if (again) game.pipeline->reset();
    game.draw((std::max)(first, again), frames);
    return game.picture();
}
const Picture& clean(const Lab& lab, unsigned again = 0) {
    static std::map<unsigned, Picture> pictures;
    if (pictures.empty()) {
        pictures[0] = run(lab, 0);
        require(pictures[0] != run(lab, 0, 1), "The picture does not depend on the frames before it");
    }
    auto& picture = pictures[again];
    if (picture.empty()) {
        picture = run(lab, again);
        require(picture != pictures[0], "The picture does not depend on a new history");
    }
    return picture;
}

// Opens the held queue from another thread after a while and leaves a mark, for calls that wait.
struct Opener {
    explicit Opener(std::chrono::milliseconds delay = std::chrono::milliseconds(250))
        : thread([delay] {
              std::this_thread::sleep_for(delay);
              calls::mark(1);
              calls::release();
          }) {}
    std::jthread thread;
};
// What the device destroyed before the mark.
unsigned early(const std::vector<Event>& events, std::uint64_t owner) {
    const auto end = std::ranges::find(events, Kind::mark, &Event::kind);
    require(end != events.end(), "The queue was not opened");
    return unsigned(std::count_if(events.begin(), end, [&](const Event& e) { return e.kind == Kind::destroy && e.owner == owner; }));
}

// ---- Frames that fail.
// Direct3D 12 cannot tell whether the queue took a frame that failed at its very end, so that pipeline has ended.
bool ended(Game& game, unsigned step) {
    const auto error = failure([&] { game.draw(step); });
    if (error.empty()) return false;
    require(!vulkan && error.contains("Recreate"), "The next frame failed: " + error);
    say("Next frame: %s", error.c_str());
    return true;
}
void retry(const Lab& lab) {
    unsigned total = 0;
    {
        Game game(lab);
        game.draw(0, 3);
        (void)calls::fallible();
        game.draw(3);
        total = calls::fallible();
    }
    require(total, "A frame has no call that can fail");
    unsigned thrown = 0;
    for (unsigned i = 0; i < total; ++i) {
        auto game = std::make_unique<Game>(lab);
        game->draw(0, 3);
        lab.refuse(Call::any, i);
        const auto error = failure([&] { game->draw(3); });
        require(calls::refused(), "The fault did not happen");
        unsigned restart = error.empty() ? 0 : 3;
        if (!error.empty()) {
            ++thrown;
            say("Call %u of %u refused: %s", i + 1, total, error.c_str());
            if (ended(*game, 3)) {
                require(error.contains("Close"), "A frame that never reached the queue ended the pipeline");
                game.reset();
                game = std::make_unique<Game>(lab);
                game->draw(0, 4);
                restart = 0;
            }
        }
        game->draw(4, frames);
        same(game->picture(), clean(lab, restart), "The repeated frame");
    }
    require(thrown, "No refusal reached the game");
    say("%u abandoned frames repeated, %u refusals absorbed", thrown, total - thrown);
}

void failedSubmit(const Lab& lab) {
    unsigned restart = 3;
    auto game = std::make_unique<Game>(lab);
    game->draw(0, 3);
    const auto device = calls::device();
    (void)calls::take();
    lab.refuse(Call::submit);
    const auto error = failure([&] { game->draw(3); });
    const auto events = calls::take();
    require(calls::refused() && !error.empty(), "The fault did not happen");
    require(!count(events, Kind::submit) && !count(events, Kind::destroy, device), "The refused submission still had an effect");
    say("Refused: %s", error.c_str());
    if (ended(*game, 3)) {
        (void)calls::take();
        game.reset();
        game = std::make_unique<Game>(lab);
        game->draw(0, 4);
        restart = 0;
    } else {
        require(count(calls::take(), Kind::submit, device) == 1, "The repeated frame was not submitted once");
    }
    game->draw(4, frames);
    same(game->picture(), clean(lab, restart), "The picture after the refusal");
}

void partialUpload(const Lab& lab) {
    const auto change = [](Game& game) {
        for (auto& vertex : game.scene.vertices) vertex.position.y *= .8f;
        for (auto& draw : game.scene.draws) draw.minimum.y *= .8f, draw.maximum.y *= .8f;
        const render::SceneEdit::Range vertices[]{{0, 2}, {2, 2}}, draws[]{{0, 1}, {1, 1}};
        return render::SceneEdit{.vertices = {}, .draws = {}}, std::pair{std::to_array(vertices), std::to_array(draws)};
    };
    const auto edit = [](Game& game, const auto& parts) { (void)game.pipeline->edit({.vertices = parts.first, .draws = parts.second}); };
    Picture pictures[2]; // The second starts its history again.
    unsigned total = 0;
    for (auto& wanted : pictures) {
        Game game(lab);
        game.draw(0, 3);
        const auto before = game.picture();
        const auto parts = change(game);
        (void)calls::fallible();
        edit(game, parts);
        if (&wanted == &pictures[1]) game.pipeline->reset();
        game.draw(3);
        total = calls::fallible();
        game.draw(4, frames);
        wanted = game.picture();
        require(wanted != before, "The upload does not change the picture");
    }
    unsigned thrown = 0;
    for (unsigned i = 0; i < total; ++i) {
        auto owner = std::make_unique<Game>(lab);
        owner->draw(0, 3);
        const auto parts = change(*owner);
        lab.refuse(Call::any, i);
        std::string error = failure([&] { edit(*owner, parts); });
        const bool during = !error.empty();
        bool again = false;
        if (during) edit(*owner, parts);
        const auto later = failure([&] { owner->draw(3); });
        require(calls::refused(), "The fault did not happen");
        if (!later.empty()) {
            error = later;
            again = true;
        }
        if (!error.empty()) {
            ++thrown;
            say("Call %u of %u refused %s: %s", i + 1, total, during ? "in the upload" : "in the frame that takes it", error.c_str());
        }
        if (!later.empty() && ended(*owner, 3)) {
            require(error.contains("Close"), "A frame that never reached the queue ended the pipeline");
            again = false;
            owner.reset();
            owner = std::make_unique<Game>(lab);
            owner->draw(0, 3);
            edit(*owner, change(*owner));
            owner->draw(3);
        }
        owner->draw(4, frames);
        same(owner->picture(), pictures[again], "The repeated upload");
    }
    require(thrown, "No refusal reached the game");
}

// ---- Views and the HUD.
struct Views {
    explicit Views(const Lab& lab, void* window = nullptr) : game(lab, lasting(), window) {
        const std::array<gpu::RenderTarget, 2> sizes{{{96, 64}, {96, 64}}};
        game.pipeline->setTargets(sizes);
        game.pipeline->setHud(monitors());
        feed = game.view;
        feed.width = 96, feed.height = 64;
    }
    static gpu::Hud monitors() {
        gpu::Hud hud;
        hud.target(0, {8, 8, 96, 64}).target(1, {120, 8, 96, 64});
        return hud;
    }
    void render(unsigned target, unsigned step) {
        game.place(step + target);
        game.pipeline->renderTo(target, feed, light, effects);
    }
    void frame(unsigned step) {
        render(0, step);
        render(1, step);
        game.draw(step);
    }
    Game game;
    render::ViewInput feed;
};
// The second view of frame `again` starts its history again.
Picture cleanViews(const Lab& lab, unsigned again = 4) {
    Views views(lab);
    for (unsigned i = 0; i < 4; ++i) {
        views.render(0, i);
        views.feed.cut = i == again;
        views.render(1, i);
        views.feed.cut = false;
        views.game.draw(i);
    }
    return views.game.picture();
}

// One more material needs larger tables, the views included. Each of them is refused in turn. The game takes its change
// back and draws as before, and the same edit works later.
void editRefusal(const Lab& lab) {
    const auto change = [](Views& views) {
        views.game.scene.materials.push_back({.name = "another", .base = {.1f, .7f, .2f, 1}});
        views.game.scene.draws[1].material = 2;
    };
    const auto back = [](Views& views) {
        views.game.scene.materials.pop_back();
        views.game.scene.draws[1].material = 1;
    };
    const auto edit = [](Views& views) {
        const render::SceneEdit::Range blocker{1, 1};
        (void)views.game.pipeline->edit({.draws = {&blocker, 1}});
    };
    unsigned made = 0, thrown = 0;
    for (;; ++made) {
        Views views(lab), plain(lab);
        const auto step = [&](unsigned i, const char* what) {
            views.frame(i), plain.frame(i);
            same(views.game.picture(), plain.game.picture(), what);
        };
        step(0, "The picture before");
        change(views);
        lab.refuse(Call::table, made);
        const auto error = failure([&] { edit(views); });
        if (!calls::refused()) {
            require(error.empty(), "The edit failed without a refusal: " + error);
            break;
        }
        require(made < 100, "The edit makes more than a hundred tables");
        if (error.empty()) continue;
        ++thrown;
        say("Table %u refused: %s", made + 1, error.c_str());
        back(views);
        step(1, "The picture after the refusal");
        change(views), change(plain);
        edit(views), edit(plain);
        step(2, "The picture after the edit");
        step(3, "The picture after that");
    }
    require(thrown, "No refusal reached the game");
}

void viewsRefusal(const Lab& lab) {
    const auto wanted = cleanViews(lab);
    Views views(lab);
    if (!lab.faulty) views.render(0, 0), views.render(1, 0);
    (void)calls::take();
    const auto error = failure([&] { views.game.draw(0); });
    const auto events = calls::take();
    require(!error.empty(), "The HUD showed a view that nobody drew");
    require(!count(events, Kind::submit) && !count(events, Kind::draw) && !count(events, Kind::dispatch) && !count(events, Kind::copy),
            "The refused frame reached the graphics card");
    say("Refused without a draw, dispatch, copy or submission: %s", error.c_str());
    for (unsigned i = 0; i < 4; ++i) views.frame(i);
    same(views.game.picture(), wanted, "The picture after the refusal");
}

void viewsPartial(const Lab& lab) {
    const auto wanted = cleanViews(lab, 2);
    require(wanted != cleanViews(lab), "The picture does not depend on the history of the second view");
    // The last call that can fail and leaves a pipeline that goes on. On Direct3D 12 it is not the one that closes the
    // list, and the debug layer adds calls of its own.
    for (unsigned last = 1;; ++last) {
        Views views(lab);
        views.frame(0);
        views.frame(1);
        (void)calls::take();
        (void)calls::fallible();
        views.render(0, 2);
        const auto total = calls::fallible();
        require(count(calls::take(), Kind::submit) == 1, "The first view was not submitted once");
        lab.refuse(Call::any, total - last);
        const auto error = failure([&] { views.render(1, 2); });
        const auto events = calls::take();
        require(calls::refused() && !error.empty(), "The fault did not happen");
        require(!count(events, Kind::submit), "The second view reached the queue");
        require(!vulkan || count(events, Kind::draw), "The second view did not fail after it was recorded");
        say("Second view recorded %u draws and was refused: %s", count(events, Kind::draw), error.c_str());
        if (const auto stopped = failure([&] { views.render(1, 2); }); !stopped.empty()) {
            require(!vulkan && last < 3, "The second view cannot be drawn again: " + stopped);
            continue;
        }
        views.game.draw(2);
        views.frame(3);
        return same(views.game.picture(), wanted, "The picture after the second view failed");
    }
}

render::GlyphQuad paint(render::GlyphSheet& sheet, unsigned x, unsigned y, unsigned size, float left) {
    for (unsigned row = 0; row < size; ++row)
        for (unsigned column = 0; column < size; ++column) sheet.coverage[std::size_t(y + row) * sheet.size + x + column] = 255;
    sheet.writes.push_back({x, y, size, size});
    const float unit = 1.f / float(sheet.size);
    return {{left, 12, float(size), float(size)}, {float(x) * unit, float(y) * unit, float(size) * unit, float(size) * unit}};
}
// Rows of images that this frame copied.
std::vector<std::pair<std::uint64_t, std::uint64_t>> rows(const std::vector<Event>& events) {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> result;
    for (const auto& e : events)
        if (e.kind == Kind::copy && e.b) result.emplace_back(e.a, e.b);
    return result;
}
struct Failing final : gpu::LastPass {
    void draw(const Frame&) override { throw std::runtime_error("The pass of the host failed"); }
};
void hudRetry(const Lab& lab) {
    auto quality = lasting();
    quality.outputPass = true;
    Failing pass;
    auto failing = effects;
    failing.lastPass = &pass;
    Picture pictures[2];
    for (const bool faulty : {false, true}) {
        auto sheet = std::make_shared<render::GlyphSheet>();
        sheet->size = render::GlyphSheet::minSize;
        sheet->coverage.assign(std::size_t(sheet->size) * sheet->size, 0);
        std::vector<render::GlyphQuad> quads{paint(*sheet, 8, 8, 16, 12)};
        Game game(lab, quality);
        const auto show = [&] {
            gpu::Hud hud;
            hud.glyphs(sheet, quads, {0, 0}, {1, .3f, .1f, 1});
            game.pipeline->setHud(hud);
        };
        show();
        game.draw(0, 2);
        quads.push_back(paint(*sheet, 8, 96, 16, 40));
        show();
        (void)calls::take();
        if (faulty) {
            // On Direct3D 12 the last call that can fail comes before the HUD or ends the pipeline. There the last pass fails.
            if (vulkan) lab.refuse(Call::close);
            const auto error = failure([&] { game.draw(2, lab.faulty && !vulkan ? failing : effects); });
            const auto failed = rows(calls::take());
            require((!vulkan || calls::refused()) && !error.empty(), "The fault did not happen");
            game.draw(2);
            const auto repeated = rows(calls::take());
            game.draw(3);
            const auto after = rows(calls::take());
            // Direct3D 12 forgets every row that it ever copied, so it may repeat more than the failed frame had.
            require(!failed.empty() && (vulkan ? failed == repeated : std::ranges::all_of(failed, [&](const auto& row) {
                return std::ranges::any_of(repeated, [&](const auto& other) {
                    return other.first <= row.first && other.first + other.second >= row.first + row.second;
                });
            })), "The repeated frame did not copy the rows of the failed one");
            require(after.empty(), "The rows were copied again after they arrived");
            for (const auto* list : {&failed, &repeated})
                for (const auto& [first, height] : *list)
                    say("The %s frame copied rows %llu to %llu", list == &failed ? "failed" : "repeated", static_cast<unsigned long long>(first), static_cast<unsigned long long>(first + height));
        } else {
            game.pipeline->reset();
            game.draw(2, 4);
        }
        pictures[faulty] = game.picture();
    }
    same(pictures[1], pictures[0], "The HUD after the retry");
}
// The last pass of the game throws once under low clouds. The sky goes on from the view before, as if nothing had happened.
void skyRetry(const Lab& lab) {
    auto quality = stock(); // Without a history of the picture, which would begin again with a cut.
    quality.openSky = quality.outputPass = true;
    Failing pass;
    constexpr unsigned lost = 24;
    Picture pictures[2][2]; // The frame after the lost one, and one five frames later.
    for (const bool fails : {false, true}) {
        auto chosen = effects;
        auto& sky = chosen.openSky;
        sky = {.tier = render::SkyTier::low, .sun = {.6f, .8f, .5f}, .stars = 0};
        Game game(lab, quality);
        game.view.camera.forward = glm::normalize(glm::vec3(0, .4f, -1));
        game.view.cut = true;
        game.draw(0, chosen);
        gpu::test::settleClearAir(*game.pipeline, game.view, light, chosen);
        const auto clear = game.picture();
        sky.clouds = {.cover = .8f, .heaps = .45f, .height = 1200, .thickness = 1100};
        gpu::test::waitForClouds(*game.pipeline, game.view, light, chosen);
        require(game.picture() != clear, "The sky has no clouds");
        game.view.cut = false;
        for (unsigned i = 1; i <= lost + 5; ++i) {
            sky.time = i / 60.;
            if (fails && i == lost) {
                auto failing = chosen;
                failing.lastPass = lab.faulty ? &pass : nullptr;
                const auto error = failure([&] { game.draw(i, failing); });
                require(!error.empty(), "The fault did not happen");
                say("View %u under clouds was lost: %s", i, error.c_str());
            }
            game.draw(i, chosen);
            if (i == lost) pictures[fails][0] = game.picture();
        }
        pictures[fails][1] = game.picture();
    }
    same(pictures[1][0], pictures[0][0], "The sky after the lost view");
    same(pictures[1][1], pictures[0][1], "The sky five frames later");
}

// ---- Fields.
gpu::Quality simulated(bool graph = false) {
    auto quality = stock();
    quality.field = {1, 257, graph};
    return quality;
}
using Snapshot = std::array<glm::vec4, 2>;
void simulate(Game& game, unsigned step, std::uint64_t tag, float input = .25f, bool reset = false) {
    const std::array inputs{glm::vec4(input)};
    game.place(step);
    game.pipeline->drawField(game.view, {.inputs = inputs, .steps = reset ? 0u : 1u, .reset = reset, .copy = {tag, 255, 2}}, light, effects);
}
bool poll(Game& game, std::uint64_t tag, Snapshot& data) { return game.pipeline->pollField(tag, data); }
Snapshot read(Game& game, std::uint64_t tag) {
    Snapshot data{};
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!poll(game, tag, data)) {
        require(std::chrono::steady_clock::now() < end, "The copy of the field did not arrive");
        std::this_thread::yield();
    }
    return data;
}
std::array<Snapshot, 3> cleanField(const Lab& lab, float input = .25f) {
    Game game(lab, simulated());
    std::array<Snapshot, 3> result;
    for (unsigned i = 0; i < 3; ++i) {
        simulate(game, i, i + 1, input);
        result[i] = read(game, i + 1);
    }
    require(result[0] != result[1] && result[1] != result[2], "The field does not change from step to step");
    return result;
}

void fieldMapFailure(const Lab& lab) {
    const auto wanted = cleanField(lab);
    Game game(lab, simulated());
    simulate(game, 0, 1);
    Snapshot old = read(game, 1), data = old;
    // Vulkan maps the memory when a frame first asks for this copy, Direct3D 12 when the game reads it.
    simulate(game, 1, 2);
    std::string error;
    if (vulkan) {
        lab.refuse(Call::map);
        error = failure([&] { simulate(game, 2, 3); });
        require(calls::refused() && !error.empty(), "The fault did not happen");
        require(read(game, 2) == wanted[1], "The copy before the fault changed");
        simulate(game, 2, 3);
    } else {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        lab.refuse(Call::map);
        for (bool arrived = false; error.empty() && !arrived;) {
            error = failure([&] { arrived = poll(game, 2, data); });
            require(std::chrono::steady_clock::now() < end, "The copy of the field did not arrive");
        }
        require(calls::refused() && !error.empty(), "The fault did not happen");
        require(data == old, "The refused read changed the bytes of the game");
        require(read(game, 2) == wanted[1], "The copy was lost with the refused read");
        simulate(game, 2, 3);
    }
    say("Refused: %s", error.c_str());
    require(read(game, 3) == wanted[2], "The next copy is wrong");
    say("The copies of steps 2 and 3 arrived whole");
}

void fieldDelayedDestruction(const Lab& lab) {
    auto game = std::make_unique<Game>(lab, simulated());
    game->draw(0);
    const auto device = calls::device();
    lab.hold();
    simulate(*game, 1, 1);
    require(calls::pending(), "The copy had already arrived");
    Snapshot data{};
    require(!poll(*game, 1, data), "A copy arrived from a held queue");
    (void)calls::take();
    {
        const Opener opener;
        game.reset();
    }
    const auto events = calls::take();
    require(!early(events, device), "Something was destroyed before the copy was complete");
    require(count(events, Kind::destroy, device), "The host kept its memory");
    say("0 of %u objects destroyed while the copy was pending", count(events, Kind::destroy, device));
    Game next(lab);
    next.draw(0, frames);
    same(next.picture(), clean(lab), "The next host");
}

void fieldReplacement(const Lab& lab) {
    const auto wanted = cleanField(lab, .5f);
    auto old = std::make_unique<Game>(lab, simulated());
    old->draw(0);
    const auto device = calls::device();
    lab.hold();
    simulate(*old, 1, 1);
    require(calls::pending(), "No frame was pending");
    if (!vulkan) simulate(*old, 2, 2); // Vulkan has two frames in flight and the first draw may still use one.
    // The other program, on a device of its own, begins while those frames wait.
    Game next(lab, simulated());
    (void)calls::take();
    for (unsigned i = 0; i < 3; ++i) {
        simulate(next, i, i + 1, .5f);
        require(read(next, i + 1) == wanted[i], "The new field read values of the old one");
    }
    require(calls::pending(), "The old frames did not wait");
    require(!count(calls::take(), Kind::destroy, device), "The replacement destroyed what old frames read");
    {
        const Opener opener;
        old.reset();
    }
    require(!early(calls::take(), device), "The old field went before its frames were complete");
    say("Three steps of the new field arrived while frames of the old one were pending");
}

void staleGeneration(const Lab& lab) {
    const auto before = cleanField(lab), wanted = cleanField(lab, .5f);
    auto old = std::make_unique<Game>(lab, simulated());
    old->draw(0);
    lab.hold();
    simulate(*old, 1, 1);
    require(calls::pending(), "The old completion had already come");
    auto next = std::make_unique<Game>(lab, simulated());
    simulate(*next, 0, 1, .5f);
    calls::release(); // The completion of the old generation comes now, under the same tag.
    require(read(*old, 1) == before[0], "The old generation lost its values");
    require(read(*next, 1) == wanted[0], "The new generation took a completion of the old one");
    require(before[0] != wanted[0], "Both generations have the same values");
    say("Tag 1 of both generations kept its own values");
    old.reset();
    simulate(*next, 1, 1, .5f);
    require(read(*next, 1) == wanted[1], "The new generation stopped with the old one");
}

// ---- Descriptors.
const render::Texture& paper(unsigned version) {
    static const std::array textures{
        render::Texture{"red", 1, 1, 1, render::Format::srgb8, {255, 0, 0, 255}},
        render::Texture{"green", 1, 1, 1, render::Format::srgb8, {0, 255, 0, 255}},
        render::Texture{"blue", 1, 1, 1, render::Format::srgb8, {0, 0, 255, 255}},
    };
    return textures[version];
}
gpu::Quality mapped() {
    auto quality = stock();
    quality.materialMaps = true;
    return quality;
}
gpu::MaterialMapVersion cache(Game& game, unsigned version) {
    const gpu::MaterialMap map{0, gpu::Channel::albedo, &paper(version)};
    return game.pipeline->cacheMaterialMaps({&map, 1});
}
// Places that the draws of these commands read, against places that the processor filled later.
std::set<std::uint64_t> places(const std::vector<Event>& events, Kind kind) {
    std::set<std::uint64_t> result;
    for (const auto& e : events)
        if (e.kind == kind) result.insert(e.object);
    return result;
}
unsigned shared(const std::set<std::uint64_t>& a, const std::set<std::uint64_t>& b) {
    return unsigned(std::ranges::count_if(a, [&](auto place) { return b.contains(place); }));
}
void delayedDescriptors(const Lab& lab) {
    Picture wanted[2];
    for (const unsigned version : {0u, 1u}) {
        Game game(lab, mapped());
        (void)cache(game, version);
        game.draw(0);
        wanted[version] = game.picture();
    }
    require(wanted[0] != wanted[1], "The maps do not change the picture");
    Game game(lab, mapped());
    (void)cache(game, 0);
    game.draw(0);
    const auto device = calls::device();
    lab.hold();
    (void)calls::take();
    game.draw(0);
    require(calls::pending(), "No frame was pending");
    const auto pending = places(calls::take(), Kind::bind);
    unsigned touched = 0, gone = 0;
    bool waited = false;
    {
        // New versions either take other places or wait until the pending frame is complete.
        const Opener opener;
        (void)cache(game, 1);
        waited = !calls::pending();
        game.draw(0);
    }
    auto events = calls::take();
    const auto end = std::ranges::find(events, Kind::mark, &Event::kind);
    require(end != events.end(), "The queue was not opened");
    events.erase(end, events.end());
    touched = shared(pending, places(events, Kind::write));
    gone = count(events, Kind::destroy, device);
    require(!pending.empty() && !touched && !gone, "Descriptors of a pending frame changed");
    same(game.picture(), wanted[1], "The new version");
    say("%zu places of descriptors were pending, %u written and %u objects destroyed before the fence%s", pending.size(), touched, gone,
        waited ? ". The new version waited for it" : "");
}

// ---- The upscaler.
gpu::Quality enlarged() {
    auto quality = stock();
    quality.outputPass = true;
    quality.upscale = gpu::Upscale{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};
    return quality;
}
// Programs can compile between frames. The game keeps drawing.
void settle(Game& game, unsigned step, gpu::UpscaleActive wanted) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    do {
        require(std::chrono::steady_clock::now() < end, "The upscaler did not become ready: " + game.pipeline->upscaleState().detail);
        game.draw(step);
    } while (game.pipeline->upscaleState().active != wanted || game.pipeline->upscaleState().preparing);
}
void cut(Game& game, unsigned step) {
    game.view.cut = true;
    game.draw(step);
    game.view.cut = false;
}

void providerReplacement(const Lab& lab) {
    using enum gpu::UpscaleActive;
    const gpu::Upscale other{gpu::UpscaleMode::off};
    const auto finish = [&](Game& game) {
        settle(game, 3, off);
        cut(game, 3);
        game.draw(4, frames);
        return game.picture();
    };
    const auto run = [&](bool wait) {
        Game game(lab, enlarged());
        settle(game, 0, fsr31);
        const auto device = calls::device();
        if (!wait) lab.hold();
        (void)calls::take();
        game.draw(1);
        if (wait) {
            game.pipeline->setUpscale(other);
            return finish(game);
        }
        require(calls::pending(), "The old upscaler was not in flight");
        std::vector<Event> events;
        {
            const Opener opener;
            game.pipeline->setUpscale(other);
            game.draw(2);
        }
        require(!early(events = calls::take(), device), "The old upscaler went before its frame was complete");
        say("0 objects of the old upscaler destroyed while its frame was pending");
        return finish(game);
    };
    const auto wanted = run(true);
    same(run(false), wanted, "The picture of the new upscaler");
}

// Upscaling wants one scene sample. The graphics card refuses those images in a large window, so the last picture stays
// until the player makes the window smaller, or turns upscaling off and on again between two frames.
void samplesRefusal(const Lab& lab) {
    using enum gpu::UpscaleActive;
    auto quality = enlarged();
    quality.sceneSamples = 4;
    const auto wanted = *std::exchange(quality.upscale, gpu::Upscale{gpu::UpscaleMode::off});
    const auto resize = [](Game& game, unsigned width, unsigned height) {
        game.pipeline->resize(width, height);
        game.view.width = width, game.view.height = height;
        game.view.camera.aspect = float(width) / float(height);
    };
    const auto run = [&](bool smaller, bool refuse) {
        Game game(lab, quality);
        resize(game, 432, 288);
        settle(game, 0, off);
        require(game.pipeline->rasterProfile().sceneSamples == 4, "The camera does not begin with four samples");
        game.pipeline->setUpscale(wanted);
        if (refuse) {
            const auto state = [&] { return game.pipeline->upscaleState(); };
            lab.refuse(Call::create);
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            do game.draw(1); // Direct3D 12 waits for the last frame first.
            while (state().preparing && std::chrono::steady_clock::now() < end);
            require(calls::refused(), "The fault did not happen");
            const auto held = [&] {
                return state().reason == gpu::UpscaleReason::memoryRefused && state().heldLastPicture && !state().preparing;
            };
            require(held(), "The refusal is not reported");
            say("Refused: %s", state().detail.c_str());
            (void)calls::fallible();
            for (unsigned i = 0; i < 3; ++i) game.draw(1);
            require(!calls::fallible() && held(), "A refused camera asks again in every frame");
        }
        if (smaller) {
            resize(game, 288, 192);
        } else {
            game.pipeline->setUpscale({gpu::UpscaleMode::off});
            game.pipeline->setUpscale(wanted);
        }
        settle(game, 2, fsr31);
        require(game.pipeline->rasterProfile().sceneSamples == 1, "Upscaling draws with four samples");
        cut(game, 3);
        game.draw(4, frames);
        return game.picture();
    };
    for (const bool smaller : {true, false}) {
        const auto picture = run(smaller, false);
        same(run(smaller, true), picture, "The picture after the refused samples");
    }
}

// Each table of the upscaler is refused in turn. A game reads the reason that it has for an image, keeps a picture, and has
// the upscaler when it asks again.
void upscalerTables(const Lab& lab) {
    using enum gpu::UpscaleActive;
    auto quality = enlarged();
    const auto wanted = *std::exchange(quality.upscale, gpu::Upscale{gpu::UpscaleMode::off});
    const auto finish = [&](Game& game) {
        game.pipeline->setUpscale(wanted);
        settle(game, 2, fsr31);
        cut(game, 3);
        game.draw(4, frames);
        return game.picture();
    };
    Game game(lab, quality), plain(lab, quality);
    settle(game, 0, off), settle(plain, 0, off);
    unsigned refused = 0;
    for (;; ++refused) {
        require(refused < 100, "The upscaler makes more than a hundred tables");
        game.pipeline->setUpscale(wanted);
        lab.refuse(Call::table, refused);
        const auto state = [&] { return game.pipeline->upscaleState(); };
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        const auto error = failure([&] {
            do game.draw(1);
            while (state().preparing && std::chrono::steady_clock::now() < end);
        });
        // The upscaler has all of its own. What is refused from here on belongs to the frame.
        if (!calls::refused() || !error.empty() || state().active == fsr31) break;
        require(state().reason == gpu::UpscaleReason::memoryRefused, "Refusal " + std::to_string(refused) + " has another reason: " + state().detail);
        if (!refused) say("Refused: %s", state().detail.c_str());
        game.pipeline->setUpscale({gpu::UpscaleMode::off});
        settle(game, 1, off);
    }
    require(refused, "No table of the upscaler was refused");
    say("Refused each of %u tables of the upscaler", refused);
    same(finish(game), finish(plain), "The picture after the refused tables");
}

// Every image and buffer that a change of the views makes is refused in turn. The window goes on as before with all that it
// had, reflections and history included, and takes the change when the card has room again.
void eachRefused(const Lab& lab, const std::string& what, const std::function<void(Game&)>& before, const std::function<void(Game&)>& change) {
    auto quality = lasting();
    quality.screenReflections = true;
    const gpu::ReflectionPlane wall{.normal = {0, 0, 1}, .halfExtent = {1.9f, 1.18f}}; // The receiver.
    quality.reflectionPlanes = {&wall, 1};
    auto shine = effects;
    shine.reflections = 1;
    auto mirror = gpu::test::receiverAndBlocker();
    mirror.materials[0].roughness = .1f;
    Game game(lab, quality, nullptr, mirror), plain(lab, quality, nullptr, mirror);
    before(game), before(plain);
    const auto step = [&](unsigned i) {
        game.draw(i % frames, shine), plain.draw(i % frames, shine);
        require(game.pipeline->reflectionState().technique == plain.pipeline->reflectionState().technique, "Without " + what + " it reflects in another way");
        same(game.picture(), plain.picture(), ("The picture without " + what).c_str());
    };
    // The finer history and the mirror are optional. A view draws without a refused one, says so and asks again after a pause.
    const auto lacks = [&] {
        return game.pipeline->reflectionState().missingMirrorBytes || game.pipeline->temporalState().technique != plain.pipeline->temporalState().technique;
    };
    unsigned made = 0, again = 0, returned = 0;
    for (;; ++made) {
        step(made);
        lab.refuse(Call::create, made);
        const auto error = failure([&] { change(game); });
        if (!calls::refused()) {
            require(made, "No part of " + what + " was refused");
            require(error.empty(), "It failed without a refusal: " + error);
            break;
        }
        require(made < 100, "It makes more than a hundred things for " + what);
        if (!error.empty()) continue;
        // An effect on Direct3D 12 asks a second time for a buffer. When that helps, the change has to be complete.
        ++again;
        change(plain);
        for (unsigned i = 0; i < frames; ++i) game.draw(i, shine), plain.draw(i, shine);
        const bool lacked = lacks();
#ifdef RAYSYNAPSE_VULKAN
        require(lacked, "Refusal " + std::to_string(made) + " shows neither as an error nor in the state");
#endif
        if (lacked) {
            for (unsigned i = 0; i <= gpu::passes::visibility::MemoryWait::pause; ++i) game.draw(i % frames, shine), plain.draw(i % frames, shine);
            require(!lacks(), "What refusal " + std::to_string(made) + " took from the view did not return");
            ++returned;
            for (auto* one : {&game, &plain}) {
                one->pipeline->reset();
                for (unsigned i = 0; i < frames; ++i) one->draw(i, shine);
            }
        }
        same(game.picture(), plain.picture(), ("The picture after refusal " + std::to_string(made) + ", which nobody reported,").c_str());
        before(game), before(plain);
    }
    require(made >= 6, "Fewer parts were refused than a view has images");
    change(plain);
    for (unsigned i = 0; i < frames; ++i) game.draw(i, shine), plain.draw(i, shine);
    same(game.picture(), plain.picture(), ("The picture with " + what).c_str());
    const auto shown = game.pipeline->reflectionState().technique;
    require(shown == gpu::ReflectionTechnique::planar, "No mirror is drawn with " + what);
    say("Refused each of %u parts of %s, %u without an error, %u of those returned after a pause, with reflections: %s", made, what.c_str(), again, returned,
        gpu::reflectionName(shown));
}
void sizeRefusal(const Lab& lab) {
    const auto to = [](unsigned width, unsigned height) {
        return [=](Game& game) {
            game.pipeline->resize(width, height);
            game.view.width = width, game.view.height = height;
            game.view.camera.aspect = float(width) / float(height);
        };
    };
    eachRefused(lab, "a new size", to(288, 192), to(432, 288));
}
void profileRefusal(const Lab& lab) {
    const auto to = [](gpu::TemporalHistory history, bool reflections) {
        return [=](Game& game) { game.pipeline->selectViews({gpu::TemporalScale::native, history, reflections}); };
    };
    eachRefused(lab, "a new view profile", to(gpu::TemporalHistory::automatic, false), to(gpu::TemporalHistory::output, true));
}

// The same for a forward Device. Its window goes on at the old size with the old picture and depth.
void forwardSizeRefusal(const Lab& lab) {
    struct Window {
        explicit Window(const gpu::Config& config) : view(gpu::test::camera(config)), device(scene, config) {}
        void resize(unsigned width, unsigned height) {
            device.resize(width, height);
            view.width = width, view.height = height;
            view.camera.aspect = float(width) / float(height);
        }
        Picture draw(unsigned step, const fs::path& path) {
            scene.nodes[1].local[3].x = .4f - .05f * float(step % frames);
            scene.updateWorld();
            device.render(renderer.prepare(view), light);
            device.capture(path);
            return bytesOf(path);
        }
        render::Scene scene = gpu::test::receiverAndBlocker();
        render::Renderer<> renderer{scene};
        render::ViewInput view;
        gpu::Device device;
    } game(lab.config), plain(lab.config);
    const auto path = lab.output / "forward.png";
    const auto step = [&](unsigned i, const char* what) { same(game.draw(i, path), plain.draw(i, path), what); };
    unsigned made = 0;
    for (;; ++made) {
        step(made, "The picture at the old size");
        lab.refuse(Call::create, made);
        const auto error = failure([&] { game.resize(432, 288); });
        if (!calls::refused() && made) {
            require(error.empty(), "The new size failed without a refusal: " + error);
            break;
        }
        require(!error.empty(), "Refusal " + std::to_string(made) + " of the new size is not reported");
        require(made < 100, "The new size makes more than a hundred things");
    }
    require(made >= 2, "The new size made fewer images than a window has");
    say("Refused each of %u parts of a new size", made);
    plain.resize(432, 288);
    for (unsigned i = 0; i < frames; ++i) step(i, "The picture at the new size");
}

// The first render targets fix how many scene samples the pipeline has from then on. Upscaling needs one. The change
// from four must not depend on whether the last window frame is complete, or on what was refused before.
void firstTargets(const Lab& lab) {
    using enum gpu::UpscaleActive;
    enum class Before { nothing, refusal, frame, failure, later, denied };
    const auto run = [&](Before before) {
        auto quality = enlarged();
        quality.sceneSamples = 4;
        const auto wanted = *std::exchange(quality.upscale, gpu::Upscale{gpu::UpscaleMode::off});
        Game game(lab, quality);
        auto& p = *game.pipeline;
        settle(game, 0, off);
        require(p.rasterProfile().sceneSamples == 4, "The camera does not begin with four samples");
        if (before == Before::refusal) {
            p.setUpscale(wanted);
            lab.refuse(Call::create);
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            do game.draw(1); // Direct3D 12 waits for the last frame first.
            while (p.upscaleState().preparing && std::chrono::steady_clock::now() < end);
            require(calls::refused(), "The fault did not happen");
            require(p.upscaleState().reason == gpu::UpscaleReason::memoryRefused, "The refusal is not reported");
        } else if (before == Before::failure) {
            const std::vector<gpu::RenderTarget> large(gpu::maxTargets, {8192, 8192});
            const auto error = failure([&] { p.setTargets(large); });
            require(!error.empty(), "Targets beyond the budget were accepted");
            say("Beyond the budget: %s", error.c_str());
            settle(game, 1, off);
            require(p.rasterProfile().sceneSamples == 4, "Refused targets changed the samples of the window");
        }
        const std::array<gpu::RenderTarget, 1> sizes{{{288, 192}}}; // A much smaller one has no upscaling.
        if (before != Before::frame) (void)game.picture(); // Waits for the last frame.
        if (before == Before::frame) {
            lab.hold();
            game.draw(1);
            require(calls::pending(), "No window frame was in flight");
            const Opener opener;
            p.setTargets(sizes);
        } else {
            if (before == Before::denied) lab.refuse(Call::create);
            p.setTargets(sizes);
        }
        gpu::Hud hud;
        hud.target(0, {8, 8, 96, 64});
        p.setHud(hud);
        auto feed = game.view;
        const auto frame = [&](unsigned step) {
            game.place(step);
            p.renderTo(0, feed, light, effects);
            game.draw(step);
        };
        p.setUpscale(wanted);
        p.setUpscale(0, wanted);
        if (before == Before::denied) { // Four samples stay for good. Both views draw without a history and say why.
            require(calls::refused(), "The change of the samples was not refused");
            for (unsigned i = 2; i < 4; ++i) frame(i);
            require(p.rasterProfile().sceneSamples == 4, "A refused change took effect");
            for (const auto& state : {p.upscaleState(), p.upscaleState(0)})
                require(state.active == single && state.reason == gpu::UpscaleReason::combinationUnsupported && state.detail.starts_with("No memory") &&
                        !state.heldLastPicture && !state.preparing, "A view does not draw by itself or does not name the memory: " + state.detail);
            return Picture{};
        }
        const auto ready = [&](const gpu::UpscaleState& state) { return state.active == fsr31 && !state.preparing; };
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        do {
            frame(2);
            const auto state = p.upscaleState(0);
            require(p.rasterProfile().sceneSamples == 1, "The pipeline kept four samples: " + state.detail);
            require(std::chrono::steady_clock::now() < end, "The target did not become ready, reason " +
                    std::to_string(int(state.reason)) + ": " + state.detail);
        } while (!ready(p.upscaleState(0)) || !ready(p.upscaleState()));
        game.view.cut = feed.cut = true;
        frame(3);
        game.view.cut = feed.cut = false;
        for (unsigned i = 4; i < frames; ++i) {
            if (before == Before::later && i == 5) { // The old target stays in use without a change.
                const std::array<gpu::RenderTarget, 1> others{{{360, 240}}};
                lab.refuse(Call::create);
                const auto error = failure([&] { p.setTargets(others); });
                require(calls::refused() && !error.empty(), "The other targets were not refused");
            }
            frame(i);
        }
        return game.picture();
    };
    const auto picture = run(Before::nothing);
    std::string failed; // Each start by itself, so that one does not hide the other.
    for (const auto& [before, name] : {std::pair{Before::refusal, "After refused samples"}, {Before::frame, "During a window frame"},
                                       {Before::failure, "After refused targets"}, {Before::later, "With other targets refused"},
                                       {Before::denied, "Without memory for one sample"}}) {
        const auto error = failure([&] {
            const auto after = run(before);
            if (before != Before::denied) same(after, picture, name);
        });
        calls::forget();
        say("%s: %s", name, error.empty() ? "as expected" : error.c_str());
        if (!error.empty()) failed += (failed.empty() ? "" : "; ") + std::string(name) + ": " + error;
    }
    require(failed.empty(), failed);
}

// Lets all go on that a check holds back. It stands behind the pipeline, so that one can close after a failed check.
struct Freed {
    ~Freed() { now(); }
    static void now() {
        calls::releaseCompilers();
        calls::release();
    }
    std::jthread limit{[](std::stop_token over) { // A call that waits for what is held would never end.
        std::mutex mutex;
        std::condition_variable_any wake;
        std::unique_lock lock(mutex);
        if (!wake.wait_for(lock, over, std::chrono::seconds(20), [&] { return over.stop_requested(); })) now();
    }};
};
// The player asks for upscaling and takes that back while the preparation is certainly unfinished. Direct3D 12 compiles the
// programs of the camera on a thread. Vulkan prepares inside the draw, so there the first upscaled frame is still on the card.
void asyncCancel(const Lab& lab) {
    using enum gpu::UpscaleActive;
    const gpu::Upscale wish{gpu::UpscaleMode::performance, gpu::UpscaleTechnique::fsr}, none{gpu::UpscaleMode::off};
    const auto state = [](const Game& game) { return game.pipeline->upscaleState(); };
    const auto interrupt = [&](Game& game) {
        if (lab.faulty) calls::holdCompilers();
        if (vulkan) lab.hold();
        game.pipeline->setUpscale(wish);
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        do game.draw(1); // Direct3D 12 waits for the last frame first.
        while (!calls::heldCompilers() && state(game).active != fsr31 && std::chrono::steady_clock::now() < end);
        if (!lab.faulty) (void)game.picture(); // Waits for the last frame.
        const auto compiling = calls::heldCompilers();
        require(vulkan ? !compiling && state(game).active == fsr31 && calls::pending()
                       : compiling && game.pipeline->compiling() && state(game).active != fsr31 && state(game).preparing,
                "Nothing was under way when the wish was taken back");
        if (vulkan) say("The first upscaled frame is on the card, and no thread compiles");
        else say("%u programs are missing, %u thread compiles them", game.pipeline->compiling(), compiling);
        game.pipeline->setUpscale(none);
    };
    const auto start = [&](Game& game) {
        game.pipeline->setUpscale(none);
        settle(game, 0, off);
    };
    const auto finish = [&](Game& game) {
        cut(game, 3);
        game.draw(4, frames);
        return game.picture();
    };
    // Whether a draw used a program of the thread.
    const auto theirs = [](const std::vector<Event>& events) {
        return std::ranges::any_of(events, [](const Event& e) { return e.kind == Kind::state && e.a == calls::program && e.b; });
    };
    Picture wanted;
    {
        Game game(lab, enlarged());
        const Freed freed;
        start(game);
        const auto bytes = state(game).gpuBytes;
        calls::holdCompilers();
        game.pipeline->setUpscale(wish);
        game.pipeline->setUpscale(none);
        for (unsigned i = 0; i < 3; ++i) game.draw(1);
        require(!calls::heldCompilers() && !game.pipeline->compiling() && state(game).active == off && !state(game).preparing && state(game).gpuBytes == bytes,
                "A wish that no frame saw was prepared");
        wanted = finish(game);
    }
    {
        Game game(lab, enlarged());
        const Freed freed;
        start(game);
        const auto device = calls::device();
        const auto bytes = state(game).gpuBytes;
        interrupt(game);
        (void)calls::take();
        {
            const Opener opener(std::chrono::milliseconds(vulkan ? 250 : 0));
            settle(game, 2, off); // The thread is still held, and the game draws on.
        }
        if (vulkan) require(!early(calls::take(), device), "The upscaler went before its frame was complete");
        else require(calls::heldCompilers(), "The next frame waited for the programs");
        (void)calls::take();
        calls::releaseCompilers();
        do game.draw(2); // The thread finishes in here.
        while (calls::heldCompilers() || game.pipeline->compiling());
        for (unsigned i = 0; i < 3; ++i) game.draw(2);
        require(state(game).active == off && !state(game).preparing && state(game).width == game.view.width, "The cancelled upscaler was installed");
        require(state(game).gpuBytes == bytes, "The cancelled upscaler keeps memory");
        same(finish(game), wanted, "The picture after the cancelled preparation");
        require(!theirs(calls::take()), "The game draws with the programs of the cancelled upscaler");
        game.pipeline->setUpscale(wish);
        settle(game, 2, fsr31);
        require(finish(game) != wanted, "The picture does not show whether the upscaler is installed");
        require(vulkan || theirs(calls::take()), "No draw shows whose programs it uses");
    }
    Game game(lab, enlarged());
    const Freed freed;
    start(game);
    const auto device = calls::device();
    interrupt(game);
    (void)calls::take();
    {
        const std::jthread later([] {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            calls::mark(1);
            Freed::now();
        });
        game.pipeline.reset();
        const auto events = calls::take();
        require(count(events, Kind::mark) && (!vulkan || !early(events, device)), "The pipeline closed before the cancelled preparation ended");
    }
    require(!calls::heldCompilers(), "A thread outlived its pipeline");
}

// ---- Threads of the library. Vulkan copies the instances of a crowd and records its shadow pages beside the draw. Each of
// these threads borrows what the frame owns, so an exception may not leave the frame before they end.
struct Crowd {
    explicit Crowd(const Lab& lab, unsigned end = 0) : output(lab.output), view(gpu::test::camera(lab.config)) {
        for (const auto& node : scene.nodes) home.push_back(node.local[3].x);
        pipeline = std::make_unique<gpu::Pipeline>(scene, lab.config, gpu::test::crowdQuality());
        pipeline->setShadowPages(render::shadows::Options::sun(1, 5));
        others = gpu::test::ownThreads();
        for (unsigned step = 0; step < end; ++step) draw(step);
    }
    // The threads that began with the first frame. A validation layer has some of its own, and they begin with the device.
    std::vector<DWORD> workers() const {
        auto ids = gpu::test::ownThreads();
        std::erase_if(ids, [&](DWORD id) { return std::ranges::contains(others, id); });
        require(ids.size() == (vulkan ? 2u : 0u), std::to_string(ids.size()) + " threads of the library draw the crowd");
        return ids;
    }
    void draw(unsigned step) {
        for (std::size_t i = 1; i < home.size(); ++i) scene.nodes[i].local[3].x = home[i] + .01f * float(step);
        scene.updateWorld();
        auto sideways = light;
        sideways.direction = {1, .21f, 1};
        pipeline->draw(view, sideways, effects, gpu::test::Casters{});
    }
    Picture picture() const {
        const auto path = output / "crowd.png";
        pipeline->capture(path);
        return bytesOf(path);
    }
    fs::path output;
    render::Scene scene = gpu::test::crowd();
    render::ViewInput view;
    std::vector<float> home;
    std::vector<DWORD> others;
    std::unique_ptr<gpu::Pipeline> pipeline;
};
// Keeps threads from running for a moment. What the frame gave them is then certainly unfinished when a call is refused.
// They must be idle now. The mark says when they go on.
struct Halt {
    explicit Halt(std::span<const DWORD> ids) {
        for (const auto id : ids)
            if (const auto thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, id)) SuspendThread(thread), threads.push_back(thread);
        later = std::jthread([this] {
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            calls::mark(1);
            for (const auto thread : threads) ResumeThread(thread), CloseHandle(thread);
        });
    }
    std::vector<HANDLE> threads;
    std::jthread later;
};
void workersRefusal(const Lab& lab) {
    Crowd clean(lab, 2);
    (void)calls::fallible();
    clean.draw(2);
    const auto total = calls::fallible(); // Both threads make some of these calls themselves.
    const auto before = gpu::test::ownThreads().size();
    auto game = std::make_unique<Crowd>(lab, 2);
    require(game->pipeline->shadowStats().draws >= 512, "The shadow page has too few casters");
    auto workers = game->workers();
    unsigned step = 2, thrown = 0;
    Picture last; // Of the step before.
    std::vector<unsigned> early; // Which threads have work before the first call of the frame that can fail.
    for (std::size_t w = 0; w < (std::max)(workers.size(), std::size_t(1)); ++w)
        for (unsigned i = 0; i < total; ++i, ++step) {
            bool waited = false;
            std::string error;
            (void)calls::take();
            {
                const Halt halt(std::span(workers).subspan(w, workers.empty() ? 0 : 1));
                lab.refuse(Call::any, i);
                error = failure([&] { game->draw(step); });
                waited = count(calls::take(), Kind::mark);
            }
            require(calls::refused() && !error.empty(), "The fault did not happen");
            ++thrown;
            say("Thread %u, call %u of %u refused: %s%s", unsigned(w), i + 1, total, error.c_str(), waited ? ", after the thread" : "");
            if (!workers.empty() && !i && waited) early.push_back(unsigned(w));
            require(workers.empty() || !i || waited, "The exception left the frame before a thread that still works for it");
            const auto later = failure([&] { game->draw(step); });
            if (!later.empty()) {
                require(!vulkan && later.contains("Recreate"), "The next frame failed: " + later);
                game = std::make_unique<Crowd>(lab, step + 1);
                workers = game->workers();
            }
            if (vulkan) {
                const auto events = calls::take();
                const auto sent = std::ranges::find(events, Kind::submit, &Event::kind);
                require(sent != events.end() && sent->a == 3, "No thread recorded the shadow pages of the next frame");
            }
            clean.draw(step);
            const auto wanted = clean.picture();
            require(wanted != std::exchange(last, wanted), "The crowd does not move");
            same(game->picture(), wanted, "The frame after the refusal");
        }
    require(!vulkan || early.size() == 1, "The instances are not the first work of a thread");
    game.reset();
    for (unsigned i = 0; i < total; ++i) { // Closed directly after the refusal.
        game = std::make_unique<Crowd>(lab, 2);
        workers = game->workers();
        {
            const Halt halt(workers);
            lab.refuse(Call::any, i);
            const auto error = failure([&] { game->draw(2); });
            require(calls::refused() && !error.empty(), "The fault did not happen");
            game.reset();
        }
        require(gpu::test::ownThreads().size() == before, "A thread outlived its pipeline");
    }
    unsigned first = 0; // The threads begin in the first frame, which also makes its images and buffers.
    for (bool met = true; met; first += met) {
        game = std::make_unique<Crowd>(lab);
        lab.refuse(Call::any, first);
        (void)failure([&] { game->draw(0); });
        met = calls::refused();
        game.reset();
        require(gpu::test::ownThreads().size() == before, "A thread outlived its pipeline");
    }
    say("%u refusals answered. Closed directly after %u more, and after %u in the first frame", thrown, total, first);
#ifndef RAYSYNAPSE_VULKAN
    // The thread of Direct3D 12 compiles the programs of the clouds. It owns what it reads and goes on after the frame, until
    // the pipeline closes.
    auto quality = stock();
    quality.openSky = quality.outputPass = true;
    auto cloudy = effects;
    cloudy.openSky.tier = render::SkyTier::medium;
    cloudy.openSky.clouds = {.cover = .8f, .heaps = .45f, .height = 1200, .thickness = 1100};
    for (unsigned i = 0;; ++i) {
        calls::holdCompilers();
        Game other(lab, quality);
        const Freed freed;
        other.draw(0, cloudy);
        require(other.pipeline->openSkyState().cloudsComing, "No thread was compiling");
        lab.refuse(Call::any, i);
        const auto error = failure([&] { other.draw(1, cloudy); });
        const bool met = calls::refused();
        (void)calls::take();
        {
            const std::jthread opener([] {
                std::this_thread::sleep_for(std::chrono::milliseconds(60));
                calls::mark(1);
                calls::releaseCompilers();
            });
            other.pipeline.reset();
            require(count(calls::take(), Kind::mark), "The pipeline closed before a thread that still compiled for it");
        }
        if (!met) {
            say("Closed after %u refusals while programs were compiling", i);
            break;
        }
        require(!error.empty(), "The refusal did not reach the game");
    }
#endif
}

// ---- The code of a host in the middle of a frame.
struct Stranger final : gpu::LastPass {
    void draw(const Frame& frame) override {
        calls::mark(1);
#ifdef RAYSYNAPSE_VULKAN
        if (active) calls::disturb(frame.commands);
#else
        if (active) calls::disturb(frame.list);
#endif
        calls::mark(2);
    }
    bool active = true;
};
void stateRestoration(const Lab& lab) {
    Stranger stranger;
    stranger.active = lab.faulty;
    auto chosen = effects;
    chosen.lastPass = &stranger;
    gpu::Hud hud;
    hud.rect({16, 200, 90, 30}, {.2f, .7f, .4f, .8f});
    const auto run = [&](const gpu::Effects& used) {
        Game game(lab, enlarged());
        game.pipeline->setHud(hud);
        settle(game, 0, gpu::UpscaleActive::fsr31);
        cut(game, 0);
        (void)calls::take();
        for (unsigned i = 1; i < frames; ++i) game.draw(i, used);
        return game.picture();
    };
    const auto wanted = run(effects);
    const auto picture = run(chosen);
    const auto events = calls::take();
    unsigned left = 0, checked = 0;
    // What the host changed has to be set again before the library draws the next time.
    for (auto at = events.begin(); (at = std::find_if(at, events.end(), [](const Event& e) { return e.kind == Kind::mark && e.a == 1; })) != events.end();) {
        unsigned open = 0;
        for (; at != events.end() && !(at->kind == Kind::mark && at->a == 2); ++at)
            if (at->kind == Kind::state) open |= unsigned(at->a);
        left |= open;
        if (!vulkan && stranger.active) open = left = calls::program | calls::viewport | calls::scissor | calls::tables | calls::layout | calls::target;
        for (; at != events.end() && at->kind != Kind::draw; ++at)
            if (at->kind == Kind::state) open &= ~unsigned(at->a);
        if (at == events.end()) break; // The last frame has no next one.
        require(!open, "The library drew with the state of the host, mask " + std::to_string(open));
        ++checked;
    }
    require(left && checked + 2 == frames, "The host changed nothing");
    same(picture, wanted, "The picture with a host pass");
    say("The host left state %u behind in %u frames and the library set all of it before its next draw", left, checked);
}

// ---- Devices and windows.
void crossDeviceTeardown(const Lab& lab) {
    const auto& wanted = clean(lab);
    Game other(lab);
    other.draw(0, 2);
    struct Part {
        Part() { calls::part(1); }
        ~Part() { calls::part(0); }
    };
    std::optional<Part> part{std::in_place};
    auto doomed = std::make_unique<Game>(lab);
    doomed->draw(0);
    const auto device = calls::device();
    lab.hold();
    doomed->draw(1);
    part.reset();
    require(calls::pending(), "No work was pending");
    (void)calls::take();
    {
        std::jthread teardown([&] { doomed.reset(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        other.draw(2, frames);
        same(other.picture(), wanted, "The other device");
        require(calls::pending(), "The work was complete before the other device drew");
        calls::mark(1);
        calls::release();
    }
    const auto events = calls::take();
    require(!early(events, device) && count(events, Kind::destroy, device), "The teardown did not wait for its own work");
    say("%u frames of the other device completed during the teardown", frames - 2);
    other.draw(0);
}

#ifdef RAYSYNAPSE_VULKAN
// The card is full, and the view of the game finds no room for the history of its shared resolve after a new size. It draws
// with the stock one and asks again after a rest or an edit. Direct3D 12 refuses the size instead, see size-refusal.
void historyRefusal(const Lab& lab) {
    constexpr unsigned pause = gpu::passes::visibility::MemoryWait::pause;
    Game game(lab), plain(lab), still(lab);
    const std::array all{&game, &plain, &still};
    still.pipeline->selectViews({.temporalScale = gpu::TemporalScale::off});
    const auto size = [](Game& one, unsigned width, unsigned height) {
        one.pipeline->resize(width, height);
        one.view.width = width, one.view.height = height;
        one.view.camera.aspect = float(width) / float(height);
    };
    const auto compare = [&](Game& other, const char* what) {
        for (auto* one : {&game, &other}) {
            one->pipeline->reset();
            one->draw(0, frames);
        }
        same(game.picture(), other.picture(), what);
    };
    const auto stocked = [&] { return game.pipeline->temporalState().technique == gpu::TemporalTechnique::stock; };
    for (auto* one : all) one->draw(0, 3);
    require(!stocked(), "The view begins without the shared resolve");
    for (auto* one : all) size(*one, 432, 288);
    const auto refusedFrame = [&](unsigned i) {
        lab.fill();
        const auto error = failure([&] { game.draw(i % frames); });
        const bool asked = calls::refused();
        require(error.empty(), "Frame " + std::to_string(i) + " of the new size failed: " + error);
        return asked;
    };
    require(refusedFrame(0), "The fault did not happen");
    require(stocked(), "The view without a history does not say that it draws the stock resolve");
    for (unsigned i = 1; i <= pause; ++i)
        require(refusedFrame(i) == (i == pause), "Frame " + std::to_string(i) + " after a refusal asked too early or not at all");
    compare(still, "The picture without the history");
    const render::SceneEdit::Range blocker{1, 1};
    (void)game.pipeline->edit({.draws = {&blocker, 1}});
    game.draw(0);
    require(!stocked(), "An edit did not ask again");
    compare(plain, "The picture after the history came");
    for (auto* one : all) size(*one, 288, 192);
    require(refusedFrame(0) && stocked(), "Another size did not ask");
    size(game, 432, 288), size(plain, 432, 288);
    game.draw(0);
    require(!stocked(), "The next size did not ask at once");
    compare(plain, "The picture of the last size");
    say("Two refused histories in %u frames. The view drew the stock resolve meanwhile", pause + 1);
}

// Two views can overlap once there is memory for a second frame under way. After a refusal they draw one after another and
// ask again after a rest.
void overlapRefusal(const Lab& lab) {
    constexpr unsigned pause = gpu::passes::visibility::MemoryWait::pause, rounds = pause / 2 + 2;
    const auto run = [&](bool full) {
        Views views(lab);
        auto& pipeline = *views.game.pipeline;
        pipeline.setHud({});
        // A capture waits for the last view, so that no two overlap here and nothing has asked yet.
        views.game.draw(0);
        for (const unsigned target : {0u, 1u}) {
            (void)views.game.picture();
            views.render(target, 0);
        }
        (void)views.game.picture();
        unsigned asked = 0, last = 0;
        const auto draw = [&](unsigned target, unsigned round) {
            const unsigned view = 2 * round + target;
            if (full) lab.fill();
            views.render(target, round % frames);
            if (!full || !calls::refused()) return;
            require(!asked || view - last >= pause, "It asked again after " + std::to_string(view - last) + " views");
            ++asked, last = view;
        };
        for (unsigned i = 0; i < rounds; ++i) {
            if (full) lab.hold(); // So that the second view comes while the first one is under way.
            std::optional<Opener> opener;
            if (full) opener.emplace(std::chrono::milliseconds(i == 0 || 2 * i == pause ? 250 : 10));
            draw(0, i);
            draw(1, i);
        }
        require(!full || asked == 2, "It asked " + std::to_string(asked) + " times");
        pipeline.setHud(Views::monitors());
        views.frame(0);
        return views.game.picture();
    };
    const auto wanted = run(false);
    same(run(true), wanted, "The picture of views that could not overlap");
    say("Refused twice in %u views, which drew one after another", 2 * rounds);
}
#endif

using Window = std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)>;
Window window(const Lab& lab) {
    Window made(CreateWindowExW(0, L"STATIC", L"Fault check", WS_POPUP, 0, 0, int(lab.config.width), int(lab.config.height), nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr),
                &DestroyWindow);
    require(made != nullptr, "Cannot create the hidden test window");
    return made;
}
unsigned presents(const std::vector<Event>& events) {
    return unsigned(std::ranges::count_if(events, [](const Event& e) { return e.kind == Kind::present && !(e.a & 0x80000000u); }));
}
// Direct3D 12 has no capture of a window, so the test reads the image that goes there.
Picture look(const Game& game) { return vulkan ? game.picture() : calls::shown(); }
// The same frames in a window without a fault.
Picture windowed(const Lab& lab, unsigned again) {
    const auto surface = window(lab);
    Game game(lab, lasting(), surface.get());
    game.draw(0, again);
    if (again) game.pipeline->reset();
    game.draw(again, frames);
    return look(game);
}
// The HUD of a forward Device finds no memory at each of its steps in turn, the last of them after it has the image of the
// window. Every time the window can take another size at once, and shows the same HUD there.
void forwardHudRefusal(const Lab& lab) {
    auto sheet = std::make_shared<render::GlyphSheet>();
    sheet->size = render::GlyphSheet::minSize;
    sheet->coverage.assign(std::size_t(sheet->size) * sheet->size, 0);
    const std::vector<render::GlyphQuad> quads{paint(*sheet, 8, 8, 16, 12)};
    gpu::Hud hud;
    hud.rect({16, 100, 90, 30}, {.2f, .7f, .4f, .8f}).glyphs(sheet, quads, {0, 0}, {1, .3f, .1f, 1});
    const auto surface = window(lab);
    auto config = lab.config;
    config.window = surface.get();
    render::Scene scene = gpu::test::receiverAndBlocker();
    const auto enlarged = [&](gpu::Device& device) {
        device.resize(432, 288);
        device.present(hud, {.1f, .2f, .3f, 1});
        if (!vulkan) return calls::shown();
        const auto path = lab.output / "hud.png";
        device.capture(path);
        return bytesOf(path);
    };
    const Picture wanted = enlarged(*std::make_unique<gpu::Device>(scene, config));
    unsigned made = 0, reported = 0;
    for (;; ++made) {
        gpu::Device device(scene, config);
        lab.refuse(Call::create, made);
        const auto error = failure([&] { device.present(hud, {.1f, .2f, .3f, 1}); });
        const bool refused = calls::refused();
        require(refused || error.empty(), "The HUD failed without a refusal: " + error);
        same(enlarged(device), wanted, ("The HUD after refusal " + std::to_string(made)).c_str());
        if (!refused) break;
        reported += !error.empty(); // Direct3D 12 asks a second time for some.
        require(made < 100, "The HUD makes more than a hundred things");
    }
    require(reported >= 2, "The HUD takes less than its records and its glyphs");
    say("Refused each of %u parts of a HUD, %u of them ended the frame, then took another size", made, reported);
}
void presentError(const Lab& lab, Call call, long code, const char* name) {
    const Picture wanted[]{windowed(lab, 0), windowed(lab, 4)};
    require(wanted[0] != wanted[1], "The picture does not depend on a new history");
    const auto surface = window(lab);
    Game game(lab, lasting(), surface.get());
    (void)calls::take();
    game.draw(0, 3);
    require(presents(calls::take()) >= 3, "The window took no picture");
    lab.refuse(call, 0, code);
    const auto error = failure([&] { game.draw(3); });
    const auto events = calls::take();
    require(calls::refused(), "The fault did not happen");
    require(count(events, Kind::submit) == 1, "The frame behind the error was not submitted once");
    say("%s: %s", name, error.empty() ? "handled inside the library" : error.c_str());
    // The work was accepted, so this frame counts and is not drawn again.
    game.draw(4, frames);
    require(presents(calls::take()) >= 2, "The window did not come back");
    same(look(game), wanted[!error.empty()], "The picture after the error");
}
void presentOrSurfaceError(const Lab& lab) {
#ifdef RAYSYNAPSE_VULKAN
    presentError(lab, Call::acquire, VK_ERROR_OUT_OF_DATE_KHR, "Acquire returned VK_ERROR_OUT_OF_DATE_KHR");
    presentError(lab, Call::present, VK_ERROR_OUT_OF_DATE_KHR, "Present returned VK_ERROR_OUT_OF_DATE_KHR");
#else
    presentError(lab, Call::present, DXGI_ERROR_INVALID_CALL, "Present returned DXGI_ERROR_INVALID_CALL");
#endif
}

// present() shows the views of the frame with a panel. Each of its calls that can fail is refused in turn. Then the window
// refuses the finished picture. Both times the next present shows the same views, and the frames after it draw as ever.
void presentRefusal(const Lab& lab) {
    auto sheet = std::make_shared<render::GlyphSheet>();
    sheet->size = render::GlyphSheet::minSize;
    sheet->coverage.assign(std::size_t(sheet->size) * sheet->size, 0);
    const std::vector<render::GlyphQuad> quads{paint(*sheet, 8, 8, 16, 12)};
    gpu::Hud panel;
    panel.target(0, {8, 8, 96, 64}).target(1, {120, 8, 96, 64}).rect({16, 100, 90, 30}, {.2f, .7f, .4f, .8f}).glyphs(sheet, quads, {0, 0}, {1, .3f, .1f, 1});
    const auto ready = [](Views& views, unsigned step) { views.render(0, step), views.render(1, step); };
    const auto show = [&](Views& views) { views.game.pipeline->present(panel, {.1f, .2f, .3f, 1}); };
    Picture wanted[2];
    unsigned total = 0;
    {
        Views views(lab);
        for (unsigned i = 0; i < 2; ++i) {
            ready(views, i);
            (void)calls::fallible();
            show(views);
            if (!i) total = calls::fallible();
            wanted[i] = views.game.picture();
        }
        require(wanted[0] != wanted[1], "The picture does not depend on the views");
    }
    unsigned thrown = 0;
    for (unsigned i = 0; i < total; ++i) {
        Views views(lab);
        ready(views, 0);
        (void)calls::take();
        lab.refuse(Call::any, i);
        const auto error = failure([&] { show(views); });
        require(calls::refused(), "The fault did not happen");
        if (!error.empty()) {
            ++thrown;
            say("Call %u of %u refused: %s", i + 1, total, error.c_str());
            require(!count(calls::take(), Kind::submit), "The refused present reached the queue");
            if (const auto again = failure([&] { show(views); }); !again.empty()) { // See ended().
                require(!vulkan && again.contains("Recreate") && error.contains("Close"), "The next present failed: " + again);
                continue;
            }
        }
        same(views.game.picture(), wanted[0], "The repeated present");
        ready(views, 1);
        show(views);
        same(views.game.picture(), wanted[1], "The present after it");
    }
    require(thrown, "No refusal reached the game");
    Picture pictures[2];
    for (const bool faulty : {false, true}) {
        const auto surface = window(lab);
        Views views(lab, surface.get());
        ready(views, 0);
#ifdef RAYSYNAPSE_VULKAN
        constexpr long code = VK_ERROR_OUT_OF_DATE_KHR;
#else
        constexpr long code = DXGI_ERROR_INVALID_CALL;
#endif
        if (faulty) lab.refuse(Call::present, 0, code);
        const auto error = failure([&] { show(views); });
        require(calls::refused() == faulty && (faulty || error.empty()), "The fault did not happen");
        if (faulty) say("The window refused the picture: %s", error.empty() ? "handled inside the library" : error.c_str());
        show(views);
        pictures[faulty] = look(views.game);
    }
    same(pictures[1], pictures[0], "The present after the window refused one");
}
// The change between SDR and HDR is refused at each of its steps. The game goes on with the old output as if it had never
// asked, and the same request works once nothing refuses it.
void outputRefusal(const Lab& lab) {
    auto quality = lasting();
    quality.outputPass = true;
    const auto refuse = [&](const char* what, Call call, void* first = nullptr, void* second = nullptr) {
        Game game(lab, quality, first), plain(lab, quality, second);
        const auto change = [](Game& one, bool high) { one.pipeline->setOutput({.hdr = high ? gpu::Hdr::always : gpu::Hdr::off, .paperWhite = 160}); };
        unsigned frame = 0;
        const auto step = [&](const std::string& when) {
            const auto picture = [&](Game& one) {
                one.draw(frame % frames);
                return first ? look(one) : one.picture();
            };
            const auto drawn = picture(game);
            same(drawn, picture(plain), when.c_str());
            ++frame;
        };
        step("The picture before");
        for (const bool high : {true, false}) {
            unsigned made = 0;
            for (;; ++made) {
                lab.refuse(call, made);
                const auto error = failure([&] { change(game, high); });
                if (!calls::refused()) {
                    require(error.empty(), "The change failed without a refusal: " + error);
                    break;
                }
                require(made < 100, "The change has more than a hundred steps");
                if (error.empty()) { // The second try helped.
                    change(game, !high);
                    continue;
                }
                say("%s, %s, step %u: %s", what, high ? "to HDR" : "to SDR", made + 1, error.c_str());
                const auto state = game.pipeline->output(), old = plain.pipeline->output();
                require(state.hdr == old.hdr && state.format == old.format && state.paperWhite == old.paperWhite, "The report names the refused output");
                step("The picture after the refusal");
            }
            require(made || (vulkan && !high), std::string("Nothing was refused: ") + what); // The smaller image of SDR finds memory that Vulkan still holds.
            change(plain, high);
            require(game.pipeline->output().hdr == high, "The report does not name the new output");
            step("The picture after the change");
        }
    };
    refuse("The image without a window", Call::create);
    if (vulkan) return; // A window of Vulkan offers HDR only on a display that shows it.
    const Window windows[]{window(lab), window(lab)};
    refuse("The images of the window", Call::resize, windows[0].get(), windows[1].get());
    const Window others[]{window(lab), window(lab)};
    refuse("The colours of the window", Call::colours, others[0].get(), others[1].get());
}

#ifdef RAYSYNAPSE_VULKAN
void presentFailure(const Lab& lab) {
    presentError(lab, Call::present, VK_ERROR_OUT_OF_DATE_KHR, "Present returned VK_ERROR_OUT_OF_DATE_KHR");
    const auto surface = window(lab);
    auto game = std::make_unique<Game>(lab, lasting(), surface.get());
    game->draw(0, 3);
    (void)calls::take();
    lab.refuse(Call::present, 0, VK_ERROR_SURFACE_LOST_KHR);
    bool typed = false;
    const auto error = failure([&] {
        try {
            game->draw(3);
        } catch (const gpu::VulkanSurfaceLost&) {
            typed = true;
            throw;
        }
    });
    require(calls::refused() && typed, "The fault did not happen");
    require(count(calls::take(), Kind::submit) == 1, "The frame behind the error was not submitted once");
    say("Present returned VK_ERROR_SURFACE_LOST_KHR: %s", error.c_str());
    game->draw(4, frames); // The device works on.
    same(game->picture(), windowed(lab, 4), "The picture after the lost surface");
}
void surfaceReacquire(const Lab& lab) {
    const auto& wanted = clean(lab);
    auto first = window(lab);
    auto game = std::make_unique<Game>(lab, lasting(), first.get());
    (void)calls::take();
    game->draw(0, 3);
    require(presents(calls::take()) == 3, "The window took no picture");
    if (lab.faulty) first.reset(); // The surface goes with its window.
    std::string error;
    bool typed = false;
    for (unsigned i = 0; i < 8 && error.empty(); ++i)
        error = failure([&] {
            try {
                game->draw(3);
            } catch (const gpu::VulkanSurfaceLost&) {
                typed = true;
                throw;
            }
        });
    require(typed, "The library did not report the lost surface. " + error);
    say("Reported by the driver: %s", error.c_str());
    game.reset();
    const auto second = window(lab);
    game = std::make_unique<Game>(lab, lasting(), second.get());
    (void)calls::take();
    game->draw(0, frames);
    require(presents(calls::take()) == frames, "The new window took no picture");
    same(game->picture(), wanted, "The picture in the new window");
    say("%u frames presented in a new window", frames);
}
#else
// ---- Direct3D 12 alone.
// The control goes on in the same game, because patched programs take long to create. It leaves out one transition,
// which the validation has to find where a program reads the picture.
void shaderValidation(const Lab& lab) {
    static std::unique_ptr<Game> game;
    static Lab checked;
    if (lab.faulty) {
        const auto& wanted = clean(lab); // From before the validation starts.
        checked = lab;
        checked.config.debug = checked.config.debugShaders = true;
        game = std::make_unique<Game>(checked);
        (void)calls::messages();
        game->draw(0, frames);
        same(game->picture(), wanted, "The validated picture");
        const auto found = calls::messages();
        require(!found.all, std::to_string(found.all) + " messages of the validation, first " + found.first);
        say("0 messages of the debug layer with validation inside the programs in %u frames", frames);
        return;
    }
    calls::refuse(Call::transition);
    (void)failure([&] {
        game->draw(frames);
        (void)game->picture();
    });
    (void)failure([] { game.reset(); });
    const auto left = calls::refused();
    const auto found = calls::messages();
    require(!left || !found.inside, std::to_string(found.inside) + " messages from inside the programs, first " + found.first.substr(0, 160));
}

struct Buffers {
    explicit Buffers(gpu::d3d12::Context& owner)
        : context(owner), target(owner.buffer(size, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Target")),
          result(owner.buffer(size, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Result")), allocator(owner.allocator()),
          list(owner.commandList(*allocator.Get())) {
        gpu::d3d12::check(list->Close(), "Close");
    }
    void put(unsigned value) {
        const auto from = context.stage(size);
        std::fill_n(reinterpret_cast<unsigned*>(from.data), 64, value);
        auto& ahead = context.ahead();
        ahead.CopyBufferRegion(target.Get(), 0, from.buffer, from.offset, size);
        gpu::d3d12::transition(ahead, *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    }
    void record() {
        gpu::d3d12::check(allocator->Reset(), "Reset");
        gpu::d3d12::check(list->Reset(allocator.Get(), nullptr), "Reset");
        list->CopyBufferRegion(result.Get(), 0, target.Get(), 0, size);
    }
    unsigned value() const {
        const gpu::d3d12::Mapping mapped(*result.Get(), {0, SIZE_T(size)});
        return *reinterpret_cast<const unsigned*>(mapped.data());
    }
    static constexpr UINT64 size = 64 * sizeof(unsigned);
    gpu::d3d12::Context& context;
    gpu::d3d12::Resource target, result;
    gpu::d3d12::ComPtr<ID3D12CommandAllocator> allocator;
    gpu::d3d12::ComPtr<gpu::d3d12::List> list;
};
void partialExecution(const Lab& lab) {
    gpu::d3d12::Context context({});
    Buffers buffers(context);
    buffers.put(1);
    buffers.record();
    context.wait(context.submit(*buffers.list.Get()));
    require(buffers.value() == 1, "The first submission is wrong");
    const auto device = calls::device();
    const auto before = context.latest();
    buffers.put(2); // The queue takes this copy and refuses the frame behind it.
    buffers.record();
    (void)calls::take();
    lab.refuse(Call::tail);
    const auto error = failure([&] { (void)context.submit(*buffers.list.Get()); });
    const auto events = calls::take();
    require(calls::refused() && !error.empty(), "The fault did not happen");
    const auto sent = std::ranges::find(events, Kind::submit, &Event::kind);
    require(sent != events.end() && sent->a == 1, "The queue did not take the first list alone");
    require(context.latest() == before && !context.finished(before + 1), "The refused tail counts as complete");
    require(!count(events, Kind::destroy, device), "The first list lost what it reads");
    require(buffers.value() == 1, "The refused tail wrote its result");
    say("Prefix executed, tail refused: %s", error.c_str());
    // The game gives the context up. Its end waits for the prefix, which still had its memory.
    context.forget();
    context.drain();
    require(!context.lost(), "The device was lost");
    Buffers next(context);
    next.put(3);
    next.record();
    context.wait(context.submit(*next.list.Get()));
    require(next.value() == 3, "The next submission is wrong");
    say("Serial %llu stayed, the next submission has serial %llu", static_cast<unsigned long long>(before), static_cast<unsigned long long>(context.latest()));
}
// A window that follows its display gets a new size there. The display shows HDR, and the images are refused, once for the
// change to HDR and once for the size. Both times the window goes on at the old size.
void followRefusal(const Lab& lab) {
    auto quality = lasting();
    quality.outputPass = true;
    const Window windows[]{window(lab), window(lab)};
    Game game(lab, quality, windows[0].get()), plain(lab, quality, windows[1].get());
    const auto follow = [](Game& one) { one.pipeline->setOutput({.hdr = gpu::Hdr::available, .paperWhite = 160}); };
    const auto larger = [](Game& one) { one.pipeline->resize(432, 288); };
    unsigned frame = 0;
    const auto step = [&](const char* what) {
        game.draw(frame % frames);
        const auto drawn = look(game);
        plain.draw(frame++ % frames);
        same(drawn, look(plain), what);
    };
    for (unsigned i = 0; i < 2; ++i) {
        calls::displays(false);
        follow(game), follow(plain);
        require(!game.pipeline->output().hdr, "The window does not follow its display");
        step("The picture before");
        calls::displays(true);
        lab.refuse(Call::resize, i);
        const auto error = failure([&] { larger(game); });
        require(calls::refused() && !error.empty(), "The fault did not happen");
        const bool hdr = game.pipeline->output().hdr;
        require(hdr == (i == 1), "The report names another output than the window shows");
        say("%s refused: %s", i ? "The size" : "HDR", error.c_str());
        if (hdr) follow(plain);
        step("The picture at the old size");
    }
    for (auto* one : {&game, &plain}) {
        larger(*one);
        one->view.width = 432, one->view.height = 288;
        one->view.camera.aspect = 1.5f;
    }
    require(game.pipeline->output().hdr, "The window does not follow its display");
    step("The picture at the new size");
}
// Bounce light that traces makes its trees again after a scene edit. Each part of them is refused in turn. The frame has
// bounce light without rays then, and the next edit tries again.
void bounceRefusal(const Lab& lab) {
    auto quality = lasting();
    quality.diffuseGrid = true;
    quality.diffuseDraws = 8;
    auto traced = effects;
    traced.indirect = 1;
    traced.diffuseLight = gpu::DiffuseLight::enhanced;
    Game game(lab, quality);
    game.draw(0, traced);
    require(game.pipeline->diffuseLight() == gpu::DiffuseTechnique::rayTraced, "This graphics card does not trace bounce light");
    unsigned made = 0;
    for (;; ++made) {
        const render::SceneEdit::Range all{0, 2};
        (void)game.pipeline->edit({.draws = {&all, 1}});
        lab.refuse(Call::create, made);
        const auto error = failure([&] { game.draw(made % frames, traced); });
        const bool refused = calls::refused();
        require(error.empty(), "The frame was lost: " + error);
        require(game.pipeline->diffuseLight() == (refused ? gpu::DiffuseTechnique::surface : gpu::DiffuseTechnique::rayTraced), "The report names another technique");
        if (!refused) break;
        require(made < 100, "The trees have more than a hundred parts");
        game.draw((made + 1) % frames, traced);
    }
    require(made >= 4, "Fewer parts were refused than the trees have");
    say("Refused each of %u parts of the trees, and the light went on without rays", made);
}
void descriptorDelay(const Lab& lab) {
    auto game = std::make_unique<Game>(lab, mapped());
    const auto red = cache(*game, 0);
    game->draw(0);
    const auto device = calls::device();
    lab.hold();
    (void)calls::take();
    game->draw(0);
    const auto first = places(calls::take(), Kind::bind);
    require(calls::pending(), "No frame was pending");
    require(game->pipeline->selectMaterialMaps(red, false), "Could not select the other version");
    (void)calls::take();
    game->draw(0);
    const auto second = places(calls::take(), Kind::bind);
    unsigned own = 0;
    for (const auto place : second) own += !first.contains(place);
    require(own, "Both frames read the same version");
    say("Two frames pending, %u of %zu places belong to the second version alone", own, second.size());
    {
        const Opener opener;
        game.reset();
    }
    const auto events = calls::take();
    require(!early(events, device) && count(events, Kind::destroy, device), "Descriptors went before both fences");
    say("0 of %u objects destroyed before both fences", count(events, Kind::destroy, device));
}
#endif

struct Case {
    const char* name;
    void (*run)(const Lab&);
};
constexpr Case cases[]{
#ifdef RAYSYNAPSE_VULKAN
    {"surface-reacquire", surfaceReacquire},
    {"present-failure", presentFailure},
    {"history-refusal", historyRefusal},
    {"overlap-refusal", overlapRefusal},
#else
    {"partial-execution", partialExecution},
    {"descriptor-delay", descriptorDelay},
    {"follow-refusal", followRefusal},
    {"bounce-refusal", bounceRefusal},
#endif
    {"field-map-failure", fieldMapFailure},
    {"field-delayed-destruction", fieldDelayedDestruction},
    {"field-replacement", fieldReplacement},
    {"views-refusal", viewsRefusal},
    {"views-partial", viewsPartial},
    {"hud-retry", hudRetry},
    {"sky-retry", skyRetry},
    {"failed-submit", failedSubmit},
    {"partial-upload", partialUpload},
    {"async-cancel", asyncCancel},
    {"retry", retry},
    {"workers-refusal", workersRefusal},
    {"present-or-surface-error", presentOrSurfaceError},
    {"cross-device-teardown", crossDeviceTeardown},
    {"stale-generation", staleGeneration},
    {"provider-replacement", providerReplacement},
    {"samples-refusal", samplesRefusal},
    {"upscaler-tables", upscalerTables},
    {"size-refusal", sizeRefusal},
    {"profile-refusal", profileRefusal},
    {"forward-size-refusal", forwardSizeRefusal},
    {"forward-hud-refusal", forwardHudRefusal},
    {"edit-refusal", editRefusal},
    {"present-refusal", presentRefusal},
    {"output-refusal", outputRefusal},
    {"first-targets", firstTargets},
    {"state-restoration", stateRestoration},
    {"delayed-descriptors", delayedDescriptors},
#ifndef RAYSYNAPSE_VULKAN
    {"gpu-based-validation", shaderValidation}, // Last, because it stays on for every later device of the process.
#endif
};
} // namespace

int main(int argc, char** argv) try {
    const bool debug = argc > 3 && std::string_view(argv[argc - 1]) == "--debug";
    argc -= debug;
    require(argc == 3 || argc == 4, "Supply the staged shader directory, an output directory, optionally the names of cases with commas between them, and optionally --debug");
    require(argc == 4 || !debug, "Name the cases for --debug. Some count calls, and gpu-based-validation would go on with another graphics card");
    fs::create_directories(argv[2]);
    Lab lab{{.width = 288, .height = 192, .shaderDirectory = argv[1], .debug = debug}, argv[2]};
    const std::string chosen = argc == 4 ? "," + std::string(argv[3]) + "," : "";
    unsigned failed = 0, ran = 0;
    for (const auto& test : cases) {
        if (!chosen.empty() && !chosen.contains("," + std::string(test.name) + ",")) continue;
        ++ran;
        std::printf("Case %s\n", test.name);
        std::fflush(stdout);
        lab.faulty = true;
        const auto error = failure([&] { test.run(lab); });
        calls::forget();
        calls::releaseCompilers();
        (void)calls::refused();
        (void)calls::take();
        lab.faulty = false;
        if (error.empty()) say("Once more, without the fault");
        const auto control = error.empty() ? failure([&] { test.run(lab); }) : "";
        calls::forget();
        calls::releaseCompilers();
        (void)calls::take();
        if (error.empty() && !control.empty()) std::printf("  Control: %s\nPassed %s\n", control.c_str(), test.name);
        else std::printf("Failed %s: %s\n", test.name, error.empty() ? "it also passes without its fault" : error.c_str()), ++failed;
        std::fflush(stdout);
    }
    require(ran, "No such case");
    std::printf("%u of %u cases passed on %s\n", ran - failed, ran, Game(lab).pipeline->adapter().c_str());
    say("Every device is gone"); // A crash after this line is one at the end of the program.
    return failed ? 1 : 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Fault test failed. %s\n", error.what());
    return 1;
}
