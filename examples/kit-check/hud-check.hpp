// SPDX-License-Identifier: MIT
#pragma once
// HUD quads on both players: kit-check --hud (docs/display.md). describe() lists every quad, and
// hud.mjs draws the same quads on the CPU from 256 samples a pixel and compares the pictures.
#include "baked.hpp"
#include <raysynapse/device/device.hpp>
#include <raysynapse/render/renderer.hpp>
#include <algorithm>
#include <numbers>

namespace hudcheck {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;
using gpu::Hud, gpu::HudStyle;
inline constexpr float turnOf(float degrees) { return degrees * std::numbers::pi_v<float> / 180; }

enum Picture : unsigned { marks, marksEncoded, glow, grid, gridOneLevel };

struct Check {
    struct Shot {
        std::string name;
        std::function<void(Hud&)> build;
        enum Route { window, view, forward } route = window;
    };
    std::vector<Shot> shots;
    std::filesystem::path shaders;
    bool debug;
    render::Scene scene;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<gpu::Device> device;
    static constexpr glm::vec4 white{1, 1, 1, 1}, all{0, 0, 1, 1};
    static constexpr glm::vec4 page{0, 0, width, height}, dusk{.2f, .2f, .2f, 1};
    static constexpr unsigned gridSize = 256, gridPitch = 16; // One bright texel in 16, both ways.

    // Every level holds the average of the one above. size is a power of two.
    static render::Texture picture(const char* name, unsigned size, render::Format format, bool chain,
                                   const std::function<glm::vec4(unsigned, unsigned)>& colour) {
        render::Texture t{name, size, size, 1, format, {}};
        std::vector<glm::vec4> level;
        for (unsigned y = 0; y < size; ++y)
            for (unsigned x = 0; x < size; ++x)
                level.push_back(colour(x, y));
        const auto store = [&] {
            for (const auto& c : level)
                for (int i = 0; i < 4; ++i)
                    t.bytes.push_back(std::uint8_t(std::lround(std::clamp(c[i], 0.f, 1.f) * 255)));
        };
        store();
        for (unsigned w = size; chain && w > 1; w /= 2, ++t.levels) {
            std::vector<glm::vec4> next;
            for (unsigned y = 0; y < w; y += 2)
                for (unsigned x = 0; x < w; x += 2)
                    next.push_back((level[y * w + x] + level[y * w + x + 1] + level[(y + 1) * w + x] + level[(y + 1) * w + x + 1]) / 4.f);
            level = std::move(next);
            store();
        }
        return t;
    }

    Check(const std::filesystem::path& directory, bool debugLayer) : shaders(directory), debug(debugLayer) {
        render::MeshBuilder b;
        const auto lit = b.material({.name = "Lit", .base = {.3f, .5f, .8f, 1}, .unlit = true});
        const auto other = b.material({.name = "Other", .base = {.9f, .4f, .2f, 1}, .unlit = true});
        (void)b.mesh(b.geometry(render::plane(8, 8)), lit);
        (void)b.mesh(b.geometry(render::plane(1, 1)), other, glm::translate(glm::mat4(1), glm::vec3(.6f, .3f, .1f)));
        // Four colours, so a turn the wrong way or a mirrored picture shows. A dark frame marks the edge.
        const auto quarters = [](unsigned x, unsigned y) {
            const bool right = x >= 32, low = y >= 32, frame = x < 4 || y < 4 || x >= 60 || y >= 60;
            const glm::vec4 c = right ? low ? glm::vec4(.9f, .8f, .2f, 1) : glm::vec4(.2f, .5f, .9f, 1)
                                      : low ? glm::vec4(.2f, .8f, .3f, 1) : glm::vec4(.9f, .2f, .2f, 1);
            return frame ? glm::vec4(.1f, .1f, .1f, 1) : c;
        };
        const auto soft = [](unsigned x, unsigned y) {
            const auto d = (glm::vec2(x, y) - 31.5f) / 32.f;
            const float a = std::max(0.f, 1 - glm::length(d));
            return glm::vec4(1, .6f, .25f, a * a);
        };
        const auto lines = [](unsigned x, unsigned y) {
            return x % gridPitch == 8 || y % gridPitch == 8 ? white : glm::vec4(0, 0, 0, 1);
        };
        (void)b.texture(picture("Marks", 64, render::Format::rgba8, true, quarters));
        (void)b.texture(picture("Marks sRGB", 64, render::Format::srgb8, true, quarters));
        (void)b.texture(picture("Glow", 64, render::Format::rgba8, true, soft));
        (void)b.texture(picture("Grid", gridSize, render::Format::rgba8, true, lines));
        (void)b.texture(picture("Grid, one level", gridSize, render::Format::rgba8, false, lines));
        scene = b.finish();

        // Without a style: rectangles, sprites at their own size and larger, half see-through, trimmed.
        shots.push_back({"ordinary", [](Hud& h) {
            h.rect(page, {.2f, .4f, .6f, 1});
            h.rect({20, 20, 200, 120}, {.8f, .1f, .3f, 1}).rect({60.3f, 60.7f, 220.4f, 120.2f}, {.1f, .7f, .9f, .4f});
            h.sprite(marks, {320, 20, 64, 64}).sprite(marks, {400, 20, 128, 128}, all, {1, .8f, .6f, .7f});
            h.sprite(marks, {560, 20, 96, 96}, {.25f, .25f, .5f, .5f}).sprite(marksEncoded, {680, 20, 64, 64});
            h.sprite(glow, {320, 200, 64, 64}).sprite(glow, {440, 200, 96, 96}, all, {1, 1, 1, .5f});
            h.clip({590, 210, 60, 50}).sprite(marks, {560, 200, 128, 128}).rect({600, 220, 400, 10}, {0, 0, 0, .5f}).unclip();
            h.rect({20, 320, 900, 1}, white).rect({20, 330, 1, 180}, white);
        }});
        shots.push_back({"turned", [](Hud& h) {
            const float angles[]{0, 10, 45, 90, 135, 200, 271, 359};
            for (int i = 0; i < 8; ++i) {
                const float x = 20 + 118.f * float(i), turn = turnOf(angles[i]);
                h.rect({x, 60, 100, 6}, white, {.turn = turn});                    // A needle.
                h.rect({x + 10, 170, 80, .6f}, white, {.turn = turn + .02f});     // Thinner than a pixel.
                h.sprite(marks, {x + 18, 230, 64, 64}, all, white, {.turn = turn});
                h.rect({x + 20.4f, 340.3f, 60.7f, 40.1f}, {.4f, .7f, 1, .6f}, {.turn = turn, .corner = 9});
                h.sprite(marks, {x + 5, 430, 90, 90}, {.5f, 0, .5f, .5f}, white, {.turn = -turn});
            }
        }});
        shots.push_back({"round", [](Hud& h) {
            h.rect(page, dusk);
            const float corners[]{1, 4, 12, 30, 200};
            for (int i = 0; i < 5; ++i) {
                h.rect({20 + 180.f * float(i), 20, 160, 60}, {.9f, .9f, .8f, 1}, {.corner = corners[i]});
                h.sprite(marks, {20 + 180.f * float(i), 100, 128, 128}, all, white, {.corner = corners[i]});
                h.rect({20.5f + 180.f * float(i), 250.25f, 61, 61}, {1, .5f, .2f, .5f}, {.corner = corners[i]});
            }
            h.rect({20, 340, 100, 1}, white, {.corner = .5f}).rect({140, 340, 100, .5f}, white, {.corner = 3});
        }});
        shots.push_back({"sweeps", [](Hud& h) {
            const float parts[]{.05f, .25f, .4f, .5f, .75f, .95f, 1};
            for (int i = 0; i < 7; ++i) {
                const float x = 20 + 132.f * float(i);
                h.rect({x, 20, 110, 110}, white, {.sweep = parts[i], .corner = 55});
                h.sprite(marks, {x, 150, 110, 110}, all, white, {.sweep = parts[i]});
                h.rect({x + .3f, 280.6f, 91, 61}, {.3f, .9f, .5f, .7f}, {.turn = .4f, .sweep = parts[i], .corner = 10});
            }
        }});
        shots.push_back({"added", [](Hud& h) {
            for (int i = 0; i < 4; ++i)
                h.rect({240.f * float(i), 0, 240, 540}, glm::vec4(glm::vec3(float(i) / 3), 1));
            const float adds[]{0, .5f, 1};
            for (int row = 0; row < 3; ++row)
                for (int i = 0; i < 4; ++i) {
                    const float x = 20 + 240.f * float(i), y = 20 + 170.f * float(row);
                    h.sprite(glow, {x, y, 96, 96}, all, white, {.add = adds[row]});
                    h.rect({x + 110, y, 80, 30}, {.2f, .5f, .9f, .5f}, {.add = adds[row]});
                    h.rect({x + 110, y + 50, 80, 30}, {.2f, .5f, .9f, .5f}, {.add = adds[row], .turn = .2f, .corner = 8});
                }
        }});
        const auto shapes = [](Hud& h) {
            h.sprite(marks, {80, 60, 256, 256}, all, white, {.turn = .5f});
            h.rect({400, 60, 200, 90}, {.9f, .7f, .2f, 1}, {.turn = -.7f, .corner = 20});
            h.rect({660, 60, 180, 180}, {.3f, .8f, 1, 1}, {.sweep = .7f, .corner = 90});
        };
        shots.push_back({"open", [shapes](Hud& h) { shapes(h.rect(page, dusk)); }});
        shots.push_back({"clipped", [shapes](Hud& h) {
            shapes(h.rect(page, dusk).clip({120, 100, 640, 81}));
        }});
        shots.push_back({"small", [](Hud& h) {
            const float side = float(gridSize) * .32f; // A line every 5.12 pixels.
            h.sprite(grid, {40, 40, side, side}).sprite(gridOneLevel, {240, 40, side, side});
            h.sprite(grid, {440, 40, side, side}, all, white, {.corner = 2});
        }});
        // A camera's picture on a turned, rounded screen. The upright copy is the reference.
        shots.push_back({"screen", [](Hud& h) {
            h.target(0, {40, 40, 320, 180}).target(0, {400, 40, 320, 180}, all, white, {.corner = 24});
            h.target(0, {40, 280, 320, 180}, all, white, {.turn = std::numbers::pi_v<float>});
        }, Shot::view});
        shots.push_back({"forward", [shapes](Hud& h) { shapes(h.rect(page, dusk)); }, Shot::forward});
    }

    void draw(std::size_t index) {
        const auto& shot = shots.at(index);
        Hud hud;
        shot.build(hud);
        gpu::Config c{.width = width, .height = height, .shaderDirectory = shaders, .canvas = "#view", .debug = debug, .repeatable = true};
        c.offscreenClear = {0, 0, 0, 1}; // What present() clears to.
        if (shot.route == Shot::forward) {
            pipeline.reset(); // One canvas, one owner.
            device = std::make_unique<gpu::Device>(scene, c);
            device->present(hud);
            return;
        }
        if (!pipeline) {
            device.reset();
            pipeline = std::make_unique<gpu::Pipeline>(scene, c, gpu::Quality{.photometric = true});
        }
        if (shot.route == Shot::view) {
            const gpu::RenderTarget target{320, 180};
            pipeline->setTargets({&target, 1});
            const render::ViewInput view{.camera = {{0, 0, 3}, {0, 0, -1}, .8f, 320.f / 180, .1f, 20}, .width = 320, .height = 180,
                                         .sampling = render::Sampling::single, .jitter = false};
            pipeline->renderTo(0, view, {}, {.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1});
        }
        pipeline->present(hud);
    }
#ifndef __EMSCRIPTEN__
    void capture(const std::filesystem::path& file) { pipeline ? pipeline->capture(file) : device->capture(file); }
#endif
    [[nodiscard]] std::string adapter() const { return pipeline ? pipeline->adapter() : device->adapter(); }

    std::string describe() const {
        std::ostringstream text;
        text << std::setprecision(9);
        const auto list = [&](const auto& v) {
            text << '[';
            for (int i = 0; i < v.length(); ++i)
                text << (i ? "," : "") << v[i];
            text << ']';
        };
        text << R"({"grid":{"size":)" << gridSize << R"(,"pitch":)" << gridPitch << R"(},"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"quads":{)";
        for (std::size_t i = 0; i < shots.size(); ++i) {
            Hud hud;
            shots[i].build(hud);
            text << (i ? "," : "") << '"' << shots[i].name << R"(":[)";
            bool first = true;
            for (const auto& q : hud.quads()) {
                text << (first ? "" : ",") << R"({"rect":)", first = false;
                list(q.rect), text << R"(,"uv":)", list(q.uv), text << R"(,"color":)", list(q.color), text << R"(,"bounds":)", list(q.bounds);
                text << R"(,"mode":)" << q.mode << R"(,"source":)" << q.source << R"(,"add":)" << q.add << R"(,"turn":)" << q.turn
                     << R"(,"sweep":)" << q.sweep << R"(,"corner":)" << q.corner << '}';
            }
            text << ']';
        }
        text << R"(},"textures":[)";
        for (std::size_t i = 0; i <= glow; ++i) {
            const auto& t = scene.textures[i];
            text << (i ? "," : "") << R"({"size":)" << t.width << R"(,"texels":[)";
            for (std::size_t k = 0; k < std::size_t(t.width) * t.height * 4; ++k)
                text << (k ? "," : "") << int(t.bytes[k]);
            text << "]}";
        }
        text << "]}";
        return text.str();
    }
};
} // namespace hudcheck
