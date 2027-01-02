// SPDX-License-Identifier: MIT
// Techniques that no browser has, in one page (docs/ray-traced-shadows.md, docs/upscaling.md). A request that may
// choose must draw the nearest technique and say why. One that insists must be refused with a reason, and the next
// pipeline has to draw the same picture as if nobody had asked. techniques.mjs compares the pictures.
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>
#include <emscripten.h>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>

namespace {
using namespace raysynapse;
constexpr unsigned width = 480, height = 270;

struct Step {
    const char* name;
    bool rays = false, upscaled = false;
    gpu::Tracing tracing = gpu::Tracing::raster; // `required` is refused first. Then the step draws without it.
    gpu::UpscaleTechnique technique = gpu::UpscaleTechnique::fsr;
};
// The steps of each group must look the same. The first one asks for nothing special.
constexpr Step steps[]{
    {"maps"},
    {"shadows-required", true, false, gpu::Tracing::required},
    {"transport-required", false, false, gpu::Tracing::required},
    {"transport-automatic", false, false, gpu::Tracing::automatic},
    {"upscaled-maps", false, true},
    {"upscaled-automatic", true, true},
    {"upscaled-required", true, true, gpu::Tracing::required},
    {"provider", false, true, gpu::Tracing::raster, gpu::UpscaleTechnique::dlss},
};

struct Check {
    render::Scene scene;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::string said;

    Check() {
        render::MeshBuilder b;
        const auto white = b.material({.name = "White", .base = {.6f, .6f, .6f, 1}, .roughness = 1});
        const auto red = b.material({.name = "Red", .base = {.7f, .1f, .05f, 1}, .roughness = .6f});
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        (void)b.mesh(b.geometry(render::plane(12, 12)), white, glm::rotate(at({0, 0, 0}), -glm::half_pi<float>(), {1, 0, 0}));
        (void)b.mesh(b.geometry(render::box(1, 1.4f, .8f)), red, glm::rotate(at({-.6f, .7f, 0}), .5f, {0, 1, 0}));
        scene = b.finish();
    }
    gpu::Quality quality(const Step& step) const {
        // The shadow pages that Tracing::automatic falls back to, so that every step draws the same maps.
        gpu::Quality q{.shadowResolution = 256, .photometric = true, .shadowPages = 48, .pageSize = 256};
        q.rayShadows = step.rays;
        if (step.tracing == gpu::Tracing::automatic)
            q.tracing = step.tracing, q.shadowPages = 0;
        if (step.upscaled)
            q.upscale = gpu::Upscale{gpu::UpscaleMode::quality, step.technique};
        return q;
    }
    // Why a pipeline was refused.
    std::string refusal(const char* step, const gpu::Config& config, const gpu::Quality& q) {
        try {
            gpu::Pipeline refused(scene, config, q);
        } catch (const std::invalid_argument& e) {
            return e.what();
        }
        throw std::runtime_error(std::string(step) + " was not refused");
    }
    // 1 when the step is done, 2 while its programs are on their way.
    int draw(const Step& step, unsigned frame) {
        const gpu::Config config{.width = width, .height = height, .shaderDirectory = "/shaders", .canvas = "#view", .repeatable = true};
        static std::string refused, together;
        if (!frame) {
            pipeline.reset(); // One pipeline per window.
            refused = together = "";
            if (step.tracing == gpu::Tracing::required) {
                auto q = quality(step);
                q.tracing = gpu::Tracing::required;
                q.shadowPages = 0;
                if (step.rays) // Shadows by rays belong to raster, so the two settings already exclude each other.
                    together = refusal(step.name, config, q);
                q.rayShadows = false;
                refused = refusal(step.name, config, q);
            }
            pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality(step));
        }
        const glm::vec3 eye(1.5f, 2.6f, 5);
        const render::ViewInput view{.camera = {eye, glm::normalize(glm::vec3(-.2f, .5f, 0) - eye), .8f, float(width) / height, .1f, 60},
                                     .width = width, .height = height,
                                     .sampling = step.upscaled ? render::Sampling::temporal : render::Sampling::single,
                                     .jitter = step.upscaled, .cut = true};
        gpu::Effects effects{.extent = 6, .indirect = 0, .reflections = 0};
        effects.rayShadows.enabled = step.rays;
        pipeline->draw(view, {.ambient = glm::vec3(.1f), .direction = {.5f, 1, .3f}}, effects);
        const auto upscale = pipeline->upscaleState();
        if (step.upscaled && (upscale.preparing || upscale.heldLastPicture)) {
            said = std::string(step.name) + ": " + upscale.detail + ". Reason " + std::to_string(int(upscale.reason)) +
                   ", drawn by " + std::to_string(int(upscale.active));
            return 2;
        }
        const auto rays = pipeline->rayShadows();
        std::ostringstream text;
        text << R"({"step":")" << step.name << R"(","asked":")"
             << (step.tracing == gpu::Tracing::required ? "required" : step.tracing == gpu::Tracing::automatic || step.rays ? "automatic" : "nothing")
             << R"(","refused":")" << refused << R"(","together":")" << together << R"(","tracing":)" << int(pipeline->tracing()) << R"(,"shadows":")"
             << (pipeline->shadowTechnique() == gpu::ShadowTechnique::rayTraced ? "rays" : "maps") << R"(","raysDrawn":)" << int(rays.drawn)
             << R"(,"raysReason":")" << rays.reason << R"(","provider":)" << (step.upscaled ? int(upscale.active) : 0)
             << R"(,"providerReason":)" << (step.upscaled ? int(upscale.reason) : 0) << R"(,"providerDetail":")" << (step.upscaled ? upscale.detail : "")
             << R"(","size":[)" << upscale.width << ',' << upscale.height << "]}";
        said = text.str();
        return 1;
    }
};
std::unique_ptr<Check> check;
std::string names;
} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE const char* techniqueSteps() {
    names.clear();
    for (const auto& step : steps)
        names += (names.empty() ? "" : ",") + std::string(step.name);
    return names.c_str();
}
EMSCRIPTEN_KEEPALIVE int drawTechnique(unsigned step, unsigned frame) {
    try {
        if (!check)
            check = std::make_unique<Check>();
        return check->draw(steps[step], frame);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 0;
    }
}
EMSCRIPTEN_KEEPALIVE const char* techniqueSaid() { return check ? check->said.c_str() : ""; }
}
int main() {}
