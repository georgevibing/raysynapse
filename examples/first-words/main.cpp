// SPDX-License-Identifier: MIT
// First Words: a character walks up a wet boardwalk, turns to the camera and speaks. The body plays four clips.
// On top of them run stage.face() for expressions, blinks and gaze (docs/faces.md), sounds.mouth() for the lips
// (docs/speech.md) and stage.swing() for the ponytail (docs/swinging-parts.md). The window and the page come
// from the starter (host/).
#include "host/game.hpp"
#include "host/state.hpp"
#include "host/world.hpp"
#include "shore.hpp"

#include <engine/materials/environment.hpp>
#include <engine/materials/sky.hpp>
#include <engine/render/camera-director.hpp>
#include <engine/render/camera-shots.hpp>
#include <engine/sound/backend.hpp>
#include <engine/sound/sound.hpp>
#include <engine/text/hud.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace engine;
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;

namespace {
// Distance that an in-place walk clip covers, sampled at 120 Hz. In each step the planted foot moves backwards
// at the speed of the body, so the faster backward motion of the two feet is the travelled distance.
std::vector<float> wayOf(const animation::Rig& rig, int clip) {
    animation::Player player;
    if (clip < 0 || !player.bind(rig) || !player.play(clip, false))
        throw std::runtime_error("speaker.rig has no clip to walk with");
    const std::array feet{std::size_t(rig.bone("toes.L")), std::size_t(rig.bone("toes.R"))};
    std::vector<float> way{0};
    std::array<float, 2> last{};
    const int steps = int(std::lround(rig.clips[std::size_t(clip)].duration * 120));
    for (int i = 0; i <= steps; ++i) {
        (void)player.seek(i / 120.);
        const std::array now{player.joints()[feet[0]][3].z, player.joints()[feet[1]][3].z};
        if (i)
            way.push_back(way.back() + std::max({last[0] - now[0], last[1] - now[1], 0.f}));
        last = now;
    }
    return way;
}
float along(const std::vector<float>& way, float seconds) {
    const float at = std::clamp(seconds * 120, 0.f, float(way.size() - 1));
    const auto i = std::min(std::size_t(at), way.size() - 2);
    return glm::mix(way[i], way[i + 1], at - float(i));
}

// The spoken lines with their start times, and the facial expressions beside them.
struct Line {
    float at;
    const char *file, *words;
};
constexpr int loops = 4; // Walk cycles before the stop.
constexpr std::array lines{Line{8.1f, "rainbow", "When the sunlight strikes raindrops in the air, they act as a prism and form a rainbow."},
                           Line{13.0f, "gold", "There is, according to legend, a boiling pot of gold at one end."},
                           Line{17.1f, "nobody", "People look, but no one ever finds it."}};
struct Look {
    float at;
    const char* shape;
    float amount, seconds;
};
constexpr std::array looks{
    Look{.1f, "eyeSquint", .12f, .5f}, // A relaxed eye is slightly narrowed.
    Look{7.0f, "mouthSmile", .42f, .7f},   Look{7.0f, "cheekSquint", .30f, .7f},   Look{7.9f, "mouthSmile", .16f, .5f},  Look{7.9f, "cheekSquint", .10f, .5f},
    Look{8.5f, "browInnerUp", .35f, .3f},  Look{9.6f, "browInnerUp", .05f, .5f},   Look{11.3f, "browOuterUp", .4f, .3f}, Look{12.4f, "mouthSmile", .3f, .5f},
    Look{12.4f, "browOuterUp", 0, .6f},    Look{13.0f, "mouthSmile", .1f, .4f},    Look{13.8f, "browDown", .22f, .3f},   Look{14.7f, "browDown", 0, .4f},
    Look{14.8f, "browInnerUp", .45f, .3f}, Look{14.8f, "browOuterUp", .35f, .3f},  Look{16.6f, "browInnerUp", 0, .6f},   Look{16.6f, "browOuterUp", 0, .6f},
    Look{17.5f, "mouthSmile", .25f, .8f},  Look{18.7f, "mouthSmile", .62f, .7f},   Look{18.7f, "cheekSquint", .55f, .7f}, Look{18.9f, "eyeSquint", .3f, .6f},
    Look{18.9f, "mouthDimple", .3f, .6f},  Look{21.4f, "mouthSmile", .25f, 1.2f},  Look{21.4f, "cheekSquint", .15f, 1.2f}, Look{21.4f, "eyeSquint", .12f, 1.f}};
constexpr float ends = 21.6f; // End of the film and start of the free orbit camera.

enum class View { film, orbit };
} // namespace

class FirstWords final : public host::Game {
    stage::Stage stage{{}, stage::Skin::gpu}; // Skinned on the GPU. Only the vertices of the face are uploaded each frame.
    stage::Model woman;
    stage::Object her{}, land{}, water{};
    std::vector<float> walk, stop;
    float stride = 0, halt = 0; // Metres covered by one walk cycle and by the stop clip.
    materials::SkyPicture picture;
    materials::Environment light;
    std::unique_ptr<gpu::Pipeline> pipeline;
    gpu::Config config;
    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    std::shared_ptr<sound::Offline> reel; // Automated runs render sound offline, in step with the frames and without an audio device.
    sound::Mixer sounds;
    sound::Voice voice;
    std::string saying;
    host::FreeFlight flight;
    camera::Director cameras;
    camera::Subject head;
    camera::Orbit orbit{.distance = .95f, .settle = .5f, .lowest = -.55f, .highest = .3f, .lens = {.focal = 50, .stop = 2.8f}, .walls = false};
    std::vector<camera::Key> meet, arrive, close, side, last;
    camera::Film film;
    vec3 eyes{0}, listener{0}, sway{0}; // Eye position in the standing pose, position of the viewer, and offset of the eyes from the standing pose.
    float place = 0;                    // Position of the character along the walk.
    float time = 0, before = 0, gust = 0;
    unsigned frames = 0;
    const char* clip = "";

    render::Material& find(std::string_view name) {
        if (auto* m = stage.material(woman, name))
            return *m;
        throw std::runtime_error("speaker.rig has no material called " + std::string(name) + ". Build the content again");
    }
    // Skin, eyes, hair and cloth. A game sets the same fields: docs/skin.md, eyes.md, hair.md and surfaces.md.
    void dress() {
        for (const auto& [name, oil] : {std::pair{"face", .22f}, std::pair{"lids", .06f}, std::pair{"limb", .12f}}) {
            auto& skin = find(name);
            skin.coat = oil;
            skin.lobes = {.coatRoughness = .34f, .coatNormalMap = skin.normal, .scatter = 1, .scatterDistance = {.0011f, .0004f, .0002f}};
        }
        (void)stage.bakeThickness(woman, "face"); // Transmission through the ears.
        auto& eye = find("eye");
        eye.roughness = .09f;
        eye.lobes = {.ior = 1.336f, .iris = .30f, .pupilPainted = .30f, .pupil = .36f, .limbus = .13f};
        (void)stage.fitCornea(woman, "eye");
        auto& hair = find("hair");
        hair.roughness = 1;
        hair.lobes = {.ior = 1.55f, .hair = .003f, .hairAcross = .3f};
        for (const char* name : {"lash", "brow"})
            find(name).reflection = .2f;
        find("shade").reflection = 0;
        find("cloth").lobes = {.sheenColour = vec3(.09f, .09f, .10f), .sheenRoughness = .5f};
    }
    // Five shots with physical lenses. The gaze target stays at the position of the viewer, independent of the
    // camera.
    void shots() {
        const vec3 e = eyes, chest = e - vec3(0, .32f, 0);
        const float whole = float(loops) * 1.2333f + 2.2333f, came = float(loops) * stride + halt;
        const auto where = [&](float t) { // Remaining distance to the stop position.
            return -(came - (t < float(loops) * 1.2333f ? stride * t / 1.2333f : float(loops) * stride + along(stop, t - float(loops) * 1.2333f)));
        };
        meet = {{.at = 0, .eye = {.72f, .34f, .9f}, .target = {-.1f, 1.02f, where(0)}, .focal = 32, .stop = 2.8f, .focus = vec3(0, 1.4f, where(0))},
                {.at = 1.8f, .eye = {.70f, .40f, 1.0f}, .target = {-.08f, 1.03f, where(1.8f)}, .focal = 32, .stop = 2.8f, .focus = vec3(0, 1.4f, where(1.8f))},
                {.at = 3.6f, .eye = {.66f, .48f, 1.2f}, .target = {-.05f, 1.05f, where(3.6f)}, .focal = 32, .stop = 2.8f, .focus = vec3(0, 1.4f, where(3.6f))}};
        arrive.clear();
        for (float t = 3.6f; t < whole + .3f; t += .45f)
            arrive.push_back({.at = t - 3.6f, .eye = {-.42f, e.y - .02f, 1.95f - .12f * (t - 3.6f)}, .target = {-.02f, chest.y + .12f, where(t)}, .focal = 45, .stop = 2.4f, .focus = vec3(0, e.y, where(t) + .08f)});
        const float first = 3.6f + arrive.back().at;
        close = {{.at = 0, .eye = e + vec3(.16f, .015f, 1.25f), .target = e + vec3(.015f, -.045f, 0), .focal = 62, .stop = 4, .focus = e},
                 {.at = lines[1].at - .1f - first, .eye = e + vec3(.12f, .01f, 1.02f), .target = e + vec3(.012f, -.04f, 0), .focal = 62, .stop = 4, .focus = e}};
        side = {{.at = 0, .eye = e + vec3(-.86f, .03f, .74f), .target = e + vec3(0, -.05f, -.03f), .focal = 62, .stop = 4, .focus = e},
                {.at = lines[2].at - lines[1].at, .eye = e + vec3(-.93f, .03f, .62f), .target = e + vec3(0, -.05f, -.03f), .focal = 62, .stop = 4, .focus = e}};
        last = {{.at = 0, .eye = e + vec3(.10f, .0f, .98f), .target = e + vec3(.004f, -.035f, 0), .focal = 85, .stop = 5.6f, .focus = e},
                {.at = ends - lines[2].at + .1f, .eye = e + vec3(.07f, -.005f, .84f), .target = e + vec3(.003f, -.032f, 0), .focal = 85, .stop = 5.6f, .focus = e}};
        const std::array all{camera::Shot{.keys = meet, .handheld = .2f, .frame = 1}, camera::Shot{.keys = arrive, .handheld = .3f, .frame = .8f}, camera::Shot{.keys = close, .handheld = .12f, .frame = .8f},
                             camera::Shot{.keys = side, .handheld = .12f, .frame = .9f}, camera::Shot{.keys = last, .handheld = .1f, .frame = .8f}};
        film = camera::Film(all);
    }
    camera::State shot() const {
        auto s = film.state();
        const vec3 now = eyes + sway + vec3(0, 0, place);
        s.eye += sway, s.focus = now;
        return s;
    }
    void restart() {
        pipeline.reset();
        const bool high = host::preset == host::Preset::high, low = host::preset == host::Preset::low;
        gpu::Quality q{.photometric = true, .environment = &light};
        q.sky = &picture;
        q.outputPass = q.bloomPyramid = q.focusBlur = q.lobes = true;
        q.scatterBlur = q.ambientOcclusion = !low;
        q.temporalScale = high ? gpu::TemporalScale::native : gpu::TemporalScale::percent67;
        q.sunPoolMiB = high ? render::shadows::SUN_POOL_MIB : 0;
        q.sunCascades = low ? 2 : 4, q.pageSize = 1024, q.sunDistance = 22;
        q.contactShadows = !low;
        q.rayShadows = high; // On Windows cards that can trace.
        q.screenReflections = true;
        static constexpr gpu::ReflectionPlane mirror[]{{.center = {0, shore::water, 0}, .halfExtent = {320, 320}, .maxRoughness = .2f}};
        if (!low)
            q.reflectionPlanes = mirror;
        q.fogTile = high ? 8 : 16;
        q.skinning = stage.skinning();
        pipeline = std::make_unique<gpu::Pipeline>(stage.scene(), config, q);
    }
    void begin() {
        time = before = 0, clip = "";
        sounds.stop(voice), saying.clear();
        stage.face(her)->clear(0);
        film.play(0);
        (void)stage.move(her, glm::translate(mat4(1), vec3(0, 0, -float(loops) * stride - halt)), stage::Motion::teleport);
    }
    void play(const char* name, bool loop, float fade) {
        if (std::string_view(clip) != name)
            (void)stage.play(her, clip = name, loop, fade);
    }
    // Advances the scene and triggers every event within the step.
    void act(float seconds) {
        // A page is silent until the first user gesture, so the first line waits for it.
        const auto status = sounds.state().status;
        waits = !host::quiet && (status == sound::Status::blocked || status == sound::Status::starting) && time < lines[0].at && time + seconds >= lines[0].at;
        before = time, time += waits ? 0 : seconds;
        const auto passes = [&](float at) { return at >= before && at < time; };
        auto& face = *stage.face(her);
        const float walked = float(loops) * 1.2333f;
        float z = 0;
        if (time < walked)
            play("Walk", true, 0), z = -float(loops) * stride - halt + stride * std::floor(time / 1.2333f) + along(walk, std::fmod(time, 1.2333f));
        else if (time < walked + 2.2333f)
            play("Stop", false, .08f), z = -halt + along(stop, time - walked);
        else
            play(sounds.playing(voice) ? "Talk" : "Idle", true, .45f);
        (void)stage.move(her, glm::translate(mat4(1), vec3(0, 0, place = z)));
        for (const auto& line : lines)
            if (passes(line.at))
                voice = sounds.play(line.file, {.group = sound::groups::speech, .at = eyes, .space = {.close = 1.5f, .reach = 40}}), saying = line.words;
        if (!sounds.playing(voice))
            saying.clear();
        for (const auto& look : looks)
            if (passes(look.at) && face.has(look.shape))
                face.set(look.shape, look.amount, look.seconds);
        face.mouth(sounds.mouth(voice));
        // The gaze turns to the viewer after the first steps.
        if (time < 2.2f)
            face.lookAhead();
        else
            face.look(film.playing() || flight.active() ? listener : cameras.shown().eye);
        gust += seconds;
        if (auto* swing = stage.swing(her)) {
            const float blow = 1.1f + .7f * std::sin(gust * .9f) + .5f * std::sin(gust * 2.3f + 1) + .3f * std::sin(gust * 5.7f);
            swing->wind(vec3(-blow, .1f * blow, -.45f * blow));
        }
    }
    void write(unsigned width, unsigned height) {
        hud.clear();
        (void)fonts.beginFrame();
        const float unit = std::min(float(height) / 720, float(width) / 760), low = float(height) / unit;
        const auto line = [&](std::string_view words, float y, float size, vec4 colour) {
            const text::Style style{.size = size * unit, .width = float(width) * .9f, .align = text::Align::center};
            if (style.size < 4)
                return;
            for (const vec2 off : {vec2(-1, 0), vec2(1, 0), vec2(0, -1), vec2(0, 1), vec2(0, 2.2f)}) // Dark outline, for contrast against bright water.
                text::draw(hud, fonts, font, words, vec2(float(width) * .05f, y * unit) + off * 1.1f * unit, style, {.05f, .03f, .02f, .5f * colour.a});
            text::draw(hud, fonts, font, words, vec2(float(width) * .05f, y * unit), style, colour);
        };
        const auto status = sounds.state().status;
        if (!host::quiet && status == sound::Status::blocked)
            line("Click or press a key to hear her", low - 96, 22, {1, .86f, .6f, 1});
        else if (!saying.empty())
            line(saying, low - 96, 22, vec4(1));
        if (!film.playing() && saying.empty())
            line("Drag to look around her.   1 smile   2 surprise   3 doubt   4 wink   Space say it again   C from the start", low - 52, 16, {1, 1, 1, .75f});
        if (!problem.empty())
            line(problem, 24, 16, {1, .8f, .3f, 1});
    }

  public:
    FirstWords(const gpu::Config& c, const std::filesystem::path& content)
        : config(c), font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))), reel(host::quiet ? sound::offline() : nullptr), sounds(content / "sounds", {.output = reel}) {
        auto evening = materials::loadRadianceHdr(content / "evening.hdr");
        materials::turnPanorama(evening, sunTurn);
        picture = materials::makeSkyPicture(evening);
        for (auto& p : evening.pixels)
            p = glm::min(p, vec3(9, 6, 3.6f)); // Clamp the sun out of the image-based light, because it is a separate light.
        light = materials::bakeEnvironment(evening.width, evening.height, evening.pixels, 128, 128);
        land = stage.spawn(stage.load(shore::make(), "Boardwalk"));
        water = stage.spawn(stage.load(shore::lake(), "Water"));
        woman = stage.load(host::readFile(content / "speaker.rig"), "Speaker");
        dress();
        const auto& rig = *stage.rig(woman);
        walk = wayOf(rig, rig.clip("Walk")), stop = wayOf(rig, rig.clip("Stop"));
        stride = walk.back(), halt = stop.back();
        // Eye position in the idle pose.
        animation::Player still;
        if (!still.bind(rig) || !still.play(rig.clip("Idle")) || !still.seek(0))
            throw std::runtime_error("speaker.rig has no clip called Idle");
        const auto joint = [&](const char* name) { return vec3(still.joints()[std::size_t(rig.bone(name))][3]); };
        eyes = .5f * (joint("eye.L") + joint("eye.R")), listener = eyes + vec3(.05f, 0, 1.1f);
        shots();
        her = stage.spawn(woman);
        (void)stage.layers(her, 2); // Light layer of the key lamp. The lanterns cast no shadows, so they must not light the character through the head.
        // The ponytail. Its parent joint holds the band.
        (void)stage.swing(her, {{.joint = "hair.1", .stiffness = .9f, .drag = .1f, .radius = .018f}});
        for (const auto& line : lines)
            (void)sounds.load(line.file);
        (void)sounds.play("wind", {.volume = .35f, .loop = true});
        restart();
        begin();
    }
    static constexpr float sunTurn = -1.05f, rise = .157f; // Radians. The picture has the sun at +X.
    gpu::Pipeline& renderer() override { return *pipeline; }
    void choose() override { restart(); }
    void state(host::StateWriter& out) const override {
        out.json("sound", sounds.json());
        out.json("scene", "{\"time\":" + std::to_string(time) + ",\"shot\":" + std::to_string(film.playing() ? int(film.shot()) : -1) + ",\"stride\":" + std::to_string(stride) + ",\"eyes\":" + std::to_string(eyes.y) + "}");
    }
    void inspect(host::StateSnapshot& out) const override {
        out.hasCamera = observed.hasCamera, out.camera = observed.camera, out.lighting = observed.lighting;
        out.stats = observed.stats, out.localLights = observed.localLights, out.cascades = observed.cascades;
    }

    // Input of ./dev film, smoke tests and captures: the film, then a smile, a wink and an orbit.
    host::Input script(unsigned frame) override {
        host::Input input;
        const float at = float(frame) / 60 - ends;
        const auto press = [&](host::Key key, float when) { input.edges |= std::lround((at - when) * 60) == 0 ? 1u << unsigned(key) : 0; };
        press(host::Key::digit2, 1), press(host::Key::digit1, 2.4f), press(host::Key::digit4, 4);
        input.look.x = at > .8f && at < 5 ? .006f * std::sin((at - .8f) * 1.5f) : 0;
        return input;
    }

    void update(const host::Input& input, float seconds) override {
        auto& face = *stage.face(her);
        if (input.pressed(host::Key::c))
            begin();
        const bool acting = time < ends;
        if (!acting) {
            if (input.pressed(host::Key::space))
                time = lines[0].at - .3f, film.stop();
            const auto show = [&](host::Key key, std::initializer_list<std::pair<const char*, float>> shapes) {
                if (!input.pressed(key))
                    return;
                face.clear(.35f);
                for (const auto& [shape, amount] : shapes)
                    if (face.has(shape))
                        face.set(shape, amount, .35f);
            };
            show(host::Key::digit1, {{"mouthSmile", .75f}, {"cheekSquint", .6f}, {"eyeSquint", .3f}, {"mouthDimple", .3f}});
            show(host::Key::digit2, {{"browInnerUp", .8f}, {"browOuterUp", .8f}, {"eyeWide", .7f}, {"jawOpen", .22f}});
            show(host::Key::digit3, {{"browDownLeft", .7f}, {"browOuterUpRight", .7f}, {"mouthPress", .35f}, {"mouthLeft", .35f}});
            show(host::Key::digit4, {{"eyeBlinkLeft", 1.f}, {"mouthSmileLeft", .7f}, {"mouthSmileRight", .35f}, {"cheekSquintLeft", .8f}});
            if (input.pressed(host::Key::digit4))
                wink = .45f;
        }
        if (wink > 0 && (wink -= seconds) <= 0)
            face.clear(.3f), face.set("mouthSmile", .3f, .5f);
        act(seconds);

        const bool flying = flight.update(input, seconds, cameras.frame(16, 9).camera);
        film.update(waits ? 0 : seconds);
        // The cameras follow the sway of the standing character with a short lag and keep the eyes in focus.
        if (const auto* body = stage.player(her); body && !body->joints().empty()) {
            const auto& rig = *stage.rig(woman);
            const vec3 now = .5f * vec3(body->joints()[std::size_t(rig.bone("eye.L"))][3] + body->joints()[std::size_t(rig.bone("eye.R"))][3]);
            sway = glm::mix(sway, now - eyes, seconds > 0 ? 1 - std::exp(-seconds * 6) : 1);
        }
        head.move(eyes + sway - vec3(0, .07f, 0));
        const auto around = orbit.update(head, film.playing() || flying ? vec2(0) : input.look, seconds);
        cameras.offer(View::orbit, around, {.name = "around her"});
        if (film.playing())
            cameras.offer(View::film, shot(), {.priority = 1, .leave = 1.6f, .name = "film"});
        cameras.step(seconds);
        sounds.listen(flying ? flight.camera(1) : cameras.frame(16, 9).camera);
        sounds.update(seconds);
        if (reel) {
            std::vector<float> heard(std::size_t(std::lround(seconds * 48000)) * 2);
            reel->mix(heard);
        }
        if (const auto report = stage.update(seconds); !report)
            problem = report.message();
    }
    float wink = 0;
    bool waits = false;

    void draw(unsigned width, unsigned height) override {
        auto shot = cameras.frame(width, height);
        if (flight.active())
            shot.camera = flight.camera(float(width) / float(height)), shot.blur = {};
        gpu::Lighting sun;
        const float a = sunTurn;
        sun.direction = {std::cos(rise) * std::cos(a), std::sin(rise), std::cos(rise) * std::sin(a)};
        sun.radiance = vec3(8.8f, 4.95f, 2.35f);
        sun.ambient = vec3(0);
        gpu::Effects fx;
        fx.indirect = 0, fx.samples = 1;
        fx.continuousLighting = fx.filterNormals = fx.guardHistory = true;
        fx.finish = {.filmic = true, .contrast = 1.12f, .saturation = 1.05f, .bloom = .06f};
        fx.finish.bloomFilter = gpu::BloomFilter::pyramid;
        const bool high = host::preset == host::Preset::high, low = host::preset == host::Preset::low;
        fx.reflections = 1;
        fx.screenReflections = {.maxRoughness = .35f, .maxDistance = 8, .maxThickness = .25f, .quality = high ? gpu::ReflectionQuality::medium : gpu::ReflectionQuality::low};
        fx.fog.albedo = {.97f, .95f, .95f}, fx.fog.anisotropy = .6f;
        fx.fog.layerExtinction = .0022f, fx.fog.layerFalloff = 9, fx.fog.distance = 600;
        fx.ambientOcclusion = {.enabled = !low, .radius = .35f, .strength = .9f, .quality = high ? gpu::OcclusionQuality::high : gpu::OcclusionQuality::medium};
        fx.contactShadows.enabled = !low, fx.rayShadows.enabled = high;
        fx.scatterBlur = !low;
        fx.finish.blur(shot.blur);
        std::array<render::lights::Light, shore::lanterns.size() + 1> lamps{};
        for (std::size_t i = 0; i < shore::lanterns.size(); ++i)
            lamps[i] = {.position = shore::lanterns[i], .range = 6, .intensity = vec3(5.2f, 2.5f, .85f), .radius = .04f, .layers = 1};
        // The sun is behind the character. A large soft key light moves along in front and lights only the
        // character.
        lamps.back() = {.position = vec3(-1.05f, 2.1f, place + 1.35f), .range = 6, .intensity = vec3(7, 5.3f, 3.9f), .radius = .35f, .layers = 2};
        pipeline->setLights(lamps);
        write(width, height);
        pipeline->resize(width, height);
        (void)stage.sync(*pipeline);
        pipeline->setHud(hud);
        const render::ViewInput view{.camera = shot.camera, .width = width, .height = height, .time = time, .sampling = render::Sampling::temporal, .shot = shot.number};
        observed.draw(*pipeline, view, sun, fx, stage.policy(), low ? 2 : 4);
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<FirstWords>(config, content);
}
