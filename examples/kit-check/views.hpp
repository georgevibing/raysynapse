// SPDX-License-Identifier: MIT
#pragma once
// A window drawn with Pipeline::draw beside render targets that its HUD shows: kit-check --views
// (docs/display.md). A camera goes round a walking character, and a second character turns on a stand
// that only the target's camera sees. Every setup draws the same frames three times:
//   alone    the window without a render target, a plain box where the HUD shows one
//   beside   the target declared while loading, then opened, held, drawn again and closed
//   swapped  the window's own view drawn by a target of the same size, the stand by the window
// views.mjs compares the pictures. "alone" and "beside" must agree to the last bit outside the box.
#include "baked.hpp"

#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>

#include <chrono>
#include <fstream>

namespace viewcheck {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;
using gpu::Hud;

// starter is what the starter's High level asks for, with pages for the window's cascades alone.
// unshadowed is cascades with a target that turns its own shadows off.
enum class Setup { plain, cascades, looks, bounce, grid, starter, unshadowed };
inline constexpr const char* setups[]{"plain", "cascades", "looks", "bounce", "grid", "starter", "unshadowed"};
enum class Role { alone, beside, swapped };
inline constexpr const char* roles[]{"alone", "beside", "swapped"};

inline constexpr unsigned openAt = 10, holdAt = 20, againAt = 26, closeAt = 34, frames = 40;
inline constexpr glm::vec4 box{604, 30, 320, 480}; // The target, one texel a pixel.
inline constexpr glm::vec3 stand{70, 0, 0};        // Behind the far plane of the window's camera.
inline constexpr glm::vec4 panel{.11f, .12f, .14f, 1};

inline std::vector<std::byte> readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        throw std::runtime_error("Cannot read " + path.string());
    std::vector<std::byte> out(std::size_t(in.tellg()));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size()));
    return out;
}

struct World {
    stage::Stage stage{{.vertexBytes = 24u << 20, .indexBytes = 12u << 20, .textureBytes = 8u << 20, .draws = 256, .materials = 64},
                       stage::Skin::gpu};
    stage::Object walker, turner, ball;
    glm::mat4 fit{1};

    explicit World(std::span<const std::byte> rig) {
        render::MeshBuilder b;
        const auto ground = b.material({.name = "Ground", .base = {.42f, .41f, .38f, 1}, .roughness = .35f});
        const auto wall = b.material({.name = "Wall", .base = {.55f, .3f, .2f, 1}, .roughness = .8f});
        const auto metal = b.material({.name = "Metal", .base = {.8f, .8f, .82f, 1}, .roughness = .25f, .metallic = 1});
        const auto lamp = b.material({.name = "Lamp", .base = {0, 0, 0, 1}, .emissive = {6, 3, 1}});
        const auto at = [](float x, float y, float z) { return glm::translate(glm::mat4(1), glm::vec3(x, y, z)); };
        const auto floor = b.geometry(render::box(26, .2f, 26));
        (void)b.mesh(floor, ground, at(0, -.1f, 0));
        const auto post = b.geometry(render::box(.035f, 2, .035f)); // Thinner than a pixel at a distance.
        for (int i = 0; i < 24; ++i)
            (void)b.mesh(post, metal, at(-6 + .5f * float(i), 1, -4));
        const auto block = b.geometry(render::box(1.2f, 1.6f, 1));
        (void)b.mesh(block, wall, at(-2.6f, .8f, -1.6f)), (void)b.mesh(block, wall, at(2.4f, .8f, 1.9f));
        (void)b.mesh(b.geometry(render::box(.9f, .1f, .9f)), lamp, at(-2.6f, 2.4f, 1.4f));
        // The stand: a round plate, and thin rods beside the character that show how clean the edges are.
        (void)b.mesh(b.geometry(render::cylinder(.7f, .7f, .1f, 64)), metal, at(stand.x, -.05f, 0));
        const auto rod = b.geometry(render::box(.012f, 1.9f, .012f));
        for (const float side : {-.62f, .62f})
            (void)b.mesh(rod, metal, at(stand.x + side, .9f, -.3f) * glm::rotate(glm::mat4(1), side * .2f, glm::vec3(0, 0, 1)));
        (void)stage.spawn(stage.load(b.finish(), "Place"));
        render::MeshBuilder m;
        (void)m.mesh(m.geometry(render::sphere(.3f, 48, 24)), m.material({.name = "Ball", .base = {.2f, .5f, .9f, 1}, .roughness = .3f}));
        ball = stage.spawn(stage.load(m.finish(), "Ball"));
        const auto robot = stage.load(rig, "Robot");
        glm::vec3 lo, hi;
        if (!stage.bounds(robot, stage.clip(robot, "Idle"), 0, lo, hi))
            throw std::runtime_error("The robot has no Idle clip");
        fit = glm::translate(glm::scale(glm::mat4(1), glm::vec3(1.7f / (hi.y - lo.y))), -glm::vec3((lo.x + hi.x) / 2, lo.y, (lo.z + hi.z) / 2));
        walker = stage.spawn(robot, fit);
        turner = stage.spawn(robot, glm::translate(glm::mat4(1), stand) * fit);
        if (!stage.play(walker, "Walk", true, 0) || !stage.play(turner, "Idle", true, 0))
            throw std::runtime_error("The robot has no Walk or Idle clip");
        (void)stage.outline(walker, 1), (void)stage.outline(turner, 2);
    }
    unsigned shown = UINT32_MAX;
    void advance(unsigned frame) {
        if (frame == std::exchange(shown, frame))
            return; // The frame of a refused draw, once more.
        const float t = float(frame) / 60;
        const auto turned = [&](glm::vec3 at, float angle) {
            return glm::rotate(glm::translate(glm::mat4(1), at), angle, glm::vec3(0, 1, 0)) * fit;
        };
        (void)stage.move(walker, turned({.8f * std::sin(t * 1.4f), 0, 0}, .6f));
        (void)stage.move(turner, turned(stand, t * 1.5f));
        (void)stage.move(ball, glm::translate(glm::mat4(1), glm::vec3(1.6f * std::cos(t * 2), .3f, 1.2f + .5f * std::sin(t * 2))));
        (void)stage.update(frame ? 1.f / 60 : 0.f);
    }
};

struct View {
    render::ViewInput input;
    gpu::Lighting light;
    gpu::Effects effects;
};

// The camera that walks round the place, as a game's window.
inline View placeView(Setup setup, unsigned frame, unsigned w, unsigned h) {
    const float t = float(frame) / 60, angle = .5f + .35f * t;
    const glm::vec3 eye(5.2f * std::sin(angle), 1.7f, 5.2f * std::cos(angle));
    View v{.input = {.camera = {eye, glm::normalize(glm::vec3(0, .9f, 0) - eye), .85f, float(w) / float(h), .1f, 40},
                     .width = w, .height = h, .time = t, .sampling = render::Sampling::temporal}};
    v.light = {.clear = {.32f, .45f, .62f, 1}, .ambient = glm::vec3(.12f, .14f, .18f), .direction = {.5f, .8f, .35f},
               .radiance = {2.6f, 2.4f, 2.1f}};
    v.effects = {.extent = 9, .indirect = 0, .reflections = 0, .samples = 1};
    v.effects.continuousLighting = true;
    if (setup == Setup::looks || setup == Setup::starter) {
        v.effects.reflections = 1;
        v.effects.exposure = {.mode = gpu::ExposureMode::automatic};
        v.effects.finish.bloom = .1f;
        v.effects.finish.bloomFilter = gpu::BloomFilter::pyramid;
    }
    if (setup == Setup::looks) {
        v.effects.ambientOcclusion = {.enabled = true, .radius = .6f};
        v.effects.fog = {.extinction = .02f, .distance = 30};
        v.effects.outlines[0] = {.line = {1, .8f, .2f, 1}, .hiddenLine = {.3f, .8f, 1, 1}};
    }
    if (setup == Setup::bounce || setup == Setup::starter)
        v.effects.indirect = 1, v.effects.diffuseLight = gpu::DiffuseLight::probes;
    if (setup == Setup::grid)
        v.effects.indirect = 1, v.effects.diffuseLight = gpu::DiffuseLight::shared;
    return v;
}
// The camera in front of the stand, as a character in a menu: another sun, another background.
inline View standView(Setup setup, unsigned frame, unsigned w, unsigned h) {
    const glm::vec3 eye = stand + glm::vec3(0, 1.15f, 3.9f);
    View v{.input = {.camera = {eye, glm::normalize(stand + glm::vec3(0, .88f, 0) - eye), .52f, float(w) / float(h), .1f, 12},
                     .width = w, .height = h, .time = float(frame) / 60, .sampling = render::Sampling::temporal}};
    v.light = {.clear = panel, .ambient = glm::vec3(.25f), .direction = {-.6f, .7f, .9f}, .radiance = {2.8f, 2.7f, 2.6f}};
    v.effects = {.center = stand + glm::vec3(0, .9f, 0), .extent = 1.6f, .indirect = 0, .reflections = 0, .samples = 1};
    v.effects.continuousLighting = true;
    if (setup == Setup::looks || setup == Setup::starter)
        v.effects.exposure = {.mode = gpu::ExposureMode::automatic};
    if (setup == Setup::looks) {
        v.effects.outlines[1] = {.line = {.4f, 1, .6f, 1}, .width = 3};
    }
    // It asks for bounce light too. Beside the window it reads the window's probes, or draws without.
    if (setup == Setup::bounce)
        v.effects.indirect = 1, v.effects.diffuseLight = gpu::DiffuseLight::probes;
    if (setup == Setup::grid)
        v.effects.indirect = 1, v.effects.diffuseLight = gpu::DiffuseLight::shared;
    v.effects.shadows = setup != Setup::unshadowed;
    return v;
}

struct Session {
    World world;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Setup setup;

    static gpu::Quality quality(Setup setup, const World& world) {
        gpu::Quality q{.photometric = true};
        q.skinning = world.stage.skinning();
        if (setup == Setup::cascades || setup == Setup::unshadowed)
            q.shadowPages = 10, q.pageSize = 1024, q.movingShadows = true, q.sceneSamples = 4;
        if (setup == Setup::looks)
            q.outputPass = q.bloomPyramid = q.ambientOcclusion = q.screenReflections = true, q.fogTile = 16, q.outlineSamples = 4;
        if (setup == Setup::bounce || setup == Setup::grid)
            q.diffuseGrid = true;
        if (setup == Setup::starter) {
            q.outputPass = q.bloomPyramid = q.screenReflections = q.diffuseGrid = true;
            q.temporalScale = gpu::TemporalScale::native;
            q.shadowPages = q.sunCascades = 4, q.pageSize = 1024, q.sunDistance = 40;
            q.sunPoolMiB = render::shadows::SUN_POOL_MIB;
        }
        return q;
    }
    Session(const std::filesystem::path& shaders, std::span<const std::byte> rig, Setup which, bool debug, unsigned w, unsigned h,
            bool timed = false)
        : world(rig), setup(which) {
        gpu::Config c{.width = w, .height = h, .shaderDirectory = shaders, .canvas = "#view", .debug = debug, .repeatable = true};
        auto q = quality(which, world);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        q.benchmark = timed;
#else
        (void)timed;
#endif
        pipeline = std::make_unique<gpu::Pipeline>(world.stage.scene(), c, q);
        const render::lights::Light lamps[]{
            {.position = {-1.5f, 2.6f, 2.2f}, .range = 9, .intensity = {14, 9, 5}, .direction = glm::normalize(glm::vec3(.6f, -1, -.9f)),
             .outer = .7f, .inner = .4f},
            {.position = stand + glm::vec3(1.2f, 1.9f, 1.4f), .range = 5, .intensity = {2, 3, 5}}};
        pipeline->setLights(lamps);
        if (which == Setup::cascades || which == Setup::unshadowed) {
            pipeline->setShadowPages({.lights = {0}, .divisions = 1});
            pipeline->setSunCascades(3, 24);
        }
    }
    void begin(unsigned frame) {
        world.advance(frame);
        (void)world.stage.sync(*pipeline);
    }
    void window(const View& v) { pipeline->draw(v.input, v.light, v.effects, world.stage.policy()); }
    void target(unsigned id, const View& v) { pipeline->renderTo(id, v.input, v.light, v.effects, world.stage.policy()); }
};

struct Check {
    struct Shot {
        std::string name;
        std::function<void()> draw;
    };
    std::vector<Shot> shots;
    std::filesystem::path shaders;
    std::vector<std::byte> rig;
    bool debug;
    std::unique_ptr<Session> session;
    unsigned next = 0; // The frame the session draws next.
    std::vector<std::pair<std::string, std::string>> refusals;

    static Hud hud(bool open, bool live) {
        Hud h;
        h.rect({24, 500, 220, 14}, {.1f, .1f, .1f, .7f}).rect({26, 502, 150, 10}, {.8f, .3f, .2f, 1});
        if (open)
            live ? h.target(0, box) : h.rect(box, panel);
        return h;
    }
    void start(Setup setup, Role role) {
        session.reset(); // One canvas, one owner.
        session = std::make_unique<Session>(shaders, rig, setup, debug, width, height);
        next = 0;
        if (role != Role::alone) {
            const auto size = role == Role::swapped ? glm::uvec2(width, height) : glm::uvec2(box.z, box.w);
            const gpu::RenderTarget target{size.x, size.y};
            session->pipeline->setTargets({&target, 1});
        }
    }
    void frame(Setup setup, Role role) {
        auto& s = *session;
        s.begin(next);
        if (role == Role::swapped) {
            s.pipeline->setHud(Hud().target(0, {0, 0, width, height}));
            s.target(0, placeView(setup, next, width, height));
            s.window(standView(setup, next, width, height));
        } else {
            const bool open = next >= openAt && next < closeAt, held = next >= holdAt && next < againAt;
            s.pipeline->setHud(hud(open, role == Role::beside));
            if (role == Role::beside && open && !held)
                s.target(0, standView(setup, next, unsigned(box.z), unsigned(box.w)));
            s.window(placeView(setup, next, width, height));
        }
        ++next;
    }
    template <class Error> void refuse(const char* name, const std::function<void()>& body) {
        try {
            body();
        } catch (const Error& e) {
            refusals.emplace_back(name, e.what());
            return;
        }
        throw std::runtime_error(std::string(name) + " was not refused");
    }

    Check(const std::filesystem::path& directory, const std::filesystem::path& robot, bool debugLayer)
        : shaders(directory), rig(readFile(robot)), debug(debugLayer) {
        for (unsigned s = 0; s < std::size(setups); ++s)
            for (unsigned r = 0; r < std::size(roles); ++r) {
                const auto setup = Setup(s);
                const auto role = Role(r);
                if (role == Role::swapped && setup != Setup::plain && setup != Setup::looks && setup != Setup::starter)
                    continue;
                // Closed, the first open frame, open, held, the first frame after, open again, closed.
                for (const unsigned at : {9u, 10u, 19u, 24u, 26u, 33u, 39u})
                    shots.push_back({std::string(setups[s]) + '-' + roles[r] + '-' + std::to_string(at), [this, setup, role, at] {
                        if (at == 9)
                            start(setup, role);
                        while (next <= at)
                            frame(setup, role);
                    }});
            }
        // Refusals, each followed by a frame that must be the one "alone" draws: nothing was spent.
        const auto alone = [this](unsigned at, bool open) {
            session->begin(at);
            session->pipeline->setHud(hud(open, true));
            session->window(placeView(Setup::plain, at, width, height));
        };
        shots.push_back({"refused-undrawn", [this] {
            start(Setup::plain, Role::beside);
            while (next < openAt)
                frame(Setup::plain, Role::beside);
            refuse<std::invalid_argument>("undeclared", [&] { session->pipeline->setHud(Hud().target(3, box)); });
            session->begin(openAt);
            session->pipeline->setHud(hud(true, true));
            refuse<std::logic_error>("undrawn", [&] { session->window(placeView(Setup::plain, openAt, width, height)); });
        }}); // The window still shows frame 9.
        shots.push_back({"refused-recovered", [this] { // The same frame again, with its target.
            session->target(0, standView(Setup::plain, openAt, unsigned(box.z), unsigned(box.w)));
            session->window(placeView(Setup::plain, openAt, width, height));
            next = openAt + 1;
        }});
        shots.push_back({"changed-refused", [this] {
            const gpu::RenderTarget other[]{{unsigned(box.z), unsigned(box.w)}, {64, 64}};
            session->pipeline->setTargets(other);
            session->begin(next);
            session->pipeline->setHud(hud(true, true));
            refuse<std::logic_error>("changed", [&] { session->window(placeView(Setup::plain, next, width, height)); });
        }}); // Still frame 10.
        shots.push_back({"changed-recovered", [this] {
            while (next < holdAt)
                frame(Setup::plain, Role::beside);
        }}); // Frame 19: a new set restarted nothing in the window.
        shots.push_back({"removed-refused", [this] {
            session->pipeline->setTargets({});
            session->begin(next);
            refuse<std::invalid_argument>("removed", [&] { session->window(placeView(Setup::plain, next, width, height)); });
        }}); // Still frame 19.
        shots.push_back({"removed-recovered", [this, alone] {
            alone(next, false);
            const gpu::RenderTarget target{unsigned(box.z), unsigned(box.w)};
            session->pipeline->setTargets({&target, 1});
            for (++next; next < againAt; ++next)
                alone(next, false);
            while (next <= 33)
                frame(Setup::plain, Role::beside);
        }}); // Frame 33 again.
        shots.push_back({"resized", [this] { // The window changes size, and the target keeps its picture.
            session->pipeline->resize(640, 360);
            session->begin(next);
            session->pipeline->setHud(Hud().target(0, {20, 20, 160, 240}));
            session->window(placeView(Setup::plain, next, 640, 360));
            session->pipeline->resize(width, height);
            session->pipeline->setHud(hud(true, true));
            session->window(placeView(Setup::plain, next, width, height));
        }});
    }
    void draw(std::size_t index) { shots.at(index).draw(); }

    std::string describe() const {
        std::ostringstream text;
        text << R"({"box":[)" << box.x << ',' << box.y << ',' << box.z << ',' << box.w << R"(],"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"refusals":{)";
        for (std::size_t i = 0; i < refusals.size(); ++i)
            text << (i ? "," : "") << '"' << refusals[i].first << R"(":")" << refusals[i].second << '"';
        text << "}}";
        return text.str();
    }
};

// One 480 x 720 character beside a 1920 x 1080 window. views.mjs --cost and kit-check --views-cost
// time the same frames: no target declared, one declared but closed, and one drawn and shown.
enum class Menu { none, closed, open };
inline constexpr const char* menus[]{"no target", "closed", "open"};
struct Cost {
    static constexpr glm::uvec2 size{1920, 1080}, inner{480, 720};
    Session session;
    Menu menu;
    unsigned next = 0;
    double windowMs = 0, targetMs = 0; // What the calls took on the CPU.

    Cost(const std::filesystem::path& shaders, std::span<const std::byte> rig, Setup setup, Menu which, bool timed)
        : session(shaders, rig, setup, false, size.x, size.y, timed), menu(which) {
        if (menu != Menu::none) {
            const gpu::RenderTarget target{inner.x, inner.y};
            session.pipeline->setTargets({&target, 1});
        }
    }
    void frame() {
        using Clock = std::chrono::steady_clock;
        session.begin(next);
        Hud h;
        h.rect({24, 1000, 440, 28}, {.1f, .1f, .1f, .7f});
        if (menu == Menu::open)
            h.target(0, {1300, 180, inner.x, inner.y});
        else
            h.rect({1300, 180, inner.x, inner.y}, panel);
        session.pipeline->setHud(h);
        const auto start = Clock::now();
        if (menu == Menu::open)
            session.target(0, standView(session.setup, next, inner.x, inner.y));
        const auto middle = Clock::now();
        session.window(placeView(session.setup, next, size.x, size.y));
        const auto end = Clock::now();
        targetMs = std::chrono::duration<double, std::milli>(middle - start).count();
        windowMs = std::chrono::duration<double, std::milli>(end - middle).count();
        ++next;
    }
};
#if defined(RAYSYNAPSE_STUDIO_BENCHMARK) && !defined(__EMSCRIPTEN__)
inline void cost(const std::filesystem::path& shaders, const std::filesystem::path& robot, unsigned rounds = 3) {
    const auto rig = readFile(robot);
    std::cout << std::fixed << std::setprecision(3) << "1920 x 1080 window, 480 x 720 target. GPU ms of a frame: the fastest tenth, which other programs disturb least, and the median\n";
    for (const auto setup : {Setup::plain, Setup::looks, Setup::starter}) {
        std::vector<double> times[3];
        for (unsigned round = 0; round < rounds; ++round)
            for (unsigned m = 0; m < 3; ++m) {
                Cost trial(shaders, rig, setup, Menu((m + round) % 3), true);
                for (unsigned i = 0; i < 240; ++i) {
                    trial.frame();
                    trial.session.pipeline->benchmarkWait();
                    if (i >= 60)
                        times[(m + round) % 3].push_back(trial.session.pipeline->benchmarkSample().gpuMs);
                }
            }
        for (unsigned m = 0; m < 3; ++m) {
            auto& t = times[m];
            std::ranges::sort(t);
            std::cout << "  " << setups[int(setup)] << ", " << menus[m] << "  " << t[t.size() / 10] << "  " << t[t.size() / 2] << "\n";
        }
    }
}
#endif
} // namespace viewcheck
