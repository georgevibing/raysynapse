// SPDX-License-Identifier: MIT
// Fires: live fire and smoke of the stock Pipeline (docs/volumes.md). A log fire, a yard with five burning drums and
// a car that burns its tyres. No shader and no pass of its own. The window, the keyboard and the web page are the
// starter's (host/). places.hpp says what burns.
#include "host/game.hpp"
#include "host/world.hpp"
#include "places.hpp"
#include "raster.hpp"

#include <raysynapse/stage/stage.hpp>
#include <raysynapse/text/hud.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;

namespace {
// FIRES=yard,wind in the environment, or ?fires=yard,wind in the browser, for check.mjs:
//   logs, yard, tyres, none   The place. none keeps the yard and sends an empty list.
//   wind, gust  Steady wind, or a gust from the second second on.
//   cut         Shuts the fuel after three seconds and lets it in again after five.
//   ball        Swings a ball through the first drum.
//   turn        Goes round the fire. near: puts the camera into the smoke. above: 18 m away, as in a game seen from above.
//   fog         Volumetric fog around the fires.
//   pane        Tinted panes before the first drum and between two others. glass: the first one bends light.
//   four        Four scene samples a pixel. split: two views of the same fires, side by side.
//   off         A pipeline without Quality::volumes. reduced: the fallback. large: more cells than the preset.
//   paused      Holds the gas still after two seconds. mistake: a broken source for one second.
//   bare        No words on the picture.
std::string options() {
#ifdef __EMSCRIPTEN__
    return emscripten_run_script_string("new URLSearchParams(location.search).get('fires') || ''");
#else
    char* value = nullptr;
    std::size_t length = 0;
    _dupenv_s(&value, &length, "FIRES");
    const std::string out = value ? value : "";
    std::free(value);
    return out;
#endif
}
enum class Place { logs, yard, tyres };

class Fires final : public host::Game {
    const std::string asked = options();
    const std::filesystem::path content;
    const gpu::Config config;
    stage::Stage stage;
    materials::Environment sky = night();
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::vector<stage::Object> actors;
    stage::Model ground, bowl, drum, body, tyre, ball, pane;
    stage::Object chassis, swinging;
    std::array<stage::Object, 4> tyres;
    places::Fires fires;
    places::Bark bark;
    Place place = Place::logs;
    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    host::FreeFlight flight;
    std::string problem;
    float time = 0, burn = 1, gust = 0, turned = 0;
    double seconds = 0;
    bool lit = true, windy = false, live = true, scripted = false;
    unsigned tick = 0;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    std::vector<double> times;
#endif

    static materials::Environment night() {
        constexpr unsigned width = 64, height = 32;
        std::vector<vec3> pixels(width * height);
        for (unsigned y = 0; y < height; ++y) {
            const float up = std::cos((float(y) + .5f) / height * glm::pi<float>());
            std::fill_n(pixels.begin() + y * width, width, glm::mix(vec3(.010f, .011f, .013f), vec3(.012f, .019f, .030f), glm::smoothstep(-.1f, .3f, up)));
        }
        return materials::bakeEnvironment(width, height, pixels, 32, 64);
    }
    [[nodiscard]] bool has(const char* word) const { return asked.contains(word); }

    gpu::Quality quality() const {
        auto q = raster::quality(sky);
        q.screenReflections = raster::level().reflections;
        q.fogTile = has("fog") ? 8 : 0;
        q.lobes = has("glass");
        if (has("four"))
            q.sceneSamples = 4;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        q.benchmark = true;
#endif
        if (has("off"))
            return q;
        q.volumes = unsigned(places::drums.size()); // The maximum number that burns at once.
        q.volumeCells = has("large") ? 1u << 21 : host::preset == host::Preset::high ? 1u << 19 : 1u << 18;
        if (host::preset == host::Preset::low || has("reduced"))
            q.volumeTechnique = gpu::VolumeTechnique::reduced;
        return q;
    }
    void restart() {
        pipeline.reset();
        pipeline = std::make_unique<gpu::Pipeline>(stage.scene(), config, quality());
        raster::shadows(*pipeline);
    }
    void go(Place next) {
        for (const auto& actor : actors)
            (void)stage.remove(actor);
        actors.clear();
        place = next;
        const auto put = [&](const stage::Model& model, const mat4& at = mat4(1)) { return actors.emplace_back(stage.spawn(model, at)); };
        if (place == Place::logs)
            put(bowl);
        else
            put(ground);
        if (place == Place::yard) {
            for (const auto at : places::drums)
                put(drum, glm::translate(mat4(1), at));
            if (has("ball"))
                swinging = put(ball);
            if (has("pane") || has("glass"))
                for (const vec3 at : {vec3(.15f, 1.25f, 1.2f), vec3(-1.6f, 1.25f, -3)})
                    put(pane, glm::translate(mat4(1), at));
        }
        if (place == Place::tyres) {
            chassis = put(body);
            for (auto& each : tyres)
                each = put(tyre);
        }
    }
    [[nodiscard]] vec3 ballAt(float t) const { return {1.1f * std::sin(2.2f * t), 1.25f, .05f}; }

    render::Perspective camera(float aspect) const {
        const auto look = [&](vec3 eye, vec3 at, float fov) { return render::Perspective{eye, glm::normalize(at - eye), fov, aspect, .05f, 200}; };
        if (place == Place::logs) { // The camera of The Last Coal.
            const float orbit = .48f + turned, height = .255f, radius = has("near") ? .3f : 1.47f;
            const vec3 at(0, has("near") ? .8f : .415f, 0);
            return look(at + radius * vec3(std::sin(orbit) * std::cos(height), std::sin(height), std::cos(orbit) * std::cos(height)), at, 2 * std::atan(.39f));
        }
        if (has("above")) {
            const vec3 at(0, .5f, -1);
            return look(at + 18.f * vec3(std::sin(turned) * .743f, .669f, std::cos(turned) * .743f), at, .61f);
        }
        if (place == Place::yard)
            return look(vec3(std::sin(turned) * 6.2f, 1.75f, std::cos(turned) * 6.2f), {.1f, 1.25f, -1}, .75f);
        return look({9.5f * std::cos(turned), 2.2f, 9.5f * std::sin(turned)}, {0, 1.4f, 0}, .7f);
    }

  public:
    Fires(const gpu::Config& config, const std::filesystem::path& content)
        : content(content), config(config),
          font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))) {
        bowl = stage.load(places::hearth(), "Hearth");
        drum = stage.load(places::drum(), "Drum");
        body = stage.load(places::car(), "Car");
        tyre = stage.load(places::wheel(), "Wheel");
        {
            render::MeshBuilder b;
            (void)b.mesh(b.geometry(render::sphere(.16f)), b.material({.name = "Ball", .base = {.3f, .3f, .3f, 1}, .roughness = .5f}), mat4(1));
            ball = stage.load(b.finish(), "Ball");
        }
        if (has("pane") || has("glass")) {
            render::MeshBuilder b;
            render::Material m{.name = "Pane", .base = {.25f, .8f, .55f, .45f}, .roughness = .08f};
            if (has("glass")) {
                m.base = {.7f, .95f, .85f, 1};
                m.lobes.transmission = 1;
                m.lobes.thickness = .25f;
            } else {
                m.blend = true;
            }
            (void)b.mesh(b.geometry(render::box(.9f, 1.5f, .03f)), b.material(m), mat4(1));
            pane = stage.load(b.finish(), "Pane");
        }
        {
            render::MeshBuilder b;
            const auto slab = b.material({.name = "Ground", .base = {.055f, .056f, .06f, 1}, .roughness = .38f});
            (void)b.mesh(b.geometry(render::plane(40, 40)), slab, glm::rotate(mat4(1), -glm::half_pi<float>(), vec3(1, 0, 0)));
            const auto wall = b.material({.name = "Wall", .base = {.16f, .14f, .13f, 1}, .roughness = .85f});
            (void)b.mesh(b.geometry(render::box(14, 3.2f, .3f)), wall, glm::translate(mat4(1), vec3(1, 1.6f, -9)));
            (void)b.mesh(b.geometry(render::box(.25f, 2.4f, .25f)), wall, glm::translate(mat4(1), vec3(-.75f, 1.2f, .9f)));
            ground = stage.load(b.finish(), "Yard");
        }
        go(has("yard") || has("none") ? Place::yard : has("tyres") ? Place::tyres : Place::logs);
        restart();
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    void choose() override { restart(); }

    host::Input script(unsigned frame) override {
        scripted = true;
        tick = frame;
        return {};
    }
    void update(const host::Input& input, float step) override {
        if (scripted && pipeline->volumeState().waiting) { // The browser has not yet reported whether there is memory for the gas. The script starts after that.
            seconds = 0;
            return;
        }
        if (scripted) {
            step = 1.f / 60;
            lit = !has("cut") || time < 3 || time > 5;
            live = !has("paused") || time < 2;
        }
        constexpr std::array keys{host::Key::digit1, host::Key::digit2, host::Key::digit3};
        for (unsigned i = 0; i < keys.size(); ++i)
            if (input.pressed(keys[i]))
                go(Place(i));
        if (input.pressed(host::Key::space))
            lit = !lit;
        if (input.pressed(host::Key::q))
            windy = !windy;
        if (input.pressed(host::Key::e))
            gust = 1;
        if (input.pressed(host::Key::c))
            live = !live;
        time += step;
        seconds = live ? step : 0;
        turned += step * (has("turn") ? .35f : 0.f);
        gust = std::max(0.f, has("gust") && std::abs(time - 2.5f) < .4f ? 1.f : gust - 1.4f * step);
        burn = glm::clamp(burn + (lit ? 2.f : -1.2f) * step, 0.f, 1.f);
        if (!flight.update(input, step, camera(1)))
            turned += input.move().x * 1.2f * step;

        vec3 wind = (windy || has("wind") ? vec3(.7f, 0, .15f) : vec3(0)) + gust * vec3(1.9f, 0, .3f);
        fires.clear();
        if (place == Place::logs)
            places::logs(fires, bark, burn, wind);
        else if (place == Place::yard) {
            std::vector<gpu::VolumeMover> movers;
            if (has("ball")) {
                const vec3 at = ballAt(time);
                (void)stage.move(swinging, glm::translate(mat4(1), at));
                movers.push_back({at, at, .17f, (at - ballAt(time - step)) / step});
            }
            places::yard(fires, burn, wind, movers);
        } else {
            const auto d = places::drive(time);
            (void)stage.move(chassis, d.pose);
            for (std::size_t i = 0; i < tyres.size(); ++i) {
                const bool rear = i > 1;
                auto at = glm::translate(d.pose, vec3(i & 1 ? .78f : -.78f, .33f, rear ? -1.35f : 1.35f));
                if (!rear)
                    at = glm::rotate(at, .6f, vec3(0, 1, 0));
                (void)stage.move(tyres[i], glm::rotate(at, time * (rear ? 60.f : 14.f), vec3(1, 0, 0)));
            }
            places::tyres(fires, time, burn, wind);
        }
        if (has("none"))
            fires.clear();
        if (has("mistake") && tick > 60 && tick < 120 && !fires.sources.empty())
            fires.sources[0][0].radius = 0;
        stage.update(step);
    }

    void draw(unsigned width, unsigned height) override {
        const float aspect = float(width) / float(height);
        const auto view = flight.active() ? flight.camera(aspect) : camera(aspect);
        pipeline->resize(width, height);
        (void)stage.sync(*pipeline);
        gpu::Lighting light;
        light.clear = vec4(.004f, .006f, .010f, 1);
        light.direction = glm::normalize(vec3(-.5f, .7f, .35f));
        light.radiance = vec3(.24f, .34f, .50f); // The moon.
        light.exposure = 2.2f;
        gpu::Effects effects;
        effects.center = {0, 0, 0};
        effects.extent = 10;
        effects.bias = .01f;
        effects.indirect = effects.bounceRadius = 0;
        effects.reflections = raster::level().reflections ? 1.f : 0.f;
        effects.samples = 1;
        effects.continuousLighting = true; // The ball and the car move their lamps.
        effects.finish = {.filmic = true, .contrast = 1.08f, .saturation = 1.15f, .bloom = raster::level().bloom};
        raster::bloom(effects, false);
        effects.contactShadows.enabled = raster::level().contactShadows;
        effects.rayShadows.enabled = raster::level().rayShadows;
        if (has("fog"))
            effects.fog.extinction = .06f;

        // The fires of this frame. Add the lamps first, because a volume refers to its lamps by index.
        pipeline->setLights(fires.lamps);
        problem.clear();
        try {
            if (!has("off"))
                pipeline->setVolumes(fires.finish(), seconds);
        } catch (const std::invalid_argument& error) {
            problem = error.what(); // The gas of the last good frame stays.
        }
        if (has("split")) {
            const gpu::RenderTarget half{width / 2, height, UINT32_MAX, light.clear};
            pipeline->setTargets(std::array{half, half});
        }
        words(width, height);
        const render::ViewInput input{.camera = view, .width = width, .height = height, .time = time, .sampling = render::Sampling::temporal};
        if (has("split")) {
            // The gas takes one step for both views.
            for (unsigned i = 0; i < 2; ++i) {
                auto half = input;
                half.width = width / 2;
                half.camera = camera(.5f * aspect);
                if (i)
                    half.camera = {{3, 3.2f, -8}, glm::normalize(vec3(-3, -2.2f, 8)), .75f, .5f * aspect, .05f, 200};
                pipeline->renderTo(i, half, light, effects, stage.policy());
            }
            pipeline->present(hud);
        } else {
            pipeline->draw(input, light, effects, stage.policy());
        }
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        if (scripted) {
            pipeline->benchmarkWait();
            if (tick >= 60)
                times.push_back(pipeline->benchmarkSample().gpuMs);
            if (tick % 60 == 0 && !times.empty()) {
                auto sorted = times;
                std::ranges::sort(sorted);
                std::printf("cost median=%.3f p95=%.3f frames=%zu\n", sorted[sorted.size() / 2], sorted[sorted.size() * 95 / 100], sorted.size());
            }
        }
#endif
        if (scripted && (tick % 60 == 0 || tick < 2)) {
            const auto s = pipeline->volumeState();
            std::printf("fires frame=%u technique=%u volumes=%u drawn=%u slowed=%u steps=%u cells=%ux%ux%u layer=%u bytes=%llu problem=%s\n", tick,
                        unsigned(s.technique), s.volumes, s.drawn, s.slowed, s.steps, s.cells.x, s.cells.y, s.cells.z, s.layerScale,
                        (unsigned long long)s.bytes, problem.empty() ? "none" : problem.c_str());
            std::fflush(stdout);
        }
    }

  private:
    void words(unsigned width, unsigned height) {
        (void)fonts.beginFrame();
        hud.clear();
        const float unit = std::min({float(height) / 720, float(width) / 400, 10.f});
        const auto write = [&](const std::string& line, vec2 at, float size) {
            const text::Style style{.size = size * unit, .width = float(width) - 2 * at.x * unit};
            if (style.size < 4 || style.width <= 0)
                return;
            text::draw(hud, fonts, font, line, (at + vec2(0, 2)) * unit, style, {0, 0, 0, .5f});
            text::draw(hud, fonts, font, line, at * unit, style, vec4(1));
        };
        if (has("split")) {
            hud.target(0, {0, 0, width / 2, height});
            hud.target(1, {width / 2, 0, width / 2, height});
        }
        if (!has("bare")) {
            const auto s = pipeline->volumeState();
            char line[200];
            std::snprintf(line, sizeof line, "%u volumes, %u in sight, %u slowed.  %u x %u x %u cells%s", s.volumes, s.drawn, s.slowed,
                          s.cells.x, s.cells.y, s.cells.z, s.technique == gpu::VolumeTechnique::reduced ? ", reduced" : "");
            write("Fires", {32, 22}, 40);
            write(problem.empty() ? line : problem, {34, 78}, 20);
            write("1 logs  2 yard  3 tyres   space fuel   E gust   Q wind   C pause   A D turn   ` fly", {34, 680}, 18);
        }
        if (!has("split")) // Pipeline::present takes the one that shows targets.
            pipeline->setHud(hud);
    }
};
} // namespace

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<Fires>(config, content);
}
