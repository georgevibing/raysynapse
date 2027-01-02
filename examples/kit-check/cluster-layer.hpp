// SPDX-License-Identifier: MIT
#pragma once
// PictureLayer::clusters on both players: kit-check --cluster-layer (docs/picture-layers.md). Draws a bumpy ring
// from clusters over a triangle plate from far, a second frame from the same still camera, much closer so clusters
// split, and once with virtual geometry off so the ring draws neutral grey. cluster-layer.mjs checks the pictures.
#include "baked.hpp"

#include <raysynapse/stage/stage.hpp>
#include <fstream>

namespace clusterlayercheck {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;

struct Check {
    struct Shot {
        std::string name;
        glm::vec3 eye, aim;
        bool clusters = true;
        bool fresh = false; // Rebuild the pipeline before this shot.
        std::string state = "null";
    };
    std::vector<Shot> shots;
    std::filesystem::path shaders, models;
    bool debug;
    std::string canvas;
    materials::Environment light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    std::unique_ptr<stage::Stage> place;
    std::unique_ptr<gpu::Pipeline> pipeline;

    stage::Model load(const char* name) {
        std::ifstream file(models / (std::string(name) + ".pack"), std::ios::binary);
        const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
        return place->load(std::as_bytes(std::span(bytes)), name);
    }
    void open(bool withClusters) {
        pipeline = nullptr;
        place = std::make_unique<stage::Stage>();
        const auto plate = load("plate");
        (void)place->spawn(plate);
        const auto ring = load("ring");
        place->materials(ring)[0].base = {.5f, .3f, .2f, 1};
        (void)place->spawn(ring, glm::rotate(glm::translate(glm::mat4(1), {0, .85f, 0}), .55f, {1, 0, 0}));
        place->detail(1.f);
        place->update(0);
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        q.sunCascades = 3, q.pageSize = 512, q.sunDistance = 40;
        q.virtualGeometry = withClusters ? 256 : 0;
        pipeline = std::make_unique<gpu::Pipeline>(
            place->scene(), gpu::Config{.width = width, .height = height, .shaderDirectory = shaders, .canvas = canvas.c_str(), .debug = debug, .repeatable = true}, q);
    }
    Check(std::filesystem::path programs, std::filesystem::path folder, bool debugLayer, std::string selector = "#view")
        : shaders(std::move(programs)), models(std::move(folder)), debug(debugLayer), canvas(std::move(selector)) {
        const glm::vec3 farEye{0, 2.6f, 7.6f}, farAim{0, .85f, 0};
        const glm::vec3 nearEye{0, 1.35f, 2.2f}, nearAim{0, .8f, 0};
        shots = {
            {"far-a", farEye, farAim, true, true},
            {"far-b", farEye, farAim, true, false},
            {"near", nearEye, nearAim, true, false},
            {"triangles", nearEye, nearAim, false, true},
        };
    }
    int step = 0;
    bool draw(std::size_t index) {
        auto& s = shots.at(index);
        if (!step && (s.fresh || !pipeline))
            open(s.clusters);
        gpu::Lighting l;
        l.direction = glm::normalize(glm::vec3(.45f, .62f, .35f));
        l.radiance = {3.4f, 3.1f, 2.7f};
        l.ambient = glm::vec3(0);
        l.clear = {.42f, .48f, .58f, 1};
        gpu::Effects e;
        e.extent = 40;
        e.indirect = e.bounceRadius = e.reflections = 0;
        e.samples = 1;
        e.finish.layer = gpu::PictureLayer::clusters;
        render::ViewInput view{.camera = {s.eye, glm::normalize(s.aim - s.eye), .8f, float(width) / height, .05f, 200},
                               .width = width, .height = height, .time = 1.f, .sampling = render::Sampling::single};
        // Two frames on a fresh view or camera cut so the graphics card has picked and drawn its clusters.
        const int steps = s.name == "far-b" ? 1 : 2;
        view.cut = s.name != "far-b" && step == 0;
        pipeline->draw(view, l, e, place->policy());
        if (++step < steps)
            return true; // Let the browser deliver the buffer allocation results before the next draw.
        step = 0;
        const auto state = pipeline->virtualGeometry();
        std::ostringstream text;
        text << R"({"technique":")" << (state.technique == gpu::GeometryTechnique::clusters ? "clusters" : state.technique == gpu::GeometryTechnique::levels ? "levels" : "off")
             << R"(","reason":")" << state.reason << R"(","draws":)" << state.draws
             << R"(,"layer":")" << gpu::pictureLayerName(pipeline->layerShown()) << R"("})";
        s.state = text.str();
        return false;
    }
    [[nodiscard]] std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"states":{)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << "\":" << shots[i].state;
        text << "}}";
        return text.str();
    }
};
} // namespace clusterlayercheck
