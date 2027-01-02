// Rain, snow, dust, fog and fire through the CPU Renderer. Every number, colour,
// texture and placement below belongs to this host. On Windows, configure with
// -DWEATHER_CAPTURE=ON to also write one PNG per effect with --capture <directory>.
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/weather.hpp>
#ifdef WEATHER_CAPTURE
#include <raysynapse/device/device.hpp>
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace render = raysynapse::render;
namespace weather = render::weather;

constexpr unsigned width = 1280, height = 720;
enum Effect : std::size_t { rain, snow, dust, fire, effectCount };
constexpr unsigned farWall = 1; // Draw order in build().

struct Phase {
    const char* name;
    std::array<bool, effectCount> on;
    bool fog;
};
constexpr std::array phases{
    Phase{"rain", {true, false, false, false}, false},   Phase{"snow", {false, true, false, false}, false},
    Phase{"dust", {false, false, true, false}, false},   Phase{"fog", {false, false, false, false}, true},
    Phase{"fire", {false, false, false, true}, false},   Phase{"storm", {true, false, false, true}, true},
    Phase{"clear", {false, false, false, false}, false},
};

void expect(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

// White pixels with a soft round alpha, averaged into a full mip chain.
render::Texture softDot() {
    unsigned size = 32;
    render::Texture t{"Soft dot", size, size, 0, render::Format::srgb8, {}};
    std::vector<float> alpha(std::size_t(size) * size);
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            const glm::vec2 p = (glm::vec2(x, y) + .5f) / float(size) * 2.f - 1.f;
            const float a = std::max(0.f, 1 - glm::dot(p, p));
            alpha[y * size + x] = a * a;
        }
    for (;;) {
        ++t.levels;
        for (unsigned i = 0; i < size * size; ++i) {
            t.bytes.insert(t.bytes.end(), 3, std::uint8_t{255});
            t.bytes.push_back(static_cast<std::uint8_t>(alpha[i] * 255 + .5f));
        }
        if (size == 1)
            return t;
        const unsigned next = size / 2;
        for (unsigned y = 0; y < next; ++y)
            for (unsigned x = 0; x < next; ++x) {
                const unsigned i = 2 * (y * size + x);
                alpha[y * next + x] =
                    .25f * (alpha[i] + alpha[i + 1] + alpha[i + size] + alpha[i + size + 1]);
            }
        size = next;
    }
}

struct Stock {
    render::Scene scene;
    std::array<weather::Layer, effectCount> layers;
};

Stock build() {
    render::MeshBuilder b;
    const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
    const auto stone = b.material({.name = "Stone", .base = {.32f, .34f, .36f, 1}, .roughness = .9f});
    const auto wood = b.material({.name = "Wood", .base = {.35f, .2f, .1f, 1}, .roughness = .8f});
    b.mesh(render::box(60, .2f, 60), stone, at({0, -.1f, -10}));
    b.mesh(render::box(14, 5, .5f), stone, at({0, 2.5f, -24})); // Draw farWall.
    b.mesh(render::box(1, 2, 1), wood, at({-4, 1, -3}));
    b.mesh(render::box(3, .1f, 3), wood, at({0, 3.05f, 0})); // Canopy over the fire.

    // Unlit blended sprites take their colour from the vertices.
    const auto dot = b.texture(softDot());
    const auto sprite = b.material({.name = "Sprite", .blend = true, .unlit = true}, {.albedo = dot});
    const auto flame = b.material({.name = "Flame", .blend = true, .unlit = true}, {.albedo = dot});
    const auto root = b.group(glm::mat4(1), {}, "Weather");
    const auto n = root.index(), s = sprite.index();
    return {b.finish(), {{{n, s, 4000}, {n, s, 2500}, {n, s, 800}, {n, flame.index(), 300}}}};
}

weather::Field rainSpec() {
    weather::Field f;
    f.count = 4000;
    f.halfExtent = {9, 6, 9};
    f.velocity = {0, -9, 0};
    f.velocityJitter = {.2f, 1, .2f};
    f.wind = {1.5f, 0, .4f};
    f.minLifetime = 1;
    f.maxLifetime = 2;
    f.size = {.012f, .05f};
    f.facing = weather::Facing::streak;
    f.streakSeconds = .035f;
    f.color = {.6f, .7f, .85f, .5f};
    f.fade = {.05f, .05f, .15f};
    f.seed = 11;
    return f;
}

weather::Field snowSpec() {
    weather::Field f;
    f.count = 2500;
    f.halfExtent = {8, 5, 8};
    f.velocity = {.2f, -1, 0};
    f.velocityJitter = {.2f, .3f, .2f};
    f.sway = .25f;
    f.swayFrequency = .4f;
    f.minLifetime = 6;
    f.maxLifetime = 10;
    f.size = {.05f, .05f};
    f.sizeVariation = .4f;
    f.color = {.95f, .97f, 1, .9f};
    f.fade = {.1f, .1f, .15f};
    f.seed = 12;
    return f;
}

weather::Field dustSpec() {
    weather::Field f;
    f.count = 800;
    f.halfExtent = {7, 3, 7};
    f.velocity = {.8f, .05f, 0};
    f.velocityJitter = {.3f, .1f, .3f};
    f.sway = .4f;
    f.swayFrequency = .15f;
    f.minLifetime = 5;
    f.maxLifetime = 9;
    f.size = {.3f, .3f};
    f.sizeVariation = .5f;
    f.color = {.6f, .45f, .28f, .16f};
    f.fade = {.3f, .3f, .2f};
    f.seed = 13;
    return f;
}

weather::Plume fireSpec() {
    weather::Plume p;
    p.count = 300;
    p.origin = {0, .05f, 0};
    p.radius = .35f;
    p.minSpeed = .5f;
    p.maxSpeed = 1.2f;
    p.spread = .12f;
    p.taper = .7f;
    p.buoyancy = 2.5f;
    p.drag = 1.4f;
    p.wind = {.25f, 0, 0};
    p.turbulence = .1f;
    p.turbulenceFrequency = 1.5f;
    p.minLifetime = .6f;
    p.maxLifetime = 1.2f;
    p.keys[0] = {0, {1, .85f, .45f, 0}, .18f};
    p.keys[1] = {.12f, {1, .65f, .2f, .6f}, .38f};
    p.keys[2] = {.55f, {1, .25f, .04f, .4f}, .3f};
    p.keys[3] = {1, {.3f, .03f, .01f, 0}, .1f};
    p.keyCount = 4;
    p.sizeVariation = .3f;
    p.flicker = .25f;
    p.flickerFrequency = 7;
    p.seed = 14;
    return p;
}

class Demo {
  public:
    Demo() : stock(build()), stage(weather::Stage::attach(stock.scene, stock.layers)), renderer(stock.scene) {
        sprites.reserve(4000); // The largest spec. Later frames reuse this storage.
        stage.setBrightness(fire, 3);
        fog.color = {.28f, .32f, .38f};
        fog.density = .06f;
    }
    Demo(const Demo&) = delete;
    Demo& operator=(const Demo&) = delete;

    // Pass pixelFog when a depth-aware shader applies the fog instead.
    const render::FramePacket<>& prepare(double seconds, const Phase& phase, bool pixelFog = false) {
        const auto t = static_cast<float>(seconds);
        const glm::vec3 eye{1.5f * std::sin(.3f * t), 1.7f, 7};
        const render::ViewInput input{.camera = {eye, glm::normalize(glm::vec3(0, 1.3f, 0) - eye),
                                                 glm::radians(55.f), float(width) / float(height), .1f,
                                                 100.f},
                                      .width = width,
                                      .height = height,
                                      .time = t};
        const auto view = weather::View::from(input.camera);
        const weather::Fog* active = phase.fog && !pixelFog ? &fog : nullptr;
        // Keep precipitation out of the space below the canopy.
        const std::array dry{weather::Box{{-1.5f, 0, -1.5f}, {1.5f, 3, 1.5f}}};

        light = {};
        for (std::size_t i = 0; i < effectCount; ++i) {
            if (stage.enabled(i) != phase.on[i])
                stage.enable(stock.scene, i, phase.on[i]);
            if (!phase.on[i])
                continue;
            sprites.clear();
            if (i == fire) {
                weather::evaluate(flames, seconds, sprites);
                light = weather::glow(sprites, flames.count);
            } else {
                weather::evaluate(fields[i], seconds, eye, sprites, dry);
            }
            stage.write(stock.scene, i, sprites, view, {active, i == fire ? 0.f : .8f});
        }
        stage.publish(stock.scene);
        return renderer.prepare(input, {}, weather::Policy<>(stock.scene, active, &stage));
    }

    std::vector<render::Vertex> quads(std::size_t layer) const {
        const auto first = stock.scene.vertices.begin() + stage.firstVertex(layer);
        return {first, first + std::size_t(stage.used(layer)) * 4};
    }

    Stock stock;
    weather::Stage stage;
    render::Renderer<> renderer;
    std::array<weather::Field, 3> fields{rainSpec(), snowSpec(), dustSpec()};
    weather::Plume flames = fireSpec();
    weather::Fog fog;
    weather::Glow light;
    std::vector<weather::Sprite> sprites;
};

// The transparent queue must hold exactly the layers that are switched on.
void checkLayers(const Demo& demo, const render::FramePacket<>& packet, const Phase& phase) {
    for (std::size_t layer = 0; layer < effectCount; ++layer) {
        const bool drawn =
            std::ranges::find(packet.transparent, demo.stage.draw(layer)) != packet.transparent.end();
        expect(drawn == phase.on[layer], "A layer does not match its switch");
        expect(demo.stage.last(layer).dropped == 0, "A layer needs more capacity");
    }
}

void run() {
    Demo demo;
    const auto* vertices = demo.stock.scene.vertices.data();
    const auto* sprites = demo.sprites.data();
    const glm::vec4 wall = demo.stock.scene.materials[demo.stock.scene.draws[farWall].material].base;
    constexpr unsigned framesPerPhase = 120;
    unsigned frame = 0;
    for (const auto& phase : phases) {
        for (unsigned i = 0; i < framesPerPhase; ++i, ++frame) {
            const auto& packet = demo.prepare(frame / 60.0, phase);
            checkLayers(demo, packet, phase);
            expect((packet.instances[farWall].base.r < wall.r) == phase.fog, "Fog does not match its switch");
            if (i + 1 == framesPerPhase) {
                std::cout << phase.name << ": " << packet.opaque.size() << " opaque, "
                          << packet.transparent.size() << " weather draws, quads";
                for (std::size_t layer = 0; layer < effectCount; ++layer)
                    std::cout << ' ' << demo.stage.used(layer);
                std::cout << ", wall base " << packet.instances[farWall].base.r << ", glow "
                          << demo.light.intensity << '\n';
            }
        }
    }
    expect(vertices == demo.stock.scene.vertices.data() && sprites == demo.sprites.data(),
           "Per-frame storage was reallocated");

    // Any timestamp can be drawn again, in any order.
    const auto& storm = phases[5];
    demo.prepare(1.25, storm);
    const auto wet = demo.quads(rain), hot = demo.quads(fire);
    demo.prepare(40, storm);
    demo.prepare(1.25, storm);
    const auto equal = [](const auto& a, const auto& b) {
        return !a.empty() && a.size() == b.size() &&
               !std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0]));
    };
    expect(equal(wet, demo.quads(rain)) && equal(hot, demo.quads(fire)), "Replay changed the quads");
    std::cout << frame << " frames, storage reused, replay identical\n";
}

#ifdef WEATHER_CAPTURE
namespace fs = std::filesystem;

// The build stages shaders beside the executable. argv[0] may lack its folder.
fs::path executableFolder() {
    std::wstring name(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
        expect(length != 0, "Cannot locate the executable");
        if (length < name.size()) {
            name.resize(length);
            return fs::path(name).parent_path();
        }
        name.resize(name.size() * 2);
    }
}

// Lighting::clear is display encoded. Mirror toDisplay in display.slang so the
// background meets fully fogged geometry.
glm::vec4 background(glm::vec3 radiance, float exposure) {
    const auto encode = [](float x) {
        const float m = x / (1 + x);
        return m <= .0031308f ? 12.92f * m : 1.055f * std::pow(m, 1 / 2.4f) - .055f;
    };
    const glm::vec3 c = radiance * exposure;
    return {encode(c.x), encode(c.y), encode(c.z), 1};
}

std::vector<char> readImage(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::vector<char> bytes{std::istreambuf_iterator<char>(file), {}};
    expect(!bytes.empty(), "A capture is missing or empty");
    return bytes;
}

// The forward device fogs each pixel by its distance, so CPU fog stays off.
void capture(const fs::path& directory) {
    namespace gpu = raysynapse::gpu;
    // Never mix with earlier captures. A failed run could leave old files that look new.
    if (fs::exists(directory) && (!fs::is_directory(directory) || !fs::is_empty(directory)))
        throw std::invalid_argument("--capture needs a new or empty directory, received " +
                                    directory.string());
    Demo demo;
    gpu::Device device(demo.stock.scene,
                       {.width = width, .height = height, .shaderDirectory = executableFolder() / "shaders"});
    std::cout << "Adapter: " << device.adapter() << '\n';
    fs::create_directories(directory);
    std::vector<std::vector<char>> images;
    for (const auto& phase : phases) {
        const auto& packet = demo.prepare(4, phase, true);
        checkLayers(demo, packet, phase);
        gpu::Lighting lighting;
        lighting.ambient = glm::vec3(.25f);
        lighting.radiance = glm::vec3(.6f);
        if (phase.on[fire]) {
            lighting.pointPosition = demo.light.position;
            lighting.pointIntensity = glm::vec3(40, 18, 6) * demo.light.intensity;
        }
        if (phase.fog) {
            lighting.fogColor = demo.fog.color;
            lighting.fogDensity = demo.fog.density;
            lighting.clear = background(lighting.fogColor, lighting.exposure);
        }
        device.render(packet, lighting);
        const auto path = directory / (std::string(phase.name) + ".png");
        device.capture(path);
        // Every phase uses the same camera and time, so equal files mean an effect did not draw.
        auto image = readImage(path);
        if (std::ranges::find(images, image) != images.end())
            throw std::runtime_error(std::string(phase.name) + " looks the same as an earlier capture");
        images.push_back(std::move(image));
        std::cout << "Wrote " << path.string() << '\n';
    }
    std::cout << images.size() << " distinct captures\n";
}
#endif
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            run();
            return 0;
        }
        if (argc != 3 || std::string_view(argv[1]) != "--capture" || !*argv[2] ||
            std::string_view(argv[2]).starts_with("--"))
            throw std::invalid_argument("Usage: weather [--capture <directory>]");
#ifdef WEATHER_CAPTURE
        capture(argv[2]);
        return 0;
#else
        throw std::invalid_argument(
            "--capture needs a Windows build configured with -DWEATHER_CAPTURE=ON, see docs/weather.md");
#endif
    } catch (const std::exception& e) {
        std::cerr << "weather: " << e.what() << '\n';
        return 1;
    }
}
