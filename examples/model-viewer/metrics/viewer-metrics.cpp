// Test-only adapter for the existing viewer. No clocks, queries or diagnostics
// are injected into the normal application or into its shaders.
#include "../viewer.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace {
constexpr unsigned width = 1672, height = 941;
struct Look {
    bool studio = false, filmic = false;
    float temperature = 0, contrast = 1, saturation = 1, bloom = 0;
    int debug = 0;
    float focal = 0, sensor = 24, ev = 0;
};
struct Step {
    unsigned tick = 0;
    float yaw = 0, pitch = 0, zoom = 0, light = 0;
    bool capture = false, cut = false, take = false;
};
std::unique_ptr<model_viewer::Viewer> viewer;
void setup(const std::filesystem::path& pack, const std::filesystem::path& shaders, unsigned samples,
           const Look& look, bool timing, const std::filesystem::path& stage,
           const std::filesystem::path& rig) {
    if (samples != 1 && samples != 4)
        throw std::invalid_argument("Expected one or four samples");
    if (viewer)
        throw std::logic_error("One process per variant");
    viewer = std::make_unique<model_viewer::Viewer>(shaders, nullptr, 2, width, height);
    viewer->metricsSamples = samples;
    viewer->metricsTiming = timing;
    viewer->metricsStage = !stage.empty();
    if (!viewer->load(pack, stage, rig))
        throw std::runtime_error(viewer->error());
    if (viewer->presentation().enabled != viewer->metricsStage)
        throw std::runtime_error("Viewer loaded the wrong stage");
    if (viewer->width() != width || viewer->height() != height)
        throw std::runtime_error("Viewer clamped the target");
    viewer->setStudio(look.studio);
    if (look.studio) {
        const float neutralFocal = .5f * look.sensor / std::tan(model_viewer::kDefaultFovY * .5f);
        viewer->setOptics(look.focal > 0 ? look.focal : neutralFocal, look.sensor, look.ev);
    }
    viewer->setFinish(look.filmic, look.temperature, look.contrast, look.saturation, look.bloom, look.debug);
}

void draw(const Step& s) {
    if (!viewer || !(s.zoom >= .1f && s.zoom <= 20.f) || !std::isfinite(s.yaw) ||
        !std::isfinite(s.pitch) || !std::isfinite(s.light) || s.tick > 24000)
        throw std::invalid_argument("Invalid step");
    auto& c = viewer->camera;
    c.yaw = s.yaw;
    c.pitch = s.pitch;
    c.zoom = s.zoom;
    c.lightAzimuth = s.light;
    if (s.take != viewer->take().active() && !viewer->takeKey('T'))
        throw std::invalid_argument("Take requires an authored camera");
    if (s.take) {
        viewer->advanceTake(1.0 / 60.0);
        if (viewer->take().frame() != s.tick * 0.5)
            throw std::invalid_argument("Take requires consecutive ticks starting at zero");
    }
    if (s.cut) {
        viewer->resetHistory();
    }
    viewer->drawNative(width, height, static_cast<float>(s.tick) / 60.f);
}

std::string inspect() {
    const auto& v = viewer->metricsView;
    const auto& e = viewer->metricsEffects;
    const auto& q = viewer->metricsQuality;
    const auto& l = viewer->metricsLighting;
    const auto vec3 = [](glm::vec3 x) {
        std::ostringstream s;
        s << std::setprecision(9) << '[' << x.x << ',' << x.y << ',' << x.z << ']';
        return s.str();
    };
    std::ostringstream s;
    s << std::setprecision(9) << std::boolalpha
      << "{\"width\":" << v.width << ",\"height\":" << v.height << ",\"seconds\":" << v.time
      << ",\"samples\":" << q.sceneSamples << ",\"photometric\":" << q.photometric
      << ",\"shadowResolution\":" << q.shadowResolution
      << ",\"temporal\":" << (v.sampling == raysynapse::render::Sampling::temporal)
      << ",\"recenter\":" << e.recenter
      << ",\"jitter\":" << v.jitter << ",\"feedback\":" << e.feedback
      << ",\"eye\":" << vec3(v.camera.eye) << ",\"forward\":" << vec3(v.camera.forward)
      << ",\"fovY\":" << v.camera.fovY << ",\"direction\":" << vec3(l.direction)
      << ",\"exposure\":" << l.exposure;
    s << ",\"take\":" << viewer->take().active();
    const auto& stats = viewer->frameStats();
    const auto& bounds = viewer->modelBounds();
    s << ",\"center\":" << vec3(bounds.center) << ",\"radius\":" << bounds.radius;
    const auto& stage = viewer->presentation();
    const auto ls = viewer->metricsPipe().lightStats();
    s << ",\"stage\":" << stage.enabled << ",\"key\":" << vec3(l.radiance)
      << ",\"lights\":" << ls.lights << ",\"lightBytes\":" << ls.bytes
      << ",\"lightReferences\":" << ls.references << ",\"lightOverflow\":" << ls.overflow
      << ",\"lightFallback\":" << ls.gridFallback;
    if (!stage.shadowed.empty()) {
        auto sh = viewer->metricsPipe().shadowStats();
        s << ",\"pages\":" << sh.pages << ",\"shadowCount\":" << stage.shadowed.size()
          << ",\"fallbacks\":" << sh.fallbacks;
    }
    if (stage.effects) {
        const auto& motes = viewer->metricsParticles();
        s << ",\"moteVertices\":" << motes.range().vertexCount()
          << ",\"moteLive\":" << motes.liveCount()
          << ",\"moteDraw\":" << motes.range().firstDraw()
          << ",\"fx\":[" << stage.decal.x << "," << stage.decal.y << "," << stage.decal.z
          << "," << stage.emitter.x << "," << stage.emitter.y << "," << stage.emitter.z << "]";
    }
    if (viewer->playback().active()) {
        // Posed local box transformed to world space. Corners need not be actual vertices.
        const auto rigBounds = viewer->playback().actorWorldBounds(viewer->metricsScene());
        s << ",\"rigVertices\":" << viewer->playback().actor()->rig.vertices.size()
          << ",\"surfaceSpan\":" << viewer->playback().surfaceSpan()
          << ",\"rigTime\":" << viewer->playback().time()
          << ",\"rigClip\":" << viewer->playback().clipIndex()
          << ",\"rigMinimum\":" << vec3(rigBounds.minimum)
          << ",\"rigMaximum\":" << vec3(rigBounds.maximum)
          << ",\"modelMinimum\":" << vec3(bounds.minimum)
          << ",\"modelMaximum\":" << vec3(bounds.maximum)
          << ",\"shadowCenter\":" << vec3(e.center)
          << ",\"shadowExtent\":" << e.extent
          << ",\"firstPackedDraw\":" << (e.packedMotion ? std::to_string(e.firstPackedDraw) : "null");
    }
    if (!stage.rotor.empty()) {
        const auto rotation = glm::inverse(stage.rest) * viewer->metricsScene().nodes.at(stage.index).local;
        s << ",\"rotorX\":" << vec3(glm::vec3(rotation[0]));
    }
    s << ",\"historyReset\":" << stats.historyReset << ",\"temporalSample\":" << stats.temporalSample
      << ",\"totalDraws\":" << stats.totalDraws << ",\"totalTriangles\":" << stats.totalTriangles;
    s << ",\"filmic\":" << e.finish.filmic << ",\"bloom\":" << e.finish.bloom
      << ",\"temperature\":" << e.finish.temperature << ",\"contrast\":" << e.finish.contrast
      << ",\"saturation\":" << e.finish.saturation << ",\"debug\":" << static_cast<int>(e.finish.debug);
    s << '}';
    return s.str();
}
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
std::string result;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* preparePerf(unsigned samples, int studio, int filmic,
                                                       float temperature, float contrast, float saturation,
                                                       float bloom, int debug, float focal,
                                                       float sensor, float ev, int hasStage) try {
    setup("/input.pack", "/shaders", samples,
          {studio != 0, filmic != 0, temperature, contrast, saturation, bloom, debug, focal, sensor, ev}, false,
          hasStage ? "/input.stage" : "", hasStage == 2 ? "/input.rig" : "");
    return nullptr;
} catch (const std::exception& e) {
    result = e.what();
    return result.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* renderPerf(unsigned tick, float yaw, float pitch, float zoom,
                                                      float light, int cut, int take) try {
    draw({tick, yaw, pitch, zoom, light, false, cut != 0, take != 0});
    return nullptr;
} catch (const std::exception& e) {
    result = e.what();
    return result.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* inspectPerf() {
    result = inspect();
    return result.c_str();
}
#else
int main(int argc, char** argv) try {
    using Clock = std::chrono::steady_clock;
    using Ms = std::chrono::duration<double, std::milli>;
    if (argc < 5 || argc > 7 || std::string_view(argv[1]) != "--perf")
        throw std::invalid_argument("Usage: viewer-metrics --perf PACK OUTPUT timing|capture|control [STAGE [RIG]]");
    const auto mode = std::string_view(argv[4]);
    const bool timing = mode == "timing";
    if (!timing && mode != "capture" && mode != "control")
        throw std::invalid_argument("Unexpected mode");
    const std::filesystem::path out(argv[3]);
    unsigned samples = 0, count = 0;
    Look look;
    if (!(std::cin >> samples >> count >> look.studio >> look.filmic >> look.temperature >>
          look.contrast >> look.saturation >> look.bloom >> look.debug >> look.focal >> look.sensor >> look.ev) ||
        !count || count > 9000)
        throw std::invalid_argument("Invalid configuration");
    std::vector<Step> path(count);
    for (auto& s : path)
        if (!(std::cin >> s.tick >> s.yaw >> s.pitch >> s.zoom >> s.light >> s.capture >> s.cut >> s.take))
            throw std::invalid_argument("Invalid input row");
    std::cin >> std::ws;
    if (!std::cin.eof() || std::cin.bad())
        throw std::invalid_argument("Trailing schedule data");

    struct Result {
        double cpuMs, wallMs;
        raysynapse::gpu::BenchmarkSample gpu;
        std::string frame;
    };
    std::vector<Result> results;
    results.reserve(count);
    const auto begin = Clock::now();
    setup(argv[2], std::filesystem::absolute(argv[0]).parent_path() / "shaders", samples, look, timing,
          argc >= 6 ? argv[5] : "", argc >= 7 ? argv[6] : "");
    const auto setupMs = Ms(Clock::now() - begin).count();
    for (size_t i = 0; i < path.size(); ++i) {
        const auto start = Clock::now();
        draw(path[i]);
        const auto submitted = Clock::now();
        viewer->metricsPipe().benchmarkWait();
        const auto completed = Clock::now();
        const auto gpu = timing ? viewer->metricsPipe().benchmarkSample() : raysynapse::gpu::BenchmarkSample{};
        if (path[i].capture)
            viewer->capture(out / (std::to_string(i) + ".png"));
        results.push_back({Ms(submitted - start).count(), Ms(completed - start).count(), gpu, inspect()});
    }
    std::cout << std::setprecision(10) << "Adapter " << viewer->adapter() << "\nSetup " << setupMs << '\n';
    for (const auto& m : results) {
        std::cout << "Frame {\"cpuMs\":" << m.cpuMs << ",\"wallMs\":" << m.wallMs;
        if (timing)
            std::cout << ",\"gpuMs\":" << m.gpu.gpuMs << ",\"sceneMs\":" << m.gpu.sceneMs
                      << ",\"lightMs\":" << m.gpu.lightMs << ",\"resolveMs\":" << m.gpu.resolveMs
                      << ",\"videoBytes\":" << m.gpu.videoBytes;
        std::cout << ",\"view\":" << m.frame << "}\n";
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
