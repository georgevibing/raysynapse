// SPDX-License-Identifier: MIT
#include <engine/device/device.hpp>
#include <engine/render/renderer.hpp>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#include <windows.h>
#endif

namespace render = engine::render;

render::Scene triangle() {
    render::Scene scene;
    scene.nodes = {{"triangle"}};
    scene.materials = {{"paper"}};
    scene.vertices = {
        {{-1, -1, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {1, .05f, .1f, 1}},
        {{1, -1, 0}, {0, 0, 1}, {1, 0}, {1, 0, 0, 1}, {.04f, .8f, 1, 1}},
        {{0, 1, 0}, {0, 0, 1}, {.5f, 1}, {1, 0, 0, 1}, {1, .65f, .03f, 1}},
    };
    scene.indices = {0, 1, 2};
    scene.draws = {{.node = 0, .material = 0, .firstIndex = 0, .indexCount = 3,
                    .minimum = {-1, -1, 0}, .maximum = {1, 1, 0}}};
    scene.updateWorld();
    return scene;
}

struct App {
    // Both the renderer and the device borrow the scene. Destroy the scene last.
    render::Scene scene = triangle();
    render::Renderer<> renderer{scene};
    engine::gpu::Device device;

    explicit App(const std::filesystem::path& shaders)
        : device(scene, {.width = 960, .height = 540, .shaderDirectory = shaders}) {}

    void draw() {
        const auto& frame = renderer.prepare({
            .camera = {{0, 0, 3}, {0, 0, -1}, glm::radians(60.f), 16.f / 9, .1f, 100.f},
            .width = 960,
            .height = 540,
        });
        if (frame.opaque.size() != 1)
            throw std::runtime_error("Expected one visible triangle");
        device.render(frame);
    }
};

#ifdef __EMSCRIPTEN__
// Return to the browser between polls while the pipelines compile.
extern "C" EMSCRIPTEN_KEEPALIVE const char* first_draw() {
    static std::string result;
    try {
        static App app("/shaders");
        if (app.device.compiling())
            return nullptr;
        app.draw();
        result = app.device.adapter();
    } catch (const std::exception& error) {
        result = std::string("Error: ") + error.what();
    }
    return result.c_str();
}
#else
std::filesystem::path shaderDirectory() {
    std::wstring name(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, name.data(), DWORD(name.size()));
        if (!length)
            throw std::runtime_error("Cannot locate the executable");
        if (length < name.size())
            return std::filesystem::path(name.substr(0, length)).parent_path() / "shaders";
        name.resize(name.size() * 2);
    }
}

int main(int argc, char** argv) {
    try {
        App app(shaderDirectory());
        const char* output = argc > 1 ? argv[1] : "frame.png";
        app.draw();
        app.device.capture(output);
        std::printf("D3D12 %s, one triangle saved to %s\n", app.device.adapter().c_str(), output);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "First draw failed. %s\n", error.what());
        return 1;
    }
}
#endif
