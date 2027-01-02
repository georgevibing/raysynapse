// SPDX-License-Identifier: MIT
// The dense comparison with other engines (reference/README.md): the stone town that reference/dense-scene.mjs
// wrote, drawn by the stock path at the starter's High level. Included by main.cpp.
#pragma once
#include <raysynapse/assets/pages.hpp>
#include <raysynapse/stage/stage.hpp>

#include <chrono>
#include <fstream>
#include <iomanip>
#include <thread>

namespace densecheck {
namespace fs = std::filesystem;
namespace gpu = raysynapse::gpu;
namespace materials = raysynapse::materials;
namespace render = raysynapse::render;
namespace stage = raysynapse::stage;
struct Town {
    struct Pose {
        glm::vec3 eye{}, look{};
    };
    unsigned wide = 0, high = 0, rate = 0;
    float fov = 0, nearest = 0, farthest = 0;
    glm::vec3 sun{}, sunlight{}, even{};
    std::vector<std::pair<std::string, std::vector<Pose>>> shots;
    materials::Environment light;
    std::vector<render::lights::Light> lamps; // Of a night, in place of the sun. All have shadows.
    stage::Stage stage;
    bool windy = false; // Some materials move in the wind. See sway.slang.

    static constexpr std::uint64_t IMAGES = 1ull << 30;
    // `pages` has the .pages file of every model that was imported with --stream. `images` takes Budget::textureBytes.
    Town(const fs::path& folder, const fs::path& pages, std::uint64_t images = IMAGES) : stage({.textureBytes = images}) {
        std::ifstream text(folder / "scene.txt");
        std::size_t count = 0, frames = 0;
        if (!(text >> wide >> high >> rate >> fov >> nearest >> farthest >> sun.x >> sun.y >> sun.z >> sunlight.x >> sunlight.y >> sunlight.z >>
              even.x >> even.y >> even.z >> count) || count > 64)
            throw std::runtime_error("No scene.txt from reference/dense-scene.mjs in " + folder.string());
        std::vector<stage::Model> models(count);
        std::vector<std::string> names(count);
        for (std::size_t i = 0; auto& model : models) {
            auto& name = names[i++];
            text >> name;
            std::ifstream file(folder / (name + ".pack"), std::ios::binary);
            const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
            const auto apart = pages / (name + ".pages");
#ifdef __EMSCRIPTEN__
            const bool streams = true; // One that needs none ignores it.
#else
            const bool streams = fs::exists(apart);
#endif
            model = stage.load(std::as_bytes(std::span(bytes)), name, streams ? raysynapse::assets::openPages(apart) : nullptr);
        }
        text >> count;
        for (std::size_t i = 0; i < count && text; ++i) {
            std::size_t which = 0;
            glm::vec3 at{};
            float yaw = 0, size = 1;
            text >> which >> at.x >> at.y >> at.z >> yaw >> size;
            (void)stage.spawn(models.at(which), glm::scale(glm::rotate(glm::translate(glm::mat4(1), at), yaw, glm::vec3(0, 1, 0)), glm::vec3(size)));
        }
        text >> count >> frames;
        shots.resize(std::min<std::size_t>(count, 16));
        for (auto& [name, list] : shots) {
            text >> name;
            list.resize(frames);
            for (auto& p : list)
                text >> p.eye.x >> p.eye.y >> p.eye.z >> p.look.x >> p.look.y >> p.look.z;
        }
        if (!text)
            throw std::runtime_error("scene.txt ends early");
        if (!(text >> count))
            count = 0; // A scene that was made before some had wind.
        for (std::size_t i = 0; i < count; ++i) {
            std::size_t which = 0;
            glm::vec4 wind{};
            text >> which >> wind.x >> wind.y >> wind.z >> wind.w;
            auto* material = text ? stage.material(models.at(which), names[which]) : nullptr;
            if (!material)
                throw std::runtime_error("scene.txt names no material that moves");
            material->shader = 0;
            material->parameters = wind;
            material->displacement = wind.x + 2 * wind.z;
            windy = true;
        }
        if (!(text >> count))
            count = 0; // A scene that was made before some had lamps.
        lamps.resize(std::min<std::size_t>(count, 16));
        for (auto& l : lamps)
            text >> l.position.x >> l.position.y >> l.position.z >> l.intensity.x >> l.intensity.y >> l.intensity.z >> l.range;
        if (count && !text)
            throw std::runtime_error("scene.txt names a lamp without its light");
        light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, even), 32, 64);
    }
    // examples/starter/template/raster.hpp at High, without what the comparison leaves out in every engine:
    // reflections, bloom, tone curve and metering.
    // `clusters` takes Quality::virtualGeometry, for packs that were imported with it, and `most` MiB for them.
    // `medium` is that level of the starter.
    [[nodiscard]] gpu::Quality quality(bool clusters = false, bool culling = true, unsigned most = 1024, bool medium = false, bool contact = false, bool wide = false) const {
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        q.temporalScale = gpu::TemporalScale::native;
        q.temporalHistory = medium ? gpu::TemporalHistory::output : gpu::TemporalHistory::automatic;
        q.sunCascades = medium ? 3 : 4;
        q.pageSize = 1024;
        q.sunDistance = medium ? 40.f : 80.f;
        q.sunReach = wide ? reach : 0;
        q.sunPoolMiB = medium || !lamps.empty() ? 0 : render::shadows::SUN_POOL_MIB;
        q.virtualGeometry = clusters ? most : 0;
        q.occlusionCulling = culling;
        q.contactShadows = contact;
        if (!lamps.empty()) {
            q.sunCascades = 0;
            q.sunDistance = q.sunReach = 0;
            // Up to 1,024 texels for each side of a lamp, in tiles of 256 where the view needs them.
            q.pageSize = 256;
            q.shadowPages = render::shadows::capacity(256);
        }
        if (windy)
            q.shaders = {"sway"};
        return q;
    }
    // Once for a new pipeline.
    void lightUp(gpu::Pipeline& pipeline) const {
        if (lamps.empty())
            return;
        render::shadows::Options shadows{.divisions = 4};
        for (std::uint32_t i = 0; i < lamps.size(); ++i)
            shadows.lights.push_back(i);
        pipeline.setLights(lamps);
        pipeline.setShadowPages(shadows);
    }
    // Metres of Quality::sunReach where a step asks for the wide sun maps.
    static constexpr float reach = 320;
    [[nodiscard]] static gpu::Effects effects(bool contact = false, unsigned most = gpu::ContactShadows{}.lamps) {
        gpu::Effects e;
        e.contactShadows.enabled = contact;
        e.contactShadows.lamps = most;
        e.extent = 80;
        e.bias = .01f;
        e.indirect = e.bounceRadius = e.reflections = 0;
        e.samples = 1;
        return e;
    }
    // Bytes of the pieces of all models.
    [[nodiscard]] std::uint64_t pieces() const {
        std::uint64_t words = 0;
        for (const auto& mesh : stage.scene().clusters.meshes)
            for (std::uint32_t p = 0; mesh && p < mesh->head.pages; ++p)
                words += mesh->size(p);
        return words * 4;
    }
    // Bytes of all images that stream, with every level. 0 without any.
    [[nodiscard]] std::uint64_t pictures() const {
        std::uint64_t bytes = 0;
        for (const auto& image : stage.scene().textures)
            if (image.finer)
                bytes += render::textureByteSize(image.format, image.finer->width, image.finer->height, image.finer->levels);
        return bytes;
    }
    // Budget::textureBytes for a journey: a quarter of them.
    [[nodiscard]] std::uint64_t quarter() const { return pictures() ? pictures() / 4 : IMAGES; }
    [[nodiscard]] gpu::Lighting lighting() const {
        gpu::Lighting l;
        l.direction = sun;
        l.radiance = sunlight;
        l.ambient = glm::vec3(0);
        l.clear = {even, 1};
        return l;
    }
    [[nodiscard]] render::ViewInput view(const Pose& p, float time) const {
        return {.camera = {p.eye, glm::normalize(p.look - p.eye), fov, float(wide) / float(high), nearest, farthest},
                .width = wide, .height = high, .time = time, .sampling = render::Sampling::temporal};
    }
};
inline void report(const gpu::Pipeline& pipeline) {
    if (const auto culling = pipeline.occlusionCulling(); culling.technique == gpu::CullingTechnique::occlusion)
        std::cout << "  hidden: " << culling.hidden << " of " << culling.tested << " objects, " << double(culling.triangles) / 1e6 << " M triangles, "
                  << double(culling.bytes) / 1048576 << " MiB" << std::endl;
    const auto state = pipeline.virtualGeometry();
    if (state.technique == gpu::GeometryTechnique::off)
        return;
    std::cout << "  virtual geometry: " << (state.technique == gpu::GeometryTechnique::clusters ? "clusters" : "levels") << ' ' << state.reason
              << ", " << state.draws << " objects, " << state.clusters << " clusters, " << double(state.triangles) / 1e6 << " M triangles with the shadows, "
              << (state.used >> 20) << " of " << (state.capacity >> 20) << " MiB and " << (state.working >> 20) << " MiB of lists, " << state.missing
              << " meshes missing, " << state.waiting << " pieces waiting, error x" << state.coarser << ", shadows x" << state.coarserShadows << (state.full ? ", FULL" : "") << std::endl;
}
#ifndef __EMSCRIPTEN__
// Writes ours-<shot>-<frame>.png of the first, the middle and the last pose of each shot, held until it settles,
// and full-<shot>-<frame>.png of the same pose with every triangle. The two differ by what the detail levels change.
// With packs that have clusters it also writes clusters-<shot>-<frame>.png. With `film` it writes the first 60
// frames of each shot as they play, to compare what changes from one to the next. With `pair` it writes only two
// kinds, every triangle: plain-*.png and contact-*.png without and with contact shadows, or near-*.png and wide-*.png
// without and with the wide sun maps, both with contact shadows. `rays` writes both-*.png with maps and contact shadows,
// rays-*.png with ray-traced shadows and truth-*.png with 256 rays for every pixel and no filter.
enum class Pair { none, contact, wide, rays };
inline void draw(const fs::path& root, const fs::path& folder, bool debug, bool film, float detail, Pair pair = Pair::none) {
    Town town(folder, folder);
    town.stage.detail(detail);
    gpu::Config config{.width = town.wide, .height = town.high, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
    config.debug = debug;
    const float usual = town.stage.detail();
    const auto kinds = pair == Pair::contact ? std::vector<std::string>{"plain", "contact"}
                       : pair == Pair::wide  ? std::vector<std::string>{"near", "wide"}
                       : pair == Pair::rays  ? std::vector<std::string>{"both", "rays", "truth"}
                                             : std::vector<std::string>{"ours", "full", "clusters"};
    for (const auto& kind : kinds) {
        const bool full = kind == "full" || pair != Pair::none, clusters = kind == "clusters", fine = kind == "contact" || kind == "both" || pair == Pair::wide;
        if (clusters && town.stage.scene().clusters.empty())
            break;
        town.stage.detail(full ? 0 : usual);
        auto quality = town.quality(clusters, true, 1024, false, fine, kind == "wide" || pair == Pair::rays);
        quality.rayShadows = kind == "rays" || kind == "truth";
        gpu::Pipeline pipeline(town.stage.scene(), config, quality);
        auto effects = Town::effects(fine);
        effects.rayShadows = {.enabled = quality.rayShadows, .rays = kind == "truth" ? 256u : 8u};
        town.lightUp(pipeline);
        if (kind == kinds.front())
            std::cout << pipeline.adapter() << ", millions of triangles before the camera\n" << std::fixed << std::setprecision(2);
        float time = 0;
        for (const auto& [name, list] : town.shots) {
            std::vector poses{std::size_t(0), list.size() / 2, list.size() - 1};
            if (film)
                for (poses.assign(1, 0); poses.size() < (std::min)(list.size(), std::size_t(60));)
                    poses.push_back(poses.size());
            for (const std::size_t i : poses) {
                gpu::FrameStats::Totals camera{};
                for (int hold = 0; hold < (film && i ? 1 : 40); ++hold) {
                    town.stage.update(1.f / float(town.rate));
                    (void)town.stage.sync(pipeline);
                    auto view = town.view(list[i], time);
                    view.cut = hold == 0 && !(film && i);
                    pipeline.draw(view, town.lighting(), effects, town.stage.policy(), nullptr, &camera);
                    time += 1.f / float(town.rate);
                }
                pipeline.capture(folder / (kind + "-" + name + "-" + std::to_string(i) + ".png"));
                std::cout << "  " << kind << ' ' << name << ' ' << i << ' ' << double(camera.opaque.triangles) / 1e6 << std::endl;
                report(pipeline);
            }
        }
    }
    town.stage.detail(usual);
}
#endif
#ifndef __EMSCRIPTEN__
// Travels through the scene at 60 frames a second with room for a quarter of its pieces and of its images, all shots in turn with a cut
// between them: kit-check <folder> --dense-travel. The first journey is timed. The second writes travel-<shot>-<frame>.png
// a while after each cut and whole-*.png of the same frames with room for everything. images-*.png have every piece and a
// quarter of the room for images, fits-*.png room for what the paths ask for. dense-compare.mjs compares them.
inline void travel(const fs::path& shaders, const fs::path& folder) {
    using Clock = std::chrono::steady_clock;
    std::optional<Town> held(std::in_place, folder, folder);
    const auto most = unsigned(held->pieces() / 4 >> 20);
    const auto images = held->quarter();
    const auto play = [&](const char* name, unsigned room, std::uint64_t textures, bool warm) {
        auto& town = held.emplace(folder, folder, textures);
        auto quality = town.quality(true, true, room);
        gpu::Pipeline pipeline(town.stage.scene(), {.width = town.wide, .height = town.high, .shaderDirectory = shaders, .repeatable = true}, quality);
        float time = 0;
        const auto frame = [&](const std::vector<Town::Pose>& list, std::size_t i) {
            town.stage.update(1.f / float(town.rate));
            (void)town.stage.sync(pipeline);
            auto view = town.view(list[i], time);
            view.cut = i == 0;
            time += 1.f / float(town.rate);
            pipeline.draw(view, town.lighting(), Town::effects(), town.stage.policy());
        };
        // The end of the last path first, so the start of the renderer is not part of the journey.
        for (int i = 0; i < 40; ++i)
            frame(town.shots.back().second, town.shots.back().second.size() - 1);
        for (int round = warm ? 0 : 1; round < 2; ++round, time = 0)
            for (const auto& [shot, list] : town.shots) {
                double longest = 0, sum = 0;
                std::uint64_t used = 0, wanted = 0, memory = 0;
                unsigned waiting = 0, failed = 0, blurred = 0;
                std::size_t settled = 0, sharp = 0;
                for (std::size_t i = 0; i < list.size(); ++i) {
                    const auto start = Clock::now();
                    frame(list, i);
                    const double took = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                    const auto state = pipeline.virtualGeometry();
                    longest = (std::max)(longest, took), sum += took;
                    used = (std::max)(used, state.used), waiting = (std::max)(waiting, state.waiting), failed = (std::max)(failed, state.failed);
                    if (state.waiting || state.missing)
                        settled = i + 1;
                    const auto& look = town.stage.images();
                    memory = (std::max)(memory, town.stage.stats().textureBytes), wanted = (std::max)(wanted, look.wanted), blurred = (std::max)(blurred, look.waiting);
                    failed = (std::max)(failed, look.failed);
                    if (look.waiting)
                        sharp = i + 1;
                    if (name && round && (i == 5 || i == 15 || i == 30 || i == 60 || i + 1 == list.size()))
                        pipeline.capture(folder / (std::string(name) + "-" + shot + "-" + std::to_string(i) + ".png"));
                    std::this_thread::sleep_until(start + std::chrono::microseconds(1000000 / town.rate));
                }
                if (round)
                    std::cout << "  " << std::setw(7) << std::left << (name ? name : "timed") << std::setw(7) << shot << " frame " << sum / double(list.size()) << " ms, longest " << longest
                              << " ms, pieces " << double(used) / 1048576 << " of " << double(town.pieces()) / 1048576 << " MiB with room for " << room << ", at most " << waiting
                              << " waiting, none after frame " << settled << ", images " << double(memory) / 1048576 << " of " << double(town.pictures()) / 1048576
                              << " MiB with room for " << (textures >> 20) << ", " << double(wanted) / 1048576 << " asked for, at most " << blurred << " waiting, none after frame " << sharp
                              << ", " << failed << " failed" << std::endl;
            }
    };
    std::cout << std::fixed << std::setprecision(2);
    play(nullptr, most, images, false);
    play("travel", most, images, false);
    if (const auto all = held->pictures()) {
        play("images", 1024, images, true);
        play("fits", 1024, all / 8 * 5, true);
    }
    play("whole", 1024, Town::IMAGES, true);
}
#endif
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
} // namespace densecheck
#include "busy.hpp"
namespace densecheck {
// What the town costs: kit-check <folder> --dense-cost in a build with -DKIT_CHECK_COST=ON. Each shot plays
// twice, forwards and backwards, after it has settled on its first pose. With and without the test for hidden objects.
// What contact shadows, the wide sun maps or rays cost: each path without, with, without and with them again, in one renderer.
// Without rays the maps draw with contact shadows.
// Switching from one frame to the next would also time what the search for hidden objects does after a switch.
inline void pairCost(const fs::path& shaders, const fs::path& folder, Pair pair) {
    Town town(folder, folder);
    costcheck::Busy busy;
    const bool wide = pair == Pair::wide, rays = pair == Pair::rays;
    auto quality = town.quality(!town.stage.scene().clusters.empty(), true, 1024, false, true, wide || rays);
    quality.rayShadows = rays;
    quality.benchmark = true;
    gpu::Pipeline pipeline(town.stage.scene(), {.width = town.wide, .height = town.high, .shaderDirectory = shaders, .repeatable = true}, quality);
    std::cout << pipeline.adapter() << ' ' << town.wide << " x " << town.high
              << ", median and longest ms of the graphics card without, with, without and with " << (wide ? "the wide sun maps, with the median for shadow maps and how many were drawn" : rays ? "ray-traced shadows, with the median for contact shadows or rays" : "contact shadows") << '\n' << std::fixed << std::setprecision(3);
    town.lightUp(pipeline);
    float time = 0;
    auto shots = town.shots;
    // At night each path plays with the four lamps that matter most, then with one.
    if (!town.lamps.empty())
        for (const auto& [name, list] : town.shots)
            shots.emplace_back(name + "-one", list);
    if (wide) {
        // Every frame jumps far enough to draw both wide maps again.
        auto there = shots.back().second.front();
        const auto step = 60.f * glm::normalize(glm::cross(town.sun, glm::vec3(0, 1, 0)));
        auto& [name, list] = shots.emplace_back("jumps", std::vector<Town::Pose>{});
        for (int i = 0; i < 60; ++i)
            list.push_back(i & 1 ? Town::Pose{there.eye + step, there.look + step} : there);
    }
    for (const auto& [name, list] : shots) {
        std::cout << "  " << std::setw(10) << std::left << name;
        for (const bool on : {false, true, false, true}) {
            std::vector<double> times;
            std::vector<double> shadows, shade;
            uint32_t drawn = 0;
            if (wide)
                pipeline.setSunCascades(quality.sunCascades, quality.sunDistance, on ? quality.sunReach : 0);
            for (int i = -20; i < int(list.size()); ++i) {
                town.stage.update(1.f / float(town.rate));
                (void)town.stage.sync(pipeline);
                const unsigned lamps = name.ends_with("-one") ? 1 : 4;
                auto effects = Town::effects(wide || rays || on, lamps);
                effects.rayShadows = {.enabled = rays && on, .lamps = lamps};
                pipeline.draw(town.view(list[std::size_t(std::max(i, 0))], time), town.lighting(), effects, town.stage.policy());
                time += 1.f / float(town.rate);
                pipeline.benchmarkWait();
                if (i >= 0) {
                    const auto sample = pipeline.benchmarkSample();
                    times.push_back(sample.gpuMs);
                    shadows.push_back(sample.lightMs);
                    shade.push_back(sample.shadeMs);
                    if (rays && pipeline.rayShadows().drawn != on)
                        throw std::runtime_error("The wrong shadows drew: " + std::string(pipeline.rayShadows().reason));
                    drawn += pipeline.shadowStats().updates;
                }
                busy();
            }
            std::ranges::sort(times);
            std::ranges::sort(shadows);
            std::ranges::sort(shade);
            std::cout << "  " << times[times.size() / 2] << ' ' << times.back();
            if (wide)
                std::cout << " (" << shadows[shadows.size() / 2] << " for " << drawn << " maps)";
            else if (rays)
                std::cout << " (" << shade[shade.size() / 2] << ')';
        }
        std::cout << std::endl;
    }
    if (rays) {
        const auto& s = pipeline.rayShadows();
        std::cout << "  trees: " << s.triangles << " triangles, " << s.bytes << " bytes, " << double(s.bytes) / double(std::max<std::uint64_t>(s.triangles, 1)) << " for each\n";
    }
}
inline void cost(const fs::path& shaders, const fs::path& folder, float detail) {
    Town town(folder, folder);
    town.stage.detail(detail);
    costcheck::Busy busy;
    for (const auto [clusters, culling] : {std::pair{false, false}, {false, true}, {true, false}, {true, true}}) {
        if (clusters && town.stage.scene().clusters.empty())
            break;
        auto quality = town.quality(clusters, culling);
        quality.benchmark = true;
        gpu::Pipeline pipeline(town.stage.scene(), {.width = town.wide, .height = town.high, .shaderDirectory = shaders, .repeatable = true}, quality);
        const auto stats = town.stage.stats();
        std::cout << pipeline.adapter() << ", " << stats.objects << " objects, " << (stats.sceneBytes >> 20) << " MiB of geometry, " << (clusters ? "clusters" : "levels") << (culling ? "" : " with all") << '\n'
                  << "median and 95th percentile, ms: processor | graphics card: shadows, scene, resolve, all\n" << std::fixed << std::setprecision(2);
        float time = 0;
        for (const auto& [name, list] : town.shots) {
            std::array<std::vector<double>, 5> times;
            gpu::FrameStats::Totals camera{};
            const int count = int(list.size());
            for (int i = -40; i < 2 * count; ++i) {
                const auto start = std::chrono::steady_clock::now();
                town.stage.update(1.f / float(town.rate));
                (void)town.stage.sync(pipeline);
                pipeline.draw(town.view(list[std::size_t(i < 0 ? 0 : i < count ? i : 2 * count - 1 - i)], time), town.lighting(), Town::effects(), town.stage.policy(), nullptr, i == count / 2 ? &camera : nullptr);
                const std::chrono::duration<double, std::milli> spent = std::chrono::steady_clock::now() - start;
                time += 1.f / float(town.rate);
                pipeline.benchmarkWait();
                const auto sample = pipeline.benchmarkSample();
                if (i >= 0)
                    for (std::size_t k = 0; const double value : {spent.count(), sample.lightMs, sample.sceneMs, sample.resolveMs, sample.gpuMs})
                        times[k++].push_back(value);
                busy();
            }
            std::cout << "  " << std::setw(7) << std::left << name;
            for (auto& t : times) {
                std::ranges::sort(t);
                std::cout << "  " << t[t.size() / 2] << ' ' << t[t.size() * 95 / 100];
            }
            std::cout << "  | camera: " << camera.opaque.instances << " objects in " << camera.opaque.calls << " draws, "
                      << double(camera.opaque.triangles) / 1e6 << " M triangles" << std::endl;
            report(pipeline);
        }
    }
}
#endif
#ifdef __EMSCRIPTEN__
// The same poses in a browser, one frame for each call. reference/dense-web.mjs puts the files into /dense.
struct Browser {
    Town town;
    explicit Browser(std::uint64_t images) : town("/dense", "dense", images) {}
    std::optional<gpu::Pipeline> pipeline;
    float time = 0;
    bool contact = false; // Reserves contact shadows when the renderer opens, and draws them.
    bool wide = false;    // The same for the wide sun maps.
    unsigned lamps = 4;   // How many have contact shadows.
    void open(bool clusters, bool culling, unsigned most, bool medium) {
        pipeline.reset();
        time = 0; // The same wind for both.
        pipeline.emplace(town.stage.scene(),
                         gpu::Config{.width = town.wide, .height = town.high, .shaderDirectory = "/shaders", .canvas = "#view", .repeatable = true},
                         town.quality(clusters, culling, most, medium, contact, wide));
        town.lightUp(*pipeline);
    }
    void shadows(bool contacts, bool far, bool one) {
        if (pipeline && far != wide)
            pipeline->setSunCascades(4, 80, far ? Town::reach : 0); // As Town::quality has them at High.
        contact = contacts, wide = far, lamps = one ? 1 : 4;
    }
    [[nodiscard]] std::string state() const {
        const auto s = pipeline->virtualGeometry();
        std::ostringstream out;
        out << R"({"used":)" << s.used << R"(,"waiting":)" << s.waiting << R"(,"failed":)" << s.failed << R"(,"error":")" << s.error << R"(","missing":)" << s.missing
            << R"(,"all":)" << town.pieces() << R"(,"images":{"used":)" << town.stage.stats().textureBytes << R"(,"wanted":)" << town.stage.images().wanted << R"(,"waiting":)" << town.stage.images().waiting
            << R"(,"failed":)" << town.stage.images().failed << R"(,"error":")" << town.stage.images().error << R"(","all":)" << town.pictures() << R"(,"quarter":)" << (town.quarter() >> 20) << "}}";
        return out.str();
    }
    void draw(std::size_t shot, std::size_t pose, bool cut) {
        town.stage.update(1.f / float(town.rate));
        (void)town.stage.sync(*pipeline);
        auto view = town.view(town.shots.at(shot).second.at(pose), time);
        view.cut = cut;
        pipeline->draw(view, town.lighting(), Town::effects(contact, lamps), town.stage.policy());
        time += 1.f / float(town.rate);
    }
};
#endif
} // namespace densecheck
