#include "lighting.hpp"
#ifdef RAYSYNAPSE_MATERIAL_EDITOR
#include <raysynapse/materials/editor.hpp>
#endif
#include <raysynapse/device/device.hpp>
#include <raysynapse/device/visibility.hpp>
#include <raysynapse/render/outdoor.hpp>
#include <raysynapse/world/coordinates.hpp>
#include <raysynapse/world/residency.hpp>
#include <raysynapse/render/append.hpp>
#include <raysynapse/render/billboard.hpp>
#include <raysynapse/render/renderer.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cmath>
#include <iostream>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#elif defined(_WIN32)
#include <windows.h>
#endif
#if defined(RAYSYNAPSE_STUDIO_BENCHMARK) && !defined(__EMSCRIPTEN__)
#include "benchmark.hpp"
#endif

namespace {
namespace fs = std::filesystem;
using namespace raysynapse;

// Deliberately small calibration scene. The two meshes share one texture.
// Every shot changes the live state on the same renderer and device.
class Studio {
    render::Scene scene{.nodes = {{"Mount"}}};
    render::StaticRange cards;
    materials::Policy finishes{scene};
    gpu::Config config;
    std::unique_ptr<gpu::Device> device;
    render::Renderer<> renderer;
    unsigned width = 360, height = 240;

  public:
#ifdef RAYSYNAPSE_MATERIAL_EDITOR
    materials::Editor author{finishes, "studio", "cards", true};
#endif
    explicit Studio(const fs::path& directory, void* window = nullptr, bool software = false)
        : cards(render::appendStatic(scene, assets::loadScene(directory / "studio.pack"), 0)),
          config{
              .width = 360,
              .height = 240,
              .shaderDirectory = directory / "shaders",
              .window = window,
              .canvas = "#proof",
              .softwareAdapter = software,
#ifdef RAYSYNAPSE_MATERIAL_MAPS
              .materialMaps = true,
#endif
          },
          device(std::make_unique<gpu::Device>(scene, config)), renderer(scene) {
        std::cout << "Adapter " << device->adapter() << '\n';
        // Stream a small, unrelated two-material calibration object. This CPU
        // contract check uses the same generation and packed draw layout as a
        // high-count indirect consumer, with a different scale and topology.
        world::Residency pending{2, 1, 8192};
        const std::array<world::Demand, 2> plates{{{17, 512, .25}, {5, 1024, .75}}};
        pending.select(plates);
        gpu::visibility::Plan catalogue;
        catalogue.add({.sphere = {0, .8f, 0, 0}, .cutoffs = {.02f}}, {{6, 0}, {3, 6}});
        std::array<gpu::visibility::Block, 2> blocks{};
        for (auto& block : blocks) {
            const auto page = pending.issue();
            if (!page || !pending.complete(*page))
                throw std::runtime_error("Missing calibration plate");
            block = {page->slot, 1, 0, 0};
        }
        catalogue.assign(blocks, 2, 2);
        // Exercise exception propagation into the host before the first real frame.
        try {
            device->render(render::FramePacket<>{});
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error("Device accepted an unprepared frame");
    }

    void draw(unsigned shot) {
        const unsigned w = shot == 5 ? 480 : 360;
        const unsigned h = shot == 5 ? 270 : 240;
#ifdef RAYSYNAPSE_MATERIAL_EDITOR
        if (author.consumeRebind()) {
            config.width = width;
            config.height = height;
            device.reset();
            device = std::make_unique<gpu::Device>(scene, config);
        }
#endif
        if (w != width || h != height) {
            device->resize(w, h, config.offscreenClear);
            width = w;
            height = h;
        }
#ifdef RAYSYNAPSE_MATERIAL_MAPS
        // Both prints share their initial texture. Replaces only the texture of the first one. The source data is
        // destroyed before the draw.
        if (shot == 7) {
            const render::Texture ink{"Ink", 1, 1, 1, render::Format::srgb8, {34, 101, 218, 255}};
            const std::array maps{gpu::MaterialMap{cards.firstMaterial, gpu::Channel::albedo, &ink}};
            device->setMaterialMaps(maps);
        } else if (shot == 8) {
            device->setMaterialMaps({});
        }
#endif
        gpu::Lighting lights;
        lights.direction = {0, 0, 1};
        if (shot == 1)
            lights.radiance = glm::vec3(0);
        if (shot == 2) {
            lights.radiance = glm::vec3(0);
            lights.pointPosition = {-.65f, 0, .7f};
            lights.pointIntensity = glm::vec3(2);
        }
        // Cover at least one pixel at the print's depth. With the
        // normal studio resolution the full-size print is resolved.
        const float pixelRadius = 2.9f * std::tan(glm::radians(30.f)) / float(h);
        const auto print = render::Billboard::footprint({1, 1}, pixelRadius);
#ifdef RAYSYNAPSE_MATERIAL_EDITOR
        if (!author.active())
#endif
        {
            auto& film = scene.materials.at(cards.firstMaterial + 1);
            film.blend = shot == 4;
            film.base.a = shot == 4 ? .5f * print.coverage : 1.f;
        }
        const bool overlap = shot == 3 || shot == 4;
        auto& right = scene.nodes.at(cards.firstNode + 1);
        const auto center = overlap ? glm::vec3(-.65f, 0, .1f) : glm::vec3(.65f, 0, 0);
        // Keep the translucent print parallel to the image plane. The studio
        // faces -Z, so this frame must match the original unrotated print.
        right.local = shot == 4 ? render::Billboard::facing({0, 0, 1}).transform(center, print.extent)
                                : glm::translate(glm::mat4(1), center);
        scene.updateWorld();
        float fov = 60.f;
#ifdef RAYSYNAPSE_MATERIAL_EDITOR
        if (author.active())
            fov = 39.f;
#endif
        // Keep the original framing even with a site beyond double's exact
        // integer range. The host chooses how to orient the light and camera.
        world::LocalFrame site{world::Grid{4.}, {1LL << 56, 0, -3}};
        site.recenter(site.world({0, 0, 3}));
        const auto camera = site.high() + site.low();
        const auto light = render::directionalCascade(camera, lights.direction, 8.f, 256, 16.f);
        if (light.texel != .0625f || !(render::solarTransmittance(.8f).g > 0.f))
            throw std::runtime_error("Invalid lighting reference");
        const render::ViewInput input{
            .camera = {camera, {0, 0, -1}, glm::radians(fov), float(w) / float(h), .1f, 30},
            .width = w,
            .height = h};
        device->render(renderer.prepare(input, {}, finishes), lights);
    }
#ifndef __EMSCRIPTEN__
    void capture(const fs::path& path) const { device->capture(path); }
#endif
};
} // namespace

#ifdef __EMSCRIPTEN__
#ifdef RAYSYNAPSE_MATERIAL_MAPS
extern "C" EMSCRIPTEN_KEEPALIVE int drawVersion(unsigned step) try {
    static LightingStudio studio("/", gpu::Tracing::raster, false, false,
                                 {.photometric = true, .materialMaps = true});
    studio.drawVersion(step);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
#endif
extern "C" EMSCRIPTEN_KEEPALIVE int drawStudio(unsigned shot) try {
    static Studio studio("/");
#ifdef RAYSYNAPSE_MATERIAL_EDITOR
    materials::attachEditor(&studio.author);
#endif
    studio.draw(shot);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawBend(unsigned shot, int compute) try {
    static LightingStudio studio("/", gpu::Tracing::automatic, false, compute != 0);
    studio.drawBend(shot);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawAdvanced(unsigned shot, double seconds) try {
    static LightingStudio studio("/", gpu::Tracing::automatic);
    studio.draw(shot, seconds);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
#else
int main(int argc, char** argv) try {
    const auto output = argc > 1 ? fs::path(argv[1]) : fs::current_path();
    fs::create_directories(output);
    const auto directory = fs::absolute(argv[0]).parent_path();
    const auto flag = [&](std::string_view name) {
        return argc > 2 && std::find(argv + 2, argv + argc, name) != argv + argc;
    };
    const bool software = flag("--software");
#ifdef RAYSYNAPSE_VULKAN
    if (flag("--benchmark") && (std::string_view(argv[2]) != "--benchmark" || software))
        throw std::invalid_argument("Put --benchmark immediately after OUT and omit --software");
#endif
    if (argc > 2 && std::string_view(argv[2]) == "--benchmark") {
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        if (argc != 5)
#ifdef RAYSYNAPSE_VULKAN
            throw std::invalid_argument("Expected --benchmark vulkan-raster|vulkan-ray capture|control|timing");
#else
            throw std::invalid_argument("Expected --benchmark raster|dxr capture|control|timing");
#endif
        benchmark(directory, output, argv[3], argv[4]);
        return 0;
#else
        throw std::runtime_error("Rebuild with RAYSYNAPSE_STUDIO_BENCHMARK=ON");
#endif
    }
    if (argc > 2 && std::string_view(argv[2]) == "--map-versions") {
#ifdef RAYSYNAPSE_MATERIAL_MAPS
        LightingStudio studio(directory, gpu::Tracing::raster, flag("--debug"), false,
                              {.photometric = true, .materialMaps = true}, software);
        for (unsigned step = 0; step < 5; ++step) {
            studio.drawVersion(step);
            studio.capture(output / ("version-" + std::to_string(step) + ".png"));
        }
        return 0;
#else
        throw std::runtime_error("Rebuild with RAYSYNAPSE_MATERIAL_MAPS=ON");
#endif
    }
#ifdef _WIN32
    // Exercise presentation and fence reuse independently of PNG readback.
    const std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> window(
        CreateWindowExW(0, L"STATIC", L"Colour proofs", WS_POPUP, 0, 0, 360, 240, nullptr, nullptr,
                        GetModuleHandleW(nullptr), nullptr),
        &DestroyWindow);
    if (!window)
        throw std::runtime_error("Cannot create test surface");
    {
        Studio presented(directory, window.get(), software);
        for (unsigned i = 0; i < 7; ++i)
            presented.draw(i);
    }
#endif
    {
        Studio studio(directory, nullptr, software);
        for (unsigned i = 0; i < 7; ++i) {
            studio.draw(i);
            studio.capture(output / ("frame-" + std::to_string(i) + ".png"));
        }
#ifdef RAYSYNAPSE_MATERIAL_MAPS
        for (unsigned i : {7u, 8u}) {
            studio.draw(i);
            studio.capture(output / ("frame-" + std::to_string(i) + ".png"));
        }
#endif
    }
    for (auto tracing :
         {gpu::Tracing::raster, flag("--require-rays") ? gpu::Tracing::required : gpu::Tracing::automatic}) {
        LightingStudio room(directory, tracing, flag("--debug"), false, {}, software);
        if (tracing != gpu::Tracing::raster && !room.tracing())
            break;
        const auto prefix = room.tracing() ? "ray-" : "light-";
        for (unsigned i = 0; i < LightingStudio::count; ++i) {
            room.draw(i);
            room.capture(output / (prefix + std::to_string(i) + ".png"));
        }
        for (const bool compute : {false, true}) {
            LightingStudio bending(directory, tracing, flag("--debug"), compute, {}, software);
            const auto name = std::string(compute ? "bend-compute-" : "bend-control-") + prefix;
            for (unsigned i = 0; i < LightingStudio::bendCount; ++i) {
                bending.drawBend(i);
                bending.capture(output / (name + std::to_string(i) + ".png"));
            }
        }
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
