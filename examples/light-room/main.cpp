// SPDX-License-Identifier: MIT
// One emissive mesh, no sun, sky, ambient fill or light proxies.
#include "host/game.hpp"
#include "host/state.hpp"
#include <optional>

using namespace raysynapse;
using Key = host::Key;
using Light = gpu::DiffuseLight;

class LightRoom final : public host::Game {
    gpu::Config config;
    std::filesystem::path content;
    host::World world;
    host::FreeFlight flight;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Light light = Light::automatic;
    std::optional<gpu::ProbeTracing> probeComparison;
    bool walking = false, bloom = true, held = false;
    bool contact = false; // Traced contact shadows on top of the probes.
    float time = 0;

    static gpu::Quality quality() {
        return {.shadowResolution = 2048, .photometric = true, .shadowPages = 4, .pageSize = 1024, .outputPass = true,
                .ambientOcclusion = true,
                .bloomPyramid = true, .sunCascades = 4, .sunDistance = 80, .diffuseGrid = true};
    }

    // Both sides of the comparison trace the original sphere. The starter also
    // supplies simpler levels, which would make the hardware request fall back.
    struct RoomPolicy : stage::Policy {
        bool comparing;
        RoomPolicy(const stage::Policy& of, bool compare) : Policy(of), comparing(compare) {}
        void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
            Policy::configure(id, material, style);
            if (comparing)
                style.levels = {};
        }
    };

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
        if (world.models.empty())
            throw std::invalid_argument("game.json names no player model. Restore \"player\" from the starter.");
        if (!world.level || world.level->cameras() < 4)
            throw std::runtime_error("The level has fewer than four cameras. Restore levels/room.glb.");
        if (!world.view) world.view = 1;
        block.bind(*world.level, "Short");
        emitter.bind(*world.level, "Panel");
        block.place(world.stage);
        emitter.place(world.stage);
        world.stage.show(world.models.front().object, walking);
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
        probeComparison.reset();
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
                                 : active == gpu::DiffuseTechnique::hardwareProbes ? "hardwareProbes"
                                 : active == gpu::DiffuseTechnique::probes ? "probes"
                                 : active == gpu::DiffuseTechnique::surface ? "surface" : "off");
        out.text("requested", light == Light::automatic ? "automatic" : light == Light::enhanced ? "enhanced"
                              : light == Light::shared ? "shared" : light == Light::probes ? "probes" : light == Light::low ? "low" : "off");
        out.flag("comparingProbes", probeComparison.has_value());
        out.text("probeTracing", light != Light::probes ? "off"
                                 : probeComparison == gpu::ProbeTracing::preferHardware ? "preferHardware" : "software");
        out.flag("tracedContact", pipeline->occlusionTraced());
        out.flag("diffuseLimited", pipeline->diffuseLimited());
        out.number("block", block.phase);
        out.number("emitter", emitter.phase);
        out.flag("walking", walking);
        out.flag("bloom", bloom);
        out.integer("drawSlots", std::int64_t(world.stage.scene().draws.size()));
    }
    void reload(host::Saved saved) override {
        // Validate the room-specific controls before the starter replaces the live level.
        const auto nextGame = host::readDescription(content);
        if (nextGame.models.empty())
            throw std::invalid_argument("game.json names no player model. Restore \"player\" from the starter.");
        if (nextGame.level.empty())
            throw std::invalid_argument("game.json names no level. Set \"level\" to room.glb.");
        stage::Level next(stage::readLevel(host::readFile(content / "models" / nextGame.level), nextGame.level));
        if (next.cameras() < 4)
            throw std::invalid_argument("The level has fewer than four cameras. Export them with it.");
        Slider{}.bind(next, "Short");
        Slider{}.bind(next, "Panel");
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
        if (input.pressed(Key::digit6) && input.down(Key::shift)) {
            if (light != Light::probes)
                contact = false;
            light = Light::probes;
            probeComparison = probeComparison == gpu::ProbeTracing::preferHardware
                                  ? gpu::ProbeTracing::software : gpu::ProbeTracing::preferHardware;
        } else if (input.pressed(Key::digit6)) { // Enhanced, probes, then probes with contact shadows.
            probeComparison.reset();
            contact = light == Light::probes && !contact;
            light = light == Light::enhanced || contact ? Light::probes : Light::enhanced;
        }
        if (light != Light::probes)
            probeComparison.reset();
        if (input.pressed(Key::enter)) bloom = !bloom;
        block.update(world.stage, input.pressed(Key::space), seconds);
        emitter.update(world.stage, input.pressed(Key::digit4) || (flick && move.x < -.9f), seconds);
        if (input.pressed(Key::digit5) || (flick && move.y > .9f)) {
            walking = !walking;
            world.stage.show(world.models.front().object, walking);
        }
        if (walking) {
            const auto& actor = world.models.front();
            world.place(actor, {0, 0, -2.35f + 2.2f * std::sin(time)}, std::cos(time) < 0 ? glm::pi<float>() : 0);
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
        const gpu::Lighting lights{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
        gpu::Effects fx;
        fx.diffuseLight = light;
        fx.probeTracing = probeComparison.value_or(gpu::ProbeTracing::software);
        fx.indirect = light == Light::off ? 0.f : 1.f;
        fx.bounceRadius = fx.reflections = 0;
        fx.ambientOcclusion = {.enabled = light == Light::probes && contact, .quality = gpu::OcclusionQuality::traced};
        fx.samples = 1;
        if (bloom)
            fx.finish = {.bloom = .15f, .bloomFilter = gpu::BloomFilter::pyramid};
        pipeline->resize(w, h);
        (void)world.sync(*pipeline);
        observed.draw(*pipeline, view, lights, fx, RoomPolicy(world.stage.policy(), probeComparison.has_value()), 4);
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<LightRoom>(config, content);
}
