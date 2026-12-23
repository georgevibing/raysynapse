// SPDX-License-Identifier: MIT
// One emissive mesh, no sun, sky, ambient fill or light proxies.
#include "host/game.hpp"
#include "host/state.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace engine;
using Key = host::Key;
using Light = gpu::DiffuseLight;

class LightRoom final : public host::Game {
    gpu::Config config;
    std::filesystem::path content;
    host::World world;
    host::FreeFlight flight;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Light light = Light::automatic;
    bool walking = false, bloom = true, held = false;
    bool contact = false; // Traced contact shadows on top of the probes.
    float time = 0;

    static gpu::Quality quality() {
        gpu::Quality q = base();
#ifdef ENGINE_STUDIO_BENCHMARK
        q.benchmark = std::getenv("RS_BENCH") != nullptr;
#endif
        return q;
    }
    static gpu::Quality base() {
        return {.shadowResolution = 2048, .photometric = true, .shadowPages = 4, .pageSize = 1024, .outputPass = true,
                .ambientOcclusion = true,
                .bloomPyramid = true, .sunCascades = 4, .sunDistance = 80, .diffuseGrid = true};
    }

    struct Slider {
        stage::Object object;
        glm::mat4 start{1};
        glm::vec3 delta{0};
        bool displaced = false;
        float phase = 0;

        void bind(const stage::Level& level, const char* name) {
            const auto index = level.find(name);
            const auto* offset = index ? level.nodes()[*index].property("delta") : nullptr;
            if (!offset || offset->numbers.size() != 3)
                throw std::runtime_error(std::string(name) + " needs a three-number delta. Restore room.glb.");
            const auto& d = offset->numbers;
            object = level.object(*index);
            start = level.nodes()[*index].world;
            delta = glm::vec3(d[0], d[1], d[2]);
        }
        void place(stage::Stage& stage) const {
            auto at = start;
            at[3] += glm::vec4(delta * glm::smoothstep(0.f, 1.f, phase), 0);
            stage.move(object, at);
        }
        void update(stage::Stage& stage, bool toggle, float seconds) {
            if (toggle)
                displaced = !displaced;
            const auto before = phase;
            phase = std::clamp(phase + (displaced ? seconds : -seconds), 0.f, 1.f);
            if (phase != before)
                place(stage);
        }
    } block, emitter;
    void bind() {
        if (std::getenv("RS_VIEW")) world.view = std::atoi(std::getenv("RS_VIEW")); else if (!world.view) world.view = 1;
        world.stage.show(world.models.front().object, false);
        bloom = !std::getenv("RS_NOBLOOM");
    }

  public:
    LightRoom(const gpu::Config& c, const std::filesystem::path& dir) : config(c), content(dir), world(dir) {
        bind();
        config.offscreenClear = {0, 0, 0, 1};
        pipeline = std::make_unique<gpu::Pipeline>(world.stage.scene(), config, quality());
        choose();
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    void choose() override {
        if (const char* m = std::getenv("RS_MODE")) { light = Light::probes; contact = std::string(m) == "traced"; return; }
        light = host::preset == host::Preset::low ? Light::low
                : host::preset == host::Preset::medium ? Light::shared : Light::automatic;
    }
    void inspect(host::StateSnapshot& out) const override {
        host::fillState(out, world, observed);
        if (flight.active()) out.levelCamera.clear();
    }
    void state(host::StateWriter& out) const override {
        const auto active = pipeline->diffuseLight();
        out.text("diffuseLight", active == gpu::DiffuseTechnique::rayTraced ? "rayTraced"
                                 : active == gpu::DiffuseTechnique::probes ? "probes"
                                 : active == gpu::DiffuseTechnique::surface ? "surface" : "off");
        out.text("requested", light == Light::automatic ? "automatic" : light == Light::enhanced ? "enhanced"
                              : light == Light::shared ? "shared" : light == Light::probes ? "probes" : light == Light::low ? "low" : "off");
        out.flag("tracedContact", pipeline->occlusionTraced());
        out.flag("diffuseLimited", pipeline->diffuseLimited());
        out.number("block", block.phase);
        out.number("emitter", emitter.phase);
        out.flag("walking", walking);
        out.flag("bloom", bloom);
        out.integer("drawSlots", std::int64_t(world.stage.scene().draws.size()));
    }
    void reload(host::Saved saved) override {
        world.reload(content, saved != host::Saved::values);
        bind();
        if (saved == host::Saved::shaders)
            host::restartRenderer(pipeline, world, config, quality);
    }
    host::Input script(unsigned frame) override {
        host::Input input;
        const auto press = [&](Key key) { input.edges |= 1u << unsigned(key); };
        const auto tick = frame % 480;
        if (tick == 60 || tick == 180) press(Key::space);
        if (tick == 240 || tick == 360) press(Key::digit4);
        return input;
    }
    void update(const host::Input& input, float seconds) override {
        time += seconds;
        // A thumb-stick flick in a fixed view gives touch players the same controls.
        const auto move = input.move();
        const bool flick = !held && !flight.active() && !input.pressed(Key::backtick);
        held = move != glm::vec2(0);
        if (flick && move.y < -.9f) {
            if (light == Light::off)
                choose();
            else
                light = Light::off;
        }
        if (input.pressed(Key::digit1)) light = Light::off;
        if (input.pressed(Key::digit2)) light = Light::shared;
        if (input.pressed(Key::digit3)) light = Light::automatic;
        if (input.pressed(Key::digit6)) { // Enhanced, probes, then probes with contact shadows.
            contact = light == Light::probes && !contact;
            light = light == Light::enhanced || contact ? Light::probes : Light::enhanced;
        }
        if (input.pressed(Key::enter)) bloom = !bloom;
        static unsigned slides = 0;
        const bool slide = std::getenv("RS_SLIDE") && ++slides % 64 == 0;
        if (false) block.update(world.stage, slide || (!std::getenv("RS_BENCH") && input.pressed(Key::space)), seconds);
        if (false) emitter.update(world.stage, input.pressed(Key::digit4) || (flick && move.x < -.9f), seconds);
        if (input.pressed(Key::digit5) || (flick && move.y > .9f)) {
            walking = !walking;
            world.stage.show(world.models.front().object, walking);
        }
        if (walking) {
            const auto& actor = world.models.front();
            if (std::getenv("RS_STAND")) world.place(actor, {.0f, 0, 1.6f}, glm::radians(150.f));
            else world.place(actor, {0, 0, 1.6f + 1.f * std::sin(time)}, std::cos(time) < 0 ? glm::pi<float>() : 0);
            world.play(actor, "walk");
            (void)world.animate(seconds);
        }
        if ((!flight.active() && input.pressed(Key::c)) || (flick && move.x > .9f))
            world.view = world.view % world.level->cameras() + 1;
        flight.update(input, seconds, world.level->camera(world.view - 1, 1));
    }
    void draw(unsigned w, unsigned h) override {
        const float aspect = float(w) / float(h);
        auto camera = flight.active() ? flight.camera(aspect) : world.level->camera(world.view - 1, aspect);
        if (!flight.active() && world.view == 1 && aspect < 1.5f)
            camera.fovY = 2 * std::atan(1.5f * std::tan(camera.fovY * .5f) / aspect);
        const render::ViewInput view{.camera = camera, .width = w, .height = h, .time = time};
        const auto read = [](const char* name) { glm::vec3 v(0); if (const char* e = std::getenv(name)) (void)std::sscanf(e, "%f,%f,%f", &v.x, &v.y, &v.z); return v; };
        const gpu::Lighting lights{.clear = {0, 0, 0, 1}, .ambient = read("RS_SKY"), .direction = std::getenv("RS_SUN") ? read("RS_SUN") : glm::vec3(0, 1, 0), .radiance = read("RS_POWER")};
        gpu::Effects fx;
        fx.diffuseLight = light;
        fx.indirect = light == Light::off ? 0.f : 1.f;
        fx.bounceRadius = fx.reflections = 0;
        fx.ambientOcclusion = {.enabled = light == Light::probes && contact, .quality = gpu::OcclusionQuality::traced};
        fx.samples = 1;
        if (const char* c = std::getenv("RS_CHANNEL")) { fx.measurement = gpu::Measurement::exposed; fx.channel = unsigned(std::atoi(c)); }
        if (std::getenv("RS_EVERY")) fx.lightPoints = gpu::LightPoints::everyPixel;
        if (bloom)
            fx.finish = {.bloom = .15f, .bloomFilter = gpu::BloomFilter::pyramid};
        pipeline->resize(w, h);
        (void)world.sync(*pipeline);
        static std::vector<render::shade::Capsule> bodies;
        bodies.clear();
        const float soft = std::getenv("RS_SOFT") ? float(std::atof(std::getenv("RS_SOFT"))) : .12f;
        if (std::getenv("RS_BALL") && std::string(std::getenv("RS_BALL")) == "body") bodies.push_back({{-.59f, .53f, 1.53f}, .53f, {-.59f, .53f, 1.53f}, 1});
        static unsigned count = 0;
        const bool half = std::getenv("RS_BENCH") && (++count / 40) % 2;
        if (std::getenv("RS_ROBOT") && !std::getenv("RS_NOBODY") && !half) pipeline->setBodyShade(world.stage.bodyShade(camera.eye), {.softness = soft});
        else pipeline->setBodyShade(bodies, {.softness = soft});
        observed.draw(*pipeline, view, lights, fx, world.stage.policy(), 4);
#ifdef ENGINE_STUDIO_BENCHMARK
        if (std::getenv("RS_BENCH")) {
            static std::vector<double> t[2];
            pipeline->benchmarkWait();
            const auto s = pipeline->benchmarkSample();
            if (count > 120 && count % 40 > 8) t[half].push_back(std::getenv("RS_TOTAL") ? s.gpuMs : s.sceneMs);
            if (count == 1200) for (auto& v : t) { std::ranges::sort(v); std::printf("camera %s median %.3f p95 %.3f ms (%zu)\n", &v == t ? "with" : "without", v[v.size() / 2], v[v.size() * 95 / 100], v.size()); }
        }
#endif
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<LightRoom>(config, content);
}
