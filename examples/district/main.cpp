// District. One level that uses the features a game combines: city blocks that load and unload
// around the player, characters posed on the GPU, a change of clothes, a screen in the world
// that shows another camera, and a quality switch. The window, keyboard and web page are the
// starter's host. Everything about this level is in this file.
#include "host/game.hpp"
#include "host/state.hpp"
#include "host/world.hpp"

#include <engine/assets/stream.hpp>
#include <engine/device/transcode.hpp>
#include <engine/text/hud.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <thread>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#else
#include <windows.h>
// After windows.h, which psapi.h needs.
#include <psapi.h>
#endif

using namespace engine;
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;

namespace {
constexpr int side = 8;        // Lots along each edge of the district.
constexpr float lot = 12;      // Metres. blocks.mjs builds each block on a lot of this size.
constexpr int packs = DISTRICT_BLOCKS; // Block files made by the build.
constexpr float loadWithin = 34, dropBeyond = 42; // Metres from the player to the middle of a block.
constexpr unsigned decodeFrames = 3; // What a scripted run gives each block, so every run shows the same frames.
// The scripted walk: a square of streets with rounded corners, once every `lap` frames.
constexpr unsigned straight = 180, corner = 45, lap = 4 * (straight + corner);
constexpr float turning = glm::half_pi<float>() / (float(corner) / 60); // Radians a second.
constexpr float speed = 24 * 60 / (float(straight) + 4 * float(corner) / glm::pi<float>()); // Metres a second.
constexpr float radius = speed / turning;
constexpr unsigned crowdSize = 120, crowdStep = 6, churn = 30; // The crowd arrives a few robots a frame.
constexpr unsigned feedWidth = 480, feedHeight = 270;
// What each host::Preset draws: low, medium, high. The camera feed and the page pool are the same.
// The main view has the share of the window's size named first. Detail and history are explained in
// docs/lighting-motion.md. Only the chosen level's view and history are in memory.
struct Level {
    const char* name;
    unsigned numerator, denominator, indirectGrid;
    float bloom;
    gpu::TemporalScale detail = gpu::TemporalScale::off;
    gpu::TemporalHistory history = gpu::TemporalHistory::automatic;
};
constexpr Level levels[]{{"low", 2, 3, 2, 0},
                         {"medium", 1, 1, 2, 0, gpu::TemporalScale::native, gpu::TemporalHistory::output},
                         {"high", 1, 1, 4, .06f, gpu::TemporalScale::native, gpu::TemporalHistory::automatic}};

// DISTRICT=cpu,burst in the environment, or ?district=cpu,burst in the browser.
//   cpu      Pose the characters on the CPU, to compare with the GPU.
//   burst    Load every block that is wanted in one frame, to compare with one at a time.
//   main     At frame `compare` draw only the main view.
//   monitor  At frame `compare` draw only the monitor.
//   lamp     Fit an amber lamp under the screen. Add bounce to light the walk beneath it.
//   manual   Fixed exposure instead of automatic, for pixel comparisons between runs.
//   dusk     A low orange sun and a darker sky.
//   fog      Volumetric fog that thickens near the ground, lit by the sun through its shadows.
//   wet      Wet streets (roughness 0.25) that reflect the robots and blocks. See docs/reflections.md.
//   probes   Bounce light and sky from a field of probes around the camera. Not with bounce.
//   traced   probes, and soft contact shadows in their light. See docs/ambient-occlusion.md.
//            The web build draws probes alone unless it is configured with -DDISTRICT_TRACED=ON.
//   shade    Soft shade under the robots, also where a building keeps the sun out. See docs/body-shade.md.
#ifdef DISTRICT_TRACED
constexpr bool tracedStaged = true;
#else
constexpr bool tracedStaged = false;
#endif
std::string options() {
#ifdef __EMSCRIPTEN__
    return emscripten_run_script_string("new URLSearchParams(location.search).get('district') || ''");
#else
    char* value = nullptr;
    std::size_t length = 0;
    _dupenv_s(&value, &length, "DISTRICT");
    const std::string out = value ? value : "";
    std::free(value);
    return out;
#endif
}
constexpr unsigned compare = 500;
constexpr vec4 skyColour{.3f, .45f, .7f, 1};
constexpr float cloudEvery = 15, cloudFrom = 10, cloudFor = 2; // Seconds. Frames 600 to 719 of a scripted run.

struct Pose {
    vec3 at;
    float heading;
};
vec3 facing(float heading) {
    return {std::sin(heading), 0, std::cos(heading)};
}
// Where the scripted walk is after `frames` frames of 1/60 s. Walkers in the street follow it too.
Pose track(float frames) {
    Pose pose{{3 * lot + radius, 0, 5 * lot}, glm::half_pi<float>()};
    frames = std::fmod(frames, float(lap));
    for (int leg = 0; leg < 4; ++leg) {
        const float along = std::min(frames, float(straight));
        pose.at += facing(pose.heading) * (along * speed / 60);
        if ((frames -= along) <= 0)
            break;
        const float turn = std::min(frames, float(corner)) * turning / 60;
        const vec3 centre = pose.at + facing(pose.heading + glm::half_pi<float>()) * radius;
        pose.heading += turn;
        pose.at = centre - facing(pose.heading + glm::half_pi<float>()) * radius;
        if ((frames -= float(corner)) <= 0)
            break;
    }
    return pose;
}

render::Geometry quad(vec3 a, vec3 b, vec3 c, vec3 d) {
    const vec3 normal = glm::normalize(glm::cross(b - a, d - a));
    const vec4 tangent(glm::normalize(b - a), 1);
    render::Geometry out;
    out.vertices = {{a, normal, {0, 1}, tangent, vec4(1)},
                    {b, normal, {1, 1}, tangent, vec4(1)},
                    {c, normal, {1, 0}, tangent, vec4(1)},
                    {d, normal, {0, 0}, tangent, vec4(1)}};
    out.indices = {0, 1, 2, 0, 2, 3};
    return out;
}
render::Scene makeStreets(bool wet) {
    render::MeshBuilder builder;
    const float low = -2 * lot, high = (side + 2) * lot;
    builder.mesh(quad({low, 0, high}, {high, 0, high}, {high, 0, low}, {low, 0, low}),
                 builder.material({.name = "Asphalt", .base = {.17f, .18f, .2f, 1}, .roughness = wet ? .25f : .85f}));
    return builder.finish();
}
// A screen over the street on two posts. It faces the walk as it comes up the first street.
constexpr vec3 screenCentre{5 * lot + 3.5f, 4.4f, 5 * lot};
constexpr gpu::IndirectSurface lamp{screenCentre + vec3(0, -1.58f, 0), {.4f, 0, 0}, {0, 0, 2.25f},
                                    {}, {24, 12, 4}};
render::Scene makeScreen(bool lit) {
    render::MeshBuilder builder;
    const float x = screenCentre.x, y = screenCentre.y, z = screenCentre.z, w = 2.4f, h = 1.35f;
    // White, unlit and opaque, so the feed shows as it was drawn. See docs/display.md.
    builder.mesh(quad({x, y - h, z - w}, {x, y - h, z + w}, {x, y + h, z + w}, {x, y + h, z - w}),
                 builder.material({.name = "Screen", .unlit = true}));
    const auto steel = builder.material({.name = "Steel", .base = {.3f, .32f, .35f, 1}, .roughness = .5f, .metallic = 1});
    render::Geometry frame;
    const auto post = [&](vec3 low, vec3 high) {
        const vec3 p[8] = {{low.x, low.y, low.z},   {high.x, low.y, low.z},  {high.x, high.y, low.z}, {low.x, high.y, low.z},
                           {low.x, low.y, high.z},  {high.x, low.y, high.z}, {high.x, high.y, high.z}, {low.x, high.y, high.z}};
        for (const auto& f : {std::array{1, 0, 3, 2}, std::array{4, 5, 6, 7}, std::array{0, 4, 7, 3},
                              std::array{5, 1, 2, 6}, std::array{3, 7, 6, 2}}) {
            const auto face = quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]]);
            const auto first = std::uint32_t(frame.vertices.size());
            frame.vertices.insert(frame.vertices.end(), face.vertices.begin(), face.vertices.end());
            for (const auto i : face.indices)
                frame.indices.push_back(first + i);
        }
    };
    post({x + .05f, 0, z - w - .3f}, {x + .3f, y + h + .2f, z - w});
    post({x + .05f, 0, z + w}, {x + .3f, y + h + .2f, z + w + .3f});
    post({x + .02f, y - h - .2f, z - w}, {x + .3f, y - h, z + w});
    builder.mesh(std::move(frame), steel);
    if (lit) {
        const auto [p, u, v, albedo, radiance] = lamp;
        builder.mesh(quad(p - u - v, p + u - v, p + u + v, p - u + v),
                     builder.material({.name = "Downlight", .base = vec4(albedo, 1), .emissive = radiance}));
    }
    return builder.finish();
}

// Three cloth patterns, 256 pixels square with every smaller level.
render::Texture makeCloth(unsigned pattern) {
    constexpr std::uint32_t size = 256;
    constexpr std::array<std::array<vec3, 2>, 3> colours{{{vec3(.95f, .95f, .9f), vec3(.1f, .25f, .7f)},
                                                          {vec3(1, .85f, .2f), vec3(.15f, .15f, .15f)},
                                                          {vec3(.9f, .2f, .25f), vec3(1, 1, 1)}}};
    render::Texture out{"Cloth", size, size, 0, render::Format::srgb8, {}};
    for (std::uint32_t level = size; level; level /= 2, ++out.levels)
        for (std::uint32_t y = 0; y < level; ++y)
            for (std::uint32_t x = 0; x < level; ++x) {
                const float u = (float(x) + .5f) / float(level), v = (float(y) + .5f) / float(level);
                float mix = 0;
                if (pattern == 0) // Stripes.
                    mix = std::fmod(u * 4 + v * 4, 1.f) < .5f ? 1.f : 0.f;
                else if (pattern == 1) // Checks.
                    mix = (int(u * 4) + int(v * 4)) % 2 ? 1.f : 0.f;
                else // Dots.
                    mix = glm::length(glm::fract(vec2(u, v) * 4.f) - .5f) < .3f ? 1.f : 0.f;
                // The smaller levels fade to the average, as filtering the large one would.
                mix = glm::mix(pattern == 2 ? .28f : .5f, mix, std::min(1.f, float(level) / 32));
                const vec3 colour = glm::mix(colours[pattern][0], colours[pattern][1], mix);
                for (const float channel : {colour.x, colour.y, colour.z})
                    out.bytes.push_back(std::uint8_t(std::lround(channel * 255)));
                out.bytes.push_back(255);
            }
    return out;
}
float mebibytes(std::uint64_t bytes) {
    return float(double(bytes) / (1 << 20));
}
// Memory use of the program: committed bytes on Windows, the WebAssembly heap in the browser.
std::uint64_t processBytes() {
#ifdef __EMSCRIPTEN__
    return emscripten_get_heap_size();
#else
    PROCESS_MEMORY_COUNTERS_EX counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters);
    return counters.PrivateUsage;
#endif
}
} // namespace

class District final : public host::Game {
    using Clock = std::chrono::steady_clock;
    struct Block {
        enum State { away, loading, shown, failed } state = away;
        stage::Model model;
        stage::Object object;
    };

    std::filesystem::path content;
    const std::string asked = options();
    const bool onCpu = asked.contains("cpu"), burst = asked.contains("burst");
    const bool onlyMain = asked.contains("main"), onlyMonitor = asked.contains("monitor");
    const bool bounce = asked.contains("bounce"), lit = bounce || asked.contains("lamp");
    const bool pinned = asked.contains("manual");
    const bool dusk = asked.contains("dusk"), fogged = asked.contains("fog"), wet = asked.contains("wet"),
               shaded = asked.contains("shade"), traced = tracedStaged && !bounce && asked.contains("traced"),
               probes = !bounce && (asked.contains("probes") || asked.contains("traced"));
    float frameSeconds = 1.f / 60;
    stage::Stage stage{{}, onCpu ? stage::Skin::cpu : stage::Skin::gpu};
    assets::Stream<render::Scene> loads;
    host::Preset shown = host::preset; // The level in use. Enter and the quality box change it.
    std::array<Block, side * side> blocks;
    int pending = -1;       // The block being decoded.
    unsigned due = 0;       // The frame a scripted run shows it.
    std::string trouble;    // A block that could not be loaded.

    stage::Model robot;
    mat4 fit{1};            // From the model's units to a robot 1.7 m tall, standing on the origin.
    stage::Object hero;
    std::vector<stage::Object> walkers, crowd;
    unsigned arriving = 0;  // Copies of the crowd still to come.
    bool gathered = false;
    unsigned crowdSeed = 0;
    int cloth = -1;         // Pattern the robots wear, or none.

    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    host::FreeFlight flight;
    materials::Environment sky = host::makeSky();
    std::unique_ptr<gpu::Pipeline> pipeline;
    unsigned screen = 0;    // The scene material that shows the feed.
    std::array<gpu::RenderTarget, 2> targets{}; // The feed and the main view.
    glm::uvec2 window{0};
    bool cut = true;
    gpu::SceneStorage storage; // What the renderer last reported for the scene.

    vec3 position = track(0).at;
    float heading = track(0).heading, time = 0;
    bool moving = false;

    // A scripted run plays the same frames every time and reports what it measured.
    bool scripted = false, played = false;
    unsigned tick = 0;
    std::string events, earlier;
    Clock::time_point began{};
    double steadyWork = 0, steadyGap = 0, worstWork = 0, worstGap = 0, worstStart = 0;
    unsigned steadyFrames = 0, worstStartFrame = 0;
    double lastWork = 0, syncWork = 0; // Milliseconds this program spent on the last frame, and of them in sync.

    void note(const std::string& what) { events += (events.empty() ? "" : ", ") + what; }
    static std::string megabytes(std::uint64_t bytes) {
        char text[32];
        std::snprintf(text, sizeof text, "%.1f MiB", mebibytes(bytes));
        return text;
    }
    mat4 placed(vec3 at, float turn) const {
        return glm::rotate(glm::translate(mat4(1), at), turn, vec3(0, 1, 0)) * fit;
    }
    render::Perspective camera(float aspect) const {
        const vec3 eye = position - facing(heading) * 5.5f + vec3(0, 2.9f, 0), target = position + vec3(0, 1.9f, 0);
        return {eye, glm::normalize(target - eye), .8f, aspect, .1f, 220};
    }
    // The camera of the screen looks down the street where the crowd gathers.
    static render::Perspective watcher() {
        const vec3 eye{5 * lot + 5, 7.5f, 5 * lot}, target{5 * lot + 18, .8f, 5 * lot};
        return {eye, glm::normalize(target - eye), .9f, float(feedWidth) / float(feedHeight), .1f, 220};
    }
    const Level& level() const { return levels[unsigned(shown)]; }
    // Both views take the level's history. A level the device cannot hold leaves the old one in use.
    void select(host::Preset next) {
        const auto old = std::exchange(shown, next);
        const auto use = [&] {
            pipeline->selectViews({level().detail, level().history, wet});
            pipeline->selectRaster(pipeline->rasterProfile(), 3, 90, 1024, 0,
                                   shown == host::Preset::high ? render::shadows::SUN_POOL_MIB : 0);
            if (window.x)
                resize(window.x, window.y);
        };
        try {
            use();
        } catch (const std::exception& error) {
            trouble = error.what();
            host::preset = shown = old;
            use();
            return;
        }
        host::preset = shown;
        cut = true;
        note(std::string("quality to ") + level().name);
    }
    static vec3 centre(int index) { return {(float(index % side) + .5f) * lot, 0, (float(index / side) + .5f) * lot}; }
    static std::string name(int index) { return std::to_string(index % side) + "," + std::to_string(index / side); }

    // Streaming. One block is decoded at a time, away from the frame where a worker thread
    // exists, and joins the scene in a frame of its own. That keeps each frame's upload small.
    void request(int index) {
        const int file = (index % side * 7 + index / side * 3) % packs;
        const auto support = pipeline->compressionSupport();
        (void)loads.submit(assets::Source::file(content / "blocks" / ("block-" + std::to_string(file) + ".pack")),
                           [decode = assets::sceneDecoder(), support](const assets::Source& source) {
                               auto scene = decode(source);
                               gpu::prepareSceneTextures(scene, support);
                               return scene;
                           });
        blocks[index].state = Block::loading;
        pending = index;
        due = tick + decodeFrames;
    }
    bool admit(bool block) {
        auto status = loads.poll(); // Without a worker thread this is where the decoding happens.
        if (scripted && !burst && tick < due)
            return false; // A scripted run shows each block in the same frame every time.
        while (block && status == assets::LoadStatus::loading) {
            std::this_thread::yield();
            status = loads.poll();
        }
        if (status == assets::LoadStatus::loading)
            return false;
        auto& target = blocks[pending];
        auto scene = loads.take();
        try {
            if (!scene)
                throw std::runtime_error(loads.error());
            const auto bytes = scene->vertices.size() * sizeof(render::Vertex) + scene->indices.size() * 4 +
                               (scene->textures.empty() ? 0 : scene->textures[0].bytes.size());
            target.model = stage.load(std::move(*scene), "Block " + name(pending));
            target.object = stage.spawn(target.model, glm::translate(mat4(1), centre(pending) - vec3(lot / 2, 0, lot / 2)));
            target.state = Block::shown;
            note("loaded block " + name(pending) + " (" + megabytes(bytes) + ")");
        } catch (const std::exception& error) {
            // The level continues without this block and reports the error.
            if (target.model != stage::Model{})
                (void)stage.unload(target.model);
            target = {Block::failed};
            trouble = "Block " + name(pending) + " is missing. " + error.what();
            note("block " + name(pending) + " failed");
            std::cout << "district " << trouble << std::endl;
        }
        pending = -1;
        return true;
    }
    void stream() {
        for (int i = 0; i < side * side; ++i)
            if (blocks[i].state == Block::shown && glm::distance(centre(i), position) > dropBeyond) {
                (void)stage.unload(blocks[i].model); // Its copies go with it.
                blocks[i] = {};
                note("dropped block " + name(i));
            }
        if (burst && tick < 20)
            return; // Let everything wanted arrive together in frame 20.
        for (;;) {
            if (pending >= 0 && !admit(burst || (scripted && tick >= due)))
                return;
            int next = -1;
            for (int i = 0; i < side * side; ++i)
                if (blocks[i].state == Block::away && glm::distance(centre(i), position) < loadWithin &&
                    (next < 0 || glm::distance(centre(i), position) < glm::distance(centre(next), position)))
                    next = i;
            if (next < 0)
                return;
            request(next);
            if (!burst)
                return; // One block a frame.
        }
    }

    stage::Object addRobot(vec3 at, float turn, vec3 tint, double phase) {
        const auto copy = stage.spawn(robot, placed(at, turn));
        (void)stage.tint(copy, tint);
        (void)stage.play(copy, "Walk");
        if (auto* player = stage.player(copy))
            (void)player->seek(phase);
        return copy;
    }
    // The crowd stands in rows on the street past the screen and marches on the spot.
    stage::Object addToCrowd(unsigned place) {
        const unsigned seed = crowdSeed++ * 2654435761u;
        const vec3 at{5 * lot + 6 + float(place / 5) * .9f, 0, 5 * lot - 1.8f + float(place % 5) * .9f};
        const vec3 tint = glm::mix(vec3(.55f), vec3(1), vec3(float(seed >> 8 & 255), float(seed >> 16 & 255), float(seed >> 24)) / 255.f);
        return addRobot(at, -glm::half_pi<float>(), tint, double(seed % 1000) / 1000);
    }
    void wear(int pattern) {
        cloth = pattern;
        if (!stage.retexture(robot, "Shell", makeCloth(unsigned(pattern))))
            throw std::runtime_error("The robot has no material called Shell");
        note("changed clothes");
    }
    void resize(unsigned width, unsigned height) {
        window = {width, height};
        // The sky colour as the last field lets Windows clear each view the fast way.
        const auto scaled = [&](unsigned n) { return std::max(n * level().numerator / level().denominator, 16u); };
        const std::array wanted{gpu::RenderTarget{feedWidth, feedHeight, screen, skyColour},
                                gpu::RenderTarget{scaled(width), scaled(height), UINT32_MAX, skyColour}};
        if (wanted == targets)
            return;
        pipeline->resize(width, height);
        pipeline->setTargets(wanted);
        targets = wanted;
        cut = true;
        note("made the views for " + std::to_string(width) + "x" + std::to_string(height));
    }
    void report() {
        const auto stats = stage.stats();
        std::uint64_t views = 0;
        for (unsigned i = 0; i < targets.size(); ++i)
            views += pipeline->targetStorage(i);
        std::printf("district lap=%u models=%u objects=%u vertices=%.2f indices=%.2f textures=%.2f scene=%.2f "
                    "reserved=%.2f retiring=%.2f skinning=%.2f views=%.2f moves=%u process=%.1f\n",
                    tick / lap, stats.models, stats.objects, mebibytes(stats.vertexBytes), mebibytes(stats.indexBytes),
                    mebibytes(stats.textureBytes), mebibytes(stats.sceneBytes), mebibytes(storage.reserved),
                    mebibytes(storage.retiring), mebibytes(storage.skinning), mebibytes(views), stats.moves,
                    mebibytes(processBytes()));
        std::fflush(stdout);
    }

  public:
    District(const gpu::Config& config, const std::filesystem::path& content)
        : content(content), font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))) {
        // Reserve room for the blocks before the robots are added, so that a later block never has to move
        // the vertices of the crowd.
        stage.reserve(1 << 20, 256);
        (void)stage.spawn(stage.load(makeStreets(wet), "Streets"));
        const auto billboard = stage.load(makeScreen(lit), "Screen");
        (void)stage.spawn(billboard);
        screen = unsigned(stage.material(billboard, "Screen") - stage.scene().materials.data());

        robot = stage.load(host::readFile(content / "robot.rig"), "Robot");
        vec3 low, high;
        if (!stage.bounds(robot, stage.clip(robot, "Idle"), 0, low, high))
            throw std::runtime_error("robot.rig has no clip called Idle");
        const float scale = 1.7f / (high.y - low.y);
        fit = glm::scale(mat4(1), vec3(scale)) * glm::translate(mat4(1), -vec3((low.x + high.x) / 2, low.y, (low.z + high.z) / 2));
        if (shaded)
            (void)stage.fitBodyShade(robot, 6);
        hero = addRobot(position, heading, vec3(1), 0);
        for (unsigned i = 0; i < 6; ++i)
            walkers.push_back(addRobot(position, heading, glm::mix(vec3(.5f, .8f, 1), vec3(1, .7f, .5f), float(i) / 5), i * .13));

        // Without stage.skinning() here the pipeline would refuse a stage that poses on the GPU.
        // The output pass adapts the exposure of the street and the screen's camera separately.
        // The street's sun comes from its pages. Only the bounce light reads the single sun map.
        gpu::Quality quality{.shadowResolution = bounce ? 2048u : 512u, .photometric = true, .environment = &sky, .outputPass = true};
#ifdef ENGINE_STUDIO_BENCHMARK
        quality.benchmark = true;
#endif
        quality.skinning = stage.skinning();
        quality.bloomPyramid = true; // Bloom that keeps small moving lights steady (docs/finish.md#bloom-pyramid).
        // Sun shadows over the streets in three cascades fitted to each view, out to 90 m. The
        // feed and the main view fit their own: six pages keep both sets, so a still camera
        // redraws only the cascades a walking robot can reach.
        quality.shadowPages = 6;
        quality.sunCascades = 3;
        quality.sunDistance = 90;
        quality.sunPoolMiB = shown == host::Preset::high ? render::shadows::SUN_POOL_MIB : 0;
        quality.pageSize = 1024;
        quality.indirectSurfaces = bounce;
        quality.diffuseGrid = probes;
        quality.ambientOcclusion = traced;
        quality.fogTile = fogged ? 8 : 0; // Froxels of 8x8 pixels. See docs/fog.md.
        for (const auto& entry : levels) // Prepare the programs of every level. select() keeps one level's images.
            if (quality.temporalScale == gpu::TemporalScale::off)
                quality.temporalScale = entry.detail;
        quality.screenReflections = wet;
        // The asphalt covers the whole grid. Pavements and roofs are above this plane.
        const gpu::ReflectionPlane asphalt[]{{.center = {48, 0, 48},
                                              .normal = {0, 1, 0},
                                              .tangent = {1, 0, 0},
                                              .halfExtent = {72, 72},
                                              .maxRoughness = .3f}};
        if (wet)
            quality.reflectionPlanes = asphalt;
        pipeline = std::make_unique<gpu::Pipeline>(stage.scene(), config, quality);
        pipeline->selectViews({level().detail, level().history, wet});
        if (bounce)
            pipeline->setIndirectSurfaces(std::span(&lamp, 1));
        stage.setTextureSupport(pipeline->compressionSupport());
        std::cout << "district posing=" << (onCpu ? "cpu" : "gpu") << " loading="
                  << (loads.threaded() ? "worker" : "steps") << (burst ? " burst" : "") << std::endl;
        if (!loads.fallback().empty())
            std::cout << "district " << loads.fallback() << std::endl;
        note("start");
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    // What drew the bounce light, for window.game.snapshot().
    void state(host::StateWriter& out) const override {
        const bool field = pipeline->diffuseLight() == gpu::DiffuseTechnique::probes;
        out.flag("probes", field);
        out.flag("tracedContact", pipeline->occlusionTraced());
        out.integer("diffuseBytes", field ? std::int64_t(pipeline->diffuseBytes()) : 0);
    }
    // The quality the web page offers. Nothing restarts: the programs of every level are ready.
    void choose() override { select(host::preset); }

    // The same walk every time: around the block, with the crowd, the clothes and the quality
    // changing on the way. check.mjs plays it on both players.
    host::Input script(unsigned frame) override {
        const auto bit = [](host::Key key) { return 1u << unsigned(key); };
        const unsigned at = frame % lap;
        host::Input input;
        input.held = bit(host::Key::w) | (at % (straight + corner) >= straight ? bit(host::Key::a) : 0);
        if (at == 30 || at == 560)
            input.edges |= bit(host::Key::digit1); // The crowd arrives, and later leaves.
        if (at == 90 || at == 300 || at == 700)
            input.edges |= bit(host::Key::space); // Other clothes.
        if (at == 120)
            input.edges |= bit(host::Key::digit2); // Some of the crowd leave and others come.
        if (at == 202 || at == 412 || at == 440)
            input.edges |= bit(host::Key::enter); // Medium, low and high again, in the middle of a turn.
        scripted = true;
        tick = frame;
        return input;
    }

    void update(const host::Input& input, float seconds) override {
        frameSeconds = seconds;
        const auto now = Clock::now();
        if (played) {
            // The last frame is over. Say so if it took more than two frames of a 60 Hz display.
            const double gap = std::chrono::duration<double, std::milli>(now - began).count();
            const unsigned last = tick - (scripted ? 1 : 0);
            if (scripted && gap > 33)
                std::cout << "district slow frame=" << last << " ms=" << gap << " work=" << lastWork << " why=" << earlier
                          << std::endl;
            if (scripted && last >= 140 && last < 550) {
                steadyGap += gap;
                worstGap = std::max(worstGap, gap);
            }
            // After the renderer's first frames the city fills in, before the crowd comes.
            if (scripted && last >= 6 && last < 30 && gap > worstStart)
                worstStart = gap, worstStartFrame = last;
            if (scripted && last == 29)
                std::cout << "district start worst=" << worstStart << " frame=" << worstStartFrame << std::endl;
        }
        began = now;
        played = true;
        if (tick > 0 && tick < 6)
            note("start"); // A browser prepares the renderer's programs while the first frames are drawn.
        if (scripted)
            seconds = 1.f / 60;
        else
            ++tick;
        time += seconds;

        if (input.pressed(host::Key::enter)) // High, medium, low and back to high.
            select(host::Preset((unsigned(shown) + 2) % 3));
        if (input.pressed(host::Key::space))
            wear((cloth + 1) % 3);
        if (input.pressed(host::Key::digit1)) {
            gathered = !gathered;
            arriving = gathered ? crowdSize - unsigned(crowd.size()) : 0;
            if (!gathered) {
                for (const auto copy : crowd)
                    (void)stage.remove(copy);
                note(std::to_string(crowd.size()) + " of the crowd left");
                crowd.clear();
            }
        }
        if (input.pressed(host::Key::digit2) && crowd.size() >= churn) {
            // The last rows walk off. Others take their places over the next frames.
            for (unsigned i = 0; i < churn; ++i) {
                (void)stage.remove(crowd.back());
                crowd.pop_back();
            }
            arriving += churn;
            note(std::to_string(churn) + " of the crowd changed");
        }
        if (arriving) {
            const unsigned step = std::min(arriving, crowdStep);
            for (unsigned i = 0; i < step; ++i)
                crowd.push_back(addToCrowd(unsigned(crowd.size())));
            arriving -= step;
            note(std::to_string(step) + " joined the crowd");
        }

        // W and S walk, A and D turn. Backtick flies the camera and returns.
        const bool flying = flight.update(input, seconds, camera(1));
        const vec2 move = flying ? vec2(0) : input.move();
        heading -= move.x * turning * seconds;
        position += facing(heading) * (move.y * speed * seconds);
        position = glm::clamp(position, vec3(0), vec3(side * lot, 0, side * lot));
        if (std::exchange(moving, move.y != 0) != moving)
            (void)stage.play(hero, moving ? "Walk" : "Idle");
        (void)stage.move(hero, placed(position, heading));
        for (std::size_t i = 0; i < walkers.size(); ++i) {
            // The others walk the same streets, spread around the lap, on the pavement side.
            const auto pose = track(time * 60 + float(i + 1) * float(lap) / 7);
            (void)stage.move(walkers[i], placed(pose.at - facing(pose.heading + glm::half_pi<float>()) * 1.6f, pose.heading));
        }
        stream();
        stage.update(seconds);
    }

    void draw(unsigned width, unsigned height) override {
        (void)fonts.beginFrame();
        resize(width, height);
        const auto& level = this->level();
        const bool comparing = scripted && tick == compare;
        const bool main = !(comparing && onlyMonitor), feed = !(comparing && onlyMain);

        hud.clear();
        // Below the quality box that the web page keeps in this corner.
        const vec4 inset{float(width) - 16 - feedWidth * .6f, 48, feedWidth * .6f, feedHeight * .6f};
        if (main)
            hud.target(1, vec4(0, 0, width, height));
        if (feed)
            hud.target(0, inset);
        const float unit = std::min({float(height) / 720, float(width) / 400, 10.f});
        const auto write = [&](const std::string& words, vec2 at, float size, vec4 colour = vec4(1)) {
            const text::Style style{.size = size * unit, .width = float(width) - 2 * at.x * unit};
            if (style.size < 4 || style.width <= 0)
                return;
            text::draw(hud, fonts, font, words, (at + vec2(0, 2)) * unit, style, {0, 0, 0, .5f});
            text::draw(hud, fonts, font, words, at * unit, style, colour);
        };
        const auto stats = stage.stats();
        write("District", {32, 22}, 40);
        write(std::to_string(stats.models - 3) + " blocks, " + megabytes(stats.vertexBytes + stats.indexBytes + stats.textureBytes) +
                  " loaded.  " + std::to_string(1 + walkers.size() + crowd.size()) + " robots posed on the " +
                  (onCpu ? "CPU" : "GPU") + ".  Quality " + level.name,
              {34, 78}, 20);
        write("W S walk   A D turn   Space clothes   1 crowd   2 change the crowd   Enter quality   ` fly", {34, 680}, 18);
        if (!trouble.empty())
            write(trouble, {34, 640}, 18, {1, .82f, .3f, 1});

        // A cloud covers the sun for two seconds in every fifteen: sky, sun and fill turn 4 EV
        // darker and back. Automatic exposure opens up in the gloom and closes again after it.
        const float phase = std::fmod(time, cloudEvery);
        const float cover = phase >= cloudFrom && phase < cloudFrom + cloudFor ? 1.f / 16 : 1.f;
        gpu::Lighting light;
        light.clear = vec4(vec3(dusk ? vec4(.16f, .13f, .2f, 1) : skyColour) * cover, 1);
        light.direction = glm::normalize(dusk ? vec3(-.9f, .2f, .35f) : vec3(.5f, 1, .45f));
        light.radiance = (dusk ? vec3(2.6f, 1.3f, .55f) : vec3(3.4f, 3.1f, 2.7f)) * cover;
        gpu::Effects effects;
        if (fogged) { // Haze over the town and a thicker layer in the streets.
            effects.fog.extinction = .006f;
            effects.fog.layerExtinction = .03f;
            effects.fog.layerHeight = 0;
            effects.fog.layerFalloff = 6;
            effects.fog.distance = 96;
        }
        effects.center = position;
        effects.extent = 40;
        effects.bias = .01f;
        // The sun's width in the pages is penumbra over the side of the one sun map. Keep the width
        // that a 2048 map gives when the map is smaller.
        effects.penumbra *= float(pipeline->rasterProfile().shadowResolution) / 2048.f;
        effects.indirect = effects.bounceRadius = effects.reflections = 0;
        if (bounce) {
            effects.indirect = 1;
            effects.bounceRadius = 9;
            effects.indirectGrid = level.indirectGrid;
        }
        if (probes) {
            effects.indirect = 1;
            effects.diffuseLight = gpu::DiffuseLight::probes;
        }
        if (traced)
            effects.ambientOcclusion = {.enabled = true, .quality = gpu::OcclusionQuality::traced};
        if (wet)
            effects.reflections = 1; // The defaults of Effects::screenReflections.
        effects.samples = 1;
        effects.environmentScale = .6f * cover;
        effects.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.1f, .bloom = level.bloom};
        effects.finish.bloomFilter = gpu::BloomFilter::pyramid;
        // Automatic exposure: the street in the shade of the buildings and in the sun. Lighting::exposure
        // stays the fixed exposure that `manual` pins. Each view adapts on its own. The street meters at
        // EV100 0.43 at frame 540 and was lit for Lighting::exposure 1 (EV100 -0.26), so +0.7 EV keeps
        // the brightness it was lit for (docs/exposure.md, high-key scenes).
        if (!pinned)
            effects.exposure = {.mode = gpu::ExposureMode::automatic, .compensation = .7f, .seconds = frameSeconds};
        const float aspect = float(width) / float(height);
        const render::ViewInput watch{.camera = watcher(), .width = feedWidth, .height = feedHeight, .time = time,
                                      .sampling = render::Sampling::temporal};
        const render::ViewInput view{.camera = flight.active() ? flight.camera(aspect) : camera(aspect),
                                     .width = targets[1].width, .height = targets[1].height, .time = time,
                                     .sampling = render::Sampling::temporal, .cut = std::exchange(cut, false)};
        // Send what was loaded, dropped, spawned or repainted since the last frame.
        const auto syncStart = Clock::now();
        const auto sent = stage.sync(*pipeline);
        syncWork = std::chrono::duration<double, std::milli>(Clock::now() - syncStart).count();
        if (syncWork > 8)
            note("sync took " + std::to_string(int(syncWork)) + " ms");
        if (sent) {
            storage = *sent;
            if (sent->grew)
                note("storage grew to " + megabytes(sent->reserved + sent->skinning));
            if (sent->uploaded > (4u << 20))
                note("sent " + megabytes(sent->uploaded));
        }
        if (shaded)
            pipeline->setBodyShade(stage.bodyShade(view.camera.eye));
        // The feed first, so the main view shows this frame's picture on the screen. Both views
        // use one pose of every character.
        const auto reportReflections = [&](const char* target) {
            if (scripted && wet && view.cut) {
                const auto state = pipeline->reflectionState();
                std::printf("district reflections frame=%u view=%s target=%u technique=%s probe=%u plane=%d\n", tick, target,
                            state.target, gpu::reflectionName(state.technique), unsigned(state.probe),
                            state.plane == UINT32_MAX ? -1 : int(state.plane));
            }
        };
        if (feed) {
            pipeline->renderTo(0, watch, light, effects, stage.policy());
            reportReflections("feed");
        }
        if (main) {
            pipeline->renderTo(1, view, light, effects, stage.policy());
            reportReflections(level.name);
        }
        pipeline->present(hud);

        const double work = lastWork = std::chrono::duration<double, std::milli>(Clock::now() - began).count();
        if (scripted && tick >= 140 && tick < 550) {
            steadyWork += work;
            worstWork = std::max(worstWork, work);
            ++steadyFrames;
        }
        if (scripted && tick == 550) {
            std::printf("district crowd copies=%zu posing=%s frames=%u work=%.2f worstWork=%.2f gap=%.2f worstGap=%.2f "
                        "vertices=%.2f skinning=%.2f\n",
                        crowd.size(), onCpu ? "cpu" : "gpu", steadyFrames, steadyWork / steadyFrames, worstWork,
                        steadyGap / steadyFrames, worstGap, mebibytes(stats.vertexBytes),
                        mebibytes(storage.skinning));
            std::fflush(stdout);
        }
        if (scripted && tick % lap == lap - 1)
            report();
        if (scripted && !events.empty())
            std::cout << "district frame=" << tick << " " << events << std::endl;
        if (scripted && tick % 30 == 0)
            if (const auto reading = pipeline->exposure(1))
                std::cout << "district exposure frame=" << tick << " ev100=" << reading->ev100
                          << " metered=" << reading->metered << std::endl;
        earlier = std::exchange(events, {});
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<District>(config, content);
}
