// SPDX-License-Identifier: MIT
// A matched pair on an external SCENE002 pack. The scene and its licence stay with the caller.
#include <raysynapse/assets/pack.hpp>
#ifdef _WIN32
#include <raysynapse/device/pipeline.hpp>
#endif
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;
using namespace raysynapse;
using glm::vec3;

constexpr auto help = R"(sponza-gi --inspect INPUT.pack
sponza-gi INPUT.pack FRESH_DIR [options]

Inspect the pack on the CPU, or capture off.png and probes.png on Windows D3D12.
The output directory must be new. report.json records the actual technique per view.

  --eye X Y Z        Camera position in metres
  --target X Y Z     Point to look at, with Y up
  --fov DEG          Vertical field of view (58.512)
  --sun X Y Z        Direction towards the sun
  --energy N         Linear sun radiance (8)
  --ambient N        Linear ambient light (0.3)
  --exposure N       Fixed exposure multiplier (1)
  --filmic           Use the filmic tone curve in every mode
  --luminance-shoulder  Use the luminance-based filmic curve in every mode (implies --filmic)
  --contrast N       Display-linear contrast about 0.18, 0.5..2 (1)
  --width W          Width in pixels (1280)
  --height H         Height in pixels (720)
  --warmup N         Draw 0..400 frames per mode before capture (32)
  --route            Also capture a fixed 30 Hz walk, sun switch, cut and turn (up to 1920x1080 pixels)
  --recovery-frames  Include the first three frames of each reset with --route --taa --contact
  --relight-energy N With --route, restore this positive sun radiance from tick 193 (default --energy)
  --recover-edges    Try native restart samples at 67% with --taa --output-history
  --trim-sun         Trim invisible static index ranges in busy fitted shadow pages (experimental)
  --group-sun        Move fitted shadow maps in larger steps (experimental)
  --contact          Also capture probes plus traced ambient occlusion in contact.png
  --taa              Use temporal anti-aliasing for every mode (native by default)
  --render-percent N With --taa, render at 50, 67 or 100 percent per axis (100)
  --output-history   With --taa, limit reconstruction history to output size
  --filter-normals   Sample the normal map across the pixel footprint
  --texture-mips     Use the coarsest albedo and metallic mips for indirect hits
  --lamps            Keep the original emissive bulbs (exceeds the probe light budget)
  --dxr              Prefer hardware probes, with reported software fallback
  --debug            Enable the D3D12 debug layer
  --last-only        With --route and --timings, read back only the last walking frame in each mode
  --timings N        Sample 1..240 additional still frames per mode with SPONZA_TIMESTAMPS=ON
  --json             Print report.json on stdout as well
)";

struct Options {
    // Intel Sponza PhysCamera001 and direction to the authored sun.
    vec3 eye{-8.80743f, 1.59221947f, -.85825783f}, target{-3.00422025f, 2.762083f, .237373278f};
    vec3 sun{-28.18274f, 42.39006f, -5.39046f};
    float fov = 58.512f, energy = 8, ambient = .3f, exposure = 1, contrast = 1;
    std::optional<float> relightEnergy;
    unsigned width = 1280, height = 720, warmup = 32, timings = 0;
    bool recoveryFrames = false;
    bool taa = false, filterNormals = false, route = false, lastOnly = false, filmic = false;
    bool luminanceShoulder = false;
    unsigned renderPercent = 100;
    bool outputHistory = false, groupSun = false, trimSun = false, recoverEdges = false;
    vec3 walk{0};
    bool contact = false, mips = false, lamps = false, dxr = false, debug = false, json = false;
};

// Finest probe lattice in metres. Only used to check and report the camera path.
vec3 cell(vec3 eye) { return glm::floor(eye / .75f - vec3(.37f, .31f, .43f) + .5f); }

Options options(int argc, char** argv) {
    Options o;
    for (int i = 3; i < argc; ++i) {
        const std::string_view flag = argv[i];
        const auto number = [&]<class T>(T low, T high) {
            if (++i == argc)
                throw std::invalid_argument("Missing value for " + std::string(flag));
            const std::string_view text = argv[i];
            T value{};
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size() || !(value >= low && value <= high))
                throw std::invalid_argument(std::string(flag) + " expects " + std::to_string(low) + " to " +
                                            std::to_string(high) + ", got " + std::string(text));
            return value;
        };
        const auto xyz = [&] {
            return vec3{number(-10000.f, 10000.f), number(-10000.f, 10000.f), number(-10000.f, 10000.f)};
        };
        if (flag == "--eye")
            o.eye = xyz();
        else if (flag == "--target")
            o.target = xyz();
        else if (flag == "--sun")
            o.sun = xyz();
        else if (flag == "--energy")
            o.energy = number(0.f, 10000.f);
        else if (flag == "--relight-energy") {
            o.relightEnergy = number(0.f, 10000.f);
            if (*o.relightEnergy == 0.f)
                throw std::invalid_argument("--relight-energy expects a positive value to trigger the light change");
        }
        else if (flag == "--ambient")
            o.ambient = number(0.f, 10000.f);
        else if (flag == "--exposure")
            o.exposure = number(.001f, 100.f);
        else if (flag == "--filmic")
            o.filmic = true;
        else if (flag == "--luminance-shoulder")
            o.filmic = o.luminanceShoulder = true;
        else if (flag == "--contrast")
            o.contrast = number(.5f, 2.f);
        else if (flag == "--fov")
            o.fov = number(5.f, 150.f);
        else if (flag == "--width")
            o.width = number(64u, 4096u);
        else if (flag == "--height")
            o.height = number(64u, 4096u);
        else if (flag == "--warmup")
            o.warmup = number(0u, 400u);
        else if (flag == "--recover-edges")
            o.recoverEdges = true;
        else if (flag == "--group-sun")
            o.groupSun = true;
        else if (flag == "--trim-sun")
            o.trimSun = true;
        else if (flag == "--route")
            o.route = true;
        else if (flag == "--recovery-frames")
            o.recoveryFrames = true;
        else if (flag == "--last-only")
            o.lastOnly = true;
        else if (flag == "--timings")
            o.timings = number(1u, 240u);
        else if (flag == "--contact")
            o.contact = true;
        else if (flag == "--taa")
            o.taa = true;
        else if (flag == "--render-percent") {
            o.renderPercent = number(50u, 100u);
            if (o.renderPercent != 50 && o.renderPercent != 67 && o.renderPercent != 100)
                throw std::invalid_argument("--render-percent expects 50, 67 or 100");
        } else if (flag == "--output-history")
            o.outputHistory = true;
        else if (flag == "--filter-normals")
            o.filterNormals = true;
        else if (flag == "--texture-mips")
            o.mips = true;
        else if (flag == "--lamps")
            o.lamps = true;
        else if (flag == "--dxr")
            o.dxr = true;
        else if (flag == "--debug")
            o.debug = true;
        else if (flag == "--json")
            o.json = true;
        else
            throw std::invalid_argument("Unknown option " + std::string(flag));
    }
    if (glm::length(glm::cross(o.target - o.eye, vec3(0, 1, 0))) < .001f)
        throw std::invalid_argument("--eye and --target must differ in X or Z");
    if (glm::length(o.sun) < .001f)
        throw std::invalid_argument("Provide a nonzero --sun direction");
    if (o.recoverEdges && (!o.taa || !o.outputHistory || o.renderPercent != 67))
        throw std::invalid_argument("--recover-edges requires --taa --render-percent 67 --output-history");
    if (!o.taa && (o.renderPercent != 100 || o.outputHistory))
        throw std::invalid_argument("Reduced resolution and --output-history require --taa");
    if (o.recoveryFrames && (!o.route || !o.taa || !o.contact || o.lastOnly))
        throw std::invalid_argument("--recovery-frames requires --route --taa --contact without --last-only");
    if (o.lastOnly && (!o.route || !o.timings))
        throw std::invalid_argument("--last-only requires --route and --timings");
    if (o.relightEnergy && !o.route)
        throw std::invalid_argument("--relight-energy requires --route");
    if (o.route) {
        if (o.width * o.height > 1920u * 1080u)
            throw std::invalid_argument("--route accepts up to 2,073,600 pixels. Reduce --width or --height");
        const auto horizontal = (o.target - o.eye) * vec3(1, 0, 1);
        const auto span = [](vec3 v) { return std::max(std::abs(v.x), std::abs(v.z)); };
        o.walk = horizontal * std::min(.5f, 1.6f / span(horizontal));
        if (span(cell(o.eye + o.walk) - cell(o.eye)) < 2)
            throw std::invalid_argument("--route needs two probe cell crossings. Set a farther --target");
    }
#ifndef RAYSYNAPSE_STUDIO_BENCHMARK
    if (o.timings)
        throw std::invalid_argument("Rebuild on Windows with -DSPONZA_TIMESTAMPS=ON to use --timings");
#endif
    return o;
}

void vectorJson(std::ostream& out, vec3 v) {
    out << '[' << v.x << ',' << v.y << ',' << v.z << ']';
}

void sceneJson(std::ostream& out, const render::Scene& scene) {
    if (scene.draws.empty())
        throw std::runtime_error("Empty scene. Compile the atrium and curtain meshes into one pack");
    vec3 low(std::numeric_limits<float>::max()), high = -low;
    std::uint64_t triangles = 0;
    for (const auto& draw : scene.draws) {
        triangles += draw.indexCount / 3;
        for (int i = 0; i < 8; ++i) {
            const glm::vec4 corner{i & 1 ? draw.maximum.x : draw.minimum.x,
                                   i & 2 ? draw.maximum.y : draw.minimum.y,
                                   i & 4 ? draw.maximum.z : draw.minimum.z, 1};
            const vec3 p(scene.nodes[draw.node].world * corner);
            low = glm::min(low, p);
            high = glm::max(high, p);
        }
    }
    const auto normalMaps = std::count_if(scene.materials.begin(), scene.materials.end(),
                                          [](const auto& material) { return material.normal >= 0; });
    out << "{\"draws\":" << scene.draws.size() << ",\"triangles\":" << triangles
        << ",\"vertices\":" << scene.vertices.size() << ",\"levels\":" << scene.levels.size()
        << ",\"textures\":" << scene.textures.size() << ",\"materials\":" << scene.materials.size()
        << ",\"materialsWithNormalMaps\":" << normalMaps << ",\"minimum\":";
    vectorJson(out, low);
    out << ",\"maximum\":";
    vectorJson(out, high);
    out << '}';
}

#ifdef _WIN32
gpu::TemporalScale scale(const Options& o) {
    using Scale = gpu::TemporalScale;
    if (!o.taa) return Scale::off;
    if (o.renderPercent == 50) return Scale::percent50;
    return o.renderPercent == 67 ? Scale::percent67 : Scale::native;
}

bool matches(const Options& o, const gpu::TemporalState& state) {
    using AA = gpu::TemporalTechnique;
    const bool nativeStart = o.recoverEdges && state.historyFrames < 2;
    const auto extent = [&](unsigned pixels) { return nativeStart ? pixels : (pixels * o.renderPercent + 99) / 100; };
    return (state.technique != AA::single) == o.taa && state.scale == (nativeStart ? gpu::TemporalScale::native : scale(o)) &&
           (!o.outputHistory || state.technique == AA::shared) &&
           state.width == extent(o.width) && state.height == extent(o.height);
}

const char* sampling(gpu::TemporalTechnique t) {
    using AA = gpu::TemporalTechnique;
    return t == AA::stock ? "stock" : t == AA::shared ? "shared" :
           t == AA::supersampled ? "supersampled" : "single";
}

void route(std::ostream& report, const fs::path& still, gpu::Pipeline& pipeline, render::ViewInput view,
           gpu::Lighting light, const gpu::Effects& effects, const Options& o) {
    // Sample both directions at identical poses. Keep the frames around each transition.
    constexpr std::array ticks{0, 1, 32, 47, 48, 49, 64, 96, 111, 112, 113, 128, 160,
                               161, 162, 165, 192, 193, 194, 197, 224, 225, 226, 229, 257,
                               258, 259, 261, 265, 273, 281, 289, 321, 353};
    const vec3 sun = light.direction;
    const vec3 turned = std::abs(sun.y) > .98f ? vec3(sun.x, -sun.z, sun.y) : vec3(-sun.x, sun.y, -sun.z);
    const auto active = pipeline.diffuseLight();
    const auto limited = pipeline.diffuseLimited();
    const auto traced = pipeline.occlusionTraced();
    // Off discards the probe field. reset() separately clears the camera history.
    pipeline.draw(view, light, {.indirect = 0, .bounceRadius = 0, .reflections = 0});
    pipeline.reset();
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    std::ostringstream times;
    times << std::setprecision(9);
#endif
    report << ",\"route\":[";
    for (int tick = 0; tick <= ticks.back(); ++tick) {
        const int steps = tick < 96 ? tick - 32 : tick < 225 ? 128 - tick : 32;
        view.camera.eye = o.eye + o.walk * (float(std::clamp(steps, 0, 32)) / 32);
        view.time = float(tick) / 30;
        view.cut = tick == 225;
        light.direction = tick < 258 ? sun : turned;
        // A small positive control at the same tick preserves the light change.
        // Staying at zero would leave the previous camera history in place.
        const float energy = tick >= 193 ? o.relightEnergy.value_or(o.energy) : o.energy;
        light.radiance = vec3(tick >= 161 && tick <= 192 ? 0.f : energy);
        pipeline.draw(view, light, effects);
        const auto state = pipeline.temporalState();
        if (pipeline.diffuseLight() != active || pipeline.diffuseLimited() != limited ||
            pipeline.occlusionTraced() != traced || pipeline.compiling() ||
            !matches(o, state))
            throw std::runtime_error("Technique changed during " + still.filename().string() +
                                     " route at tick " + std::to_string(tick));
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        if (o.timings) {
            const auto t = pipeline.benchmarkSample();
            if (tick)
                times << ',';
            times << "{\"light\":" << t.lightMs << ",\"scene\":" << t.sceneMs
                  << ",\"shade\":" << t.shadeMs << ",\"resolve\":" << t.resolveMs << ",\"total\":" << t.gpuMs << '}';
        }
#endif
        // The next sample can reveal a displaced flash as the raster returns to the selected scale.
        const bool third = tick == 2 || tick == 163 || tick == 195 || tick == 227 || tick == 260;
        if (!(o.recoveryFrames && third) && !std::binary_search(ticks.begin(), ticks.end(), tick))
            continue;
        std::ostringstream name;
        name << still.stem().string() << '-' << std::setfill('0') << std::setw(3) << tick << ".png";
        const bool capture = !o.lastOnly || tick == ticks.back();
        if (capture)
            pipeline.capture(still.parent_path() / name.str());
        if (tick)
            report << ',';
        report << "\n{\"tick\":" << tick << ",\"file\":";
        if (capture)
            report << std::quoted(name.str());
        else
            report << "null";
        report << ",\"eye\":";
        vectorJson(report, view.camera.eye);
        report << ",\"cell\":";
        vectorJson(report, cell(view.camera.eye));
        report << ",\"direction\":";
        vectorJson(report, light.direction);
        report << ",\"energy\":" << light.radiance.x << ",\"cut\":" << view.cut
               << ",\"sampling\":" << std::quoted(sampling(state.technique))
               << ",\"historyFrames\":" << state.historyFrames << ",\"recovering\":" << state.recovering;
        if (o.recoverEdges)
            report << ",\"sceneWidth\":" << state.width << ",\"sceneHeight\":" << state.height;
        report << '}';
    }
    report << ']';
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    if (o.timings)
        report << ",\"routeGpuMs\":[" << times.str() << ']';
#endif
}

void capture(std::ostream& report, const fs::path& output, const fs::path& shaders, render::Scene& scene,
             const Options& o) {
    // The daylight control has no electric lights. The authored bulbs remain a stress case.
    unsigned bulbs = 0;
    for (auto& material : scene.materials) {
        if (material.name != "light_bulb")
            continue;
        ++bulbs;
        if (!o.lamps)
            material.emissive = vec3(0);
    }
    report << ",\"lamps\":" << o.lamps << ",\"bulbMaterials\":" << bulbs;
    gpu::Lighting light;
    light.clear = {.62f, .8f, 1, 1};
    light.ambient = vec3(o.ambient);
    light.direction = glm::normalize(o.sun);
    light.radiance = vec3(o.energy);
    light.exposure = o.exposure;

    const gpu::Config config{.width = o.width,
                             .height = o.height,
                             .shaderDirectory = shaders,
                             .debug = o.debug,
                             .trackMemory = true,
                             .offscreenClear = light.clear,
                             .repeatable = true};
    gpu::Quality quality{.shadowResolution = 2048, .photometric = true, .shadowPages = 4, .pageSize = 1024};
    quality.temporalScale = scale(o);
#ifdef SPONZA_ADAPTIVE_BUILD
    quality.outputPass = o.recoverEdges;
#endif
    if (o.outputHistory) quality.temporalHistory = gpu::TemporalHistory::output;
    quality.sunCascades = 4;
    quality.sunDistance = 48;
    quality.ambientOcclusion = o.contact;
    quality.diffuseGrid = true;
    quality.diffuseTextureMips = o.mips;
    report << ",\"textureMips\":" << o.mips << ",\"taa\":" << o.taa << ",\"filterNormals\":" << o.filterNormals;
    report << ",\"renderPercent\":" << o.renderPercent << ",\"outputHistory\":" << o.outputHistory;
    if (o.route)
        report << ",\"routeHz\":30";
    if (o.relightEnergy)
        report << ",\"relightEnergy\":" << *o.relightEnergy;
    if (o.recoveryFrames)
        report << ",\"recoveryFrames\":true";
    if (o.lastOnly)
        report << ",\"lastOnly\":true";
    quality.diffuseDraws = 2048;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    quality.benchmark = o.timings != 0;
#endif
    gpu::Pipeline pipeline(scene, config, quality);
#ifdef SPONZA_SUN_FILTER_BUILD
    report << ",\"sunFilterBuild\":true";
#endif
    if (o.recoverEdges)
        report << ",\"recoverEdges\":true";
    if (o.groupSun || o.trimSun) {
        auto shadows = render::shadows::Options::sun(quality.sunCascades, quality.sunDistance);
        shadows.groupSunTexels = o.groupSun;
        shadows.trimSunCasters = o.trimSun;
        pipeline.setShadowPages(shadows);
        if (o.groupSun)
            report << ",\"groupSun\":true";
        if (o.trimSun)
            report << ",\"trimSun\":true";
    }
    const render::Perspective camera{
        o.eye, glm::normalize(o.target - o.eye), glm::radians(o.fov), float(o.width) / float(o.height), .04f,
        150};
    const render::ViewInput view{.camera = camera, .width = o.width, .height = o.height,
                                 .sampling = o.taa ? render::Sampling::temporal : render::Sampling::single,
                                 .jitter = o.taa};

    report << ",\n\"backend\":\"D3D12\",\"adapter\":" << std::quoted(pipeline.adapter())
           << ",\"width\":" << o.width << ",\"height\":" << o.height << ",\"warmup\":" << o.warmup
           << ",\"timings\":" << o.timings << ",\"debug\":" << o.debug << ",\"preferHardware\":" << o.dxr
           << ",\n\"eye\":";
    vectorJson(report, o.eye);
    report << ",\"target\":";
    vectorJson(report, o.target);
    report << ",\"sun\":";
    vectorJson(report, o.sun);
    report << ",\"fov\":" << o.fov << ",\"energy\":" << o.energy << ",\"ambient\":" << o.ambient
           << ",\"exposure\":" << o.exposure << ",\"filmic\":" << o.filmic
           << ",\"luminanceShoulder\":" << o.luminanceShoulder << ",\"contrast\":" << o.contrast
           << ",\n\"captures\":[\n";
    if (!o.json)
        std::cout << pipeline.adapter() << " at " << o.width << 'x' << o.height << '\n';

    const auto shot = [&](const char* name, bool probes, bool contact) {
        gpu::Effects effects;
        effects.finish.filmic = o.filmic;
        effects.finish.luminanceShoulder = o.luminanceShoulder;
        effects.finish.contrast = o.contrast;
        effects.diffuseLight = probes ? gpu::DiffuseLight::probes : gpu::DiffuseLight::off;
        effects.indirect = probes ? 1.f : 0.f;
        effects.bounceRadius = effects.reflections = 0;
        effects.samples = 1;
        effects.filterNormals = o.filterNormals;
        effects.recoverEdges = o.recoverEdges;
        effects.probeTracing = o.dxr ? gpu::ProbeTracing::preferHardware : gpu::ProbeTracing::software;
        effects.ambientOcclusion = {.enabled = contact, .quality = gpu::OcclusionQuality::traced};

        if (contact)
            pipeline.draw(view, light, {.indirect = 0, .bounceRadius = 0, .reflections = 0});
        pipeline.reset();
        for (unsigned i = 0; i <= o.warmup; ++i)
            pipeline.draw(view, light, effects);

        using Mode = gpu::DiffuseTechnique;
        const auto active = pipeline.diffuseLight();
        const bool hardware = active == Mode::hardwareProbes;
        const auto programs = pipeline.programState();
        if (programs.compiling || programs.missing)
            throw std::runtime_error("Incomplete shaders for " + std::string(name) + " " + programs.reason);
        if (probes ? active != Mode::probes && !(hardware && o.dxr) : active != Mode::off)
            throw std::runtime_error("Unexpected diffuse technique for " + std::string(name));
        if (pipeline.occlusionTraced() != contact)
            throw std::runtime_error("Unexpected traced occlusion for " + std::string(name));

        const auto state = pipeline.temporalState();
        if (!matches(o, state))
            throw std::runtime_error("Unexpected sampling technique or viewport for " + std::string(name));
        pipeline.capture(output / name);
        const auto* technique = hardware ? "hardwareProbes" : probes ? "probes" : "off";
        const bool limited = pipeline.diffuseLimited();
        const auto points = pipeline.lightPoints();
        if (!o.json)
            std::cout << name << "  " << technique << (limited ? " (limited)" : "")
                      << (contact ? " + traced occlusion" : "") << '\n';
        report << "{\"file\":" << std::quoted(name) << ",\"diffuseLight\":" << std::quoted(technique)
               << ",\"sampling\":" << std::quoted(sampling(state.technique))
               << ",\"sceneWidth\":" << state.width << ",\"sceneHeight\":" << state.height
               << ",\"diffuseLimited\":" << limited << ",\"diffuseBytes\":" << pipeline.diffuseBytes()
               << ",\"lightPoints\":{\"probes\":" << points.probes << ",\"occlusion\":" << points.occlusion
               << "},\"occlusionTraced\":" << pipeline.occlusionTraced()
               << ",\"textureBytes\":" << pipeline.textureStats().gpuBytes
               << ",\"trackedBytes\":" << pipeline.memory().bytes;
        if (o.recoverEdges)
            report << ",\"historyFrames\":" << state.historyFrames;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        if (o.timings) {
            // The readback and the untimed draw above precede the measured range.
            report << ",\"serializedGpuMs\":[";
            for (unsigned i = 0; i < o.timings; ++i) {
                pipeline.draw(view, light, effects);
                const auto t = pipeline.benchmarkSample();
                const auto timed = pipeline.temporalState();
                if (pipeline.diffuseLight() != active || pipeline.occlusionTraced() != contact ||
                    pipeline.diffuseLimited() != limited || !matches(o, timed) ||
                    timed.technique != state.technique)
                    throw std::runtime_error("Technique changed during timing of " + std::string(name));
                if (i)
                    report << ',';
                report << "{\"light\":" << t.lightMs << ",\"scene\":" << t.sceneMs
                       << ",\"shade\":" << t.shadeMs << ",\"resolve\":" << t.resolveMs << ",\"total\":" << t.gpuMs << '}';
            }
            report << ']';
        }
#endif
        if (o.route)
            route(report, output / name, pipeline, view, light, effects, o);
        report << '}';
    };
    shot("off.png", false, false);
    report << ",\n";
    shot("probes.png", true, false);
    if (o.contact) {
        report << ",\n";
        shot("contact.png", true, true);
    }
    report << "\n]}\n";
}
#endif
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << help;
        return 0;
    }
    const bool inspect = argc >= 2 && std::string_view(argv[1]) == "--inspect";
    if (argc < 3 || (inspect && argc != 3))
        throw std::invalid_argument(
            "Expected INPUT.pack and a fresh output directory, or --inspect INPUT.pack");
    const auto o = options(argc, argv);
    const fs::path input = argv[inspect ? 2 : 1];
    if (!inspect) {
#ifndef _WIN32
        throw std::runtime_error("Capture requires Windows D3D12. Use --inspect INPUT.pack on this system");
#endif
        if (fs::exists(argv[2]))
            throw std::invalid_argument("Choose a fresh output directory. Already exists: " +
                                        std::string(argv[2]));
    }
    auto scene = raysynapse::assets::loadScene(
        input, {.magic = "SCENE002", .validateSurface = true, .deferTextureBytes = 1, .keepLastTexel = o.mips});
    std::ostringstream report;
    report << std::boolalpha << std::setprecision(std::numeric_limits<float>::max_digits10);
    if (inspect) {
        sceneJson(report, scene);
        std::cout << report.str() << '\n';
        return 0;
    }
#ifdef _WIN32
    const fs::path output = argv[2];
    report << "{\"scene\":";
    sceneJson(report, scene);
    if (!fs::create_directories(output))
        throw std::runtime_error("Could not create fresh directory " + output.string());
    const auto bin = fs::absolute(argv[0]).parent_path();
    fs::copy_file(bin / "CREDITS.md", output / "CREDITS.md");
    capture(report, output, bin / "shaders", scene, o);
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(output / "report.json");
    file << report.str();
    file.close();
    if (o.json)
        std::cout << report.str();
    else
        std::cout << (output / "report.json").string() << '\n';
#endif
    return 0;
} catch (const std::exception& e) {
    std::cerr << "sponza-gi: " << e.what() << "\nRun sponza-gi --help for usage.\n";
    return 1;
}
