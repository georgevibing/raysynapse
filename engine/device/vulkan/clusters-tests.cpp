// SPDX-License-Identifier: MIT
// A blue ordinary quad, a red square at full detail and a green triangle at a
// coarse cut. A backend that keeps drawing the original mesh fails even when
// both devices take the same fallback.
#include "../tests/vulkan/cluster-panel.hpp"
#include <array>
#include <cstdio>

namespace {
namespace gpu = engine::gpu;
namespace render = engine::render;
namespace clusters = render::clusters;

void check(const gpu::Config& config, const std::filesystem::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.nodes.resize(1);
    scene.nodes[0].local = glm::mat4(1);
    scene.draws.resize(1);
    scene.materials = {{.name = "panel", .base = glm::vec4(1), .unlit = true}};
    for (auto& v : scene.vertices)
        v.color = {0, 0, 1, 1};
    scene.clusters.meshes = {gpu::test::clusterPanel()};
    scene.clusters.draws = {0};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 8,
                            .occlusionCulling = false,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto prefix = "clusters-" + std::to_string(samples) + "-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting lighting{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.feedback = 0, .reflections = 0, .shadows = true};
    const auto draw = [&](const char* name, float error) {
        const auto frame = [&] { pipeline.draw(view, lighting, effects, gpu::test::PanelCut{.error = error}); };
        frame();
        for (unsigned i = 0; i < 600 && (gpu::test::clustersComing(pipeline) || pipeline.layerShown() != effects.finish.layer); ++i) {
            gpu::test::nextFrame();
            frame();
        }
        pipeline.capture(output / (prefix + name + ".png"));
        const auto g = pipeline.virtualGeometry();
        if (g.technique != gpu::GeometryTechnique::clusters || g.draws != unsigned(error > 0) ||
            !g.capacity || g.failed || g.missing || !g.error.empty() || pipeline.layerShown() != effects.finish.layer)
            throw std::runtime_error(prefix + name + " missing a cluster draw or page. " + g.reason +
                                     g.error);
    };
    draw("fine", 1);
    draw("coarse", 100);
    draw("ordinary", 0);
    scene.nodes[0].local[3].x = .6f;
    scene.updateWorld();
    draw("moved", 1);
    scene.nodes[0].local[3].x = 0;
    scene.updateWorld();
    draw("restored", 1);
    draw("repeat", 1);
    const auto g = pipeline.virtualGeometry();
    if (!g.used || !g.working || !g.clusters || !g.triangles || !pipeline.shadowStats().sunCascades)
        throw std::runtime_error("Missing cluster residency, drawing counters or shadow pages");
    // One colour for each cluster, and grey for the ordinary mesh.
    effects.finish.layer = gpu::PictureLayer::clusters;
    draw("layer-fine", 1);
    draw("layer-coarse", 100);
    draw("layer-ordinary", 0);
    effects.finish.layer = gpu::PictureLayer::finished;
    draw("layer-off", 1);
}
// An ordinary wall and two clustered surfaces that draw after the opaque
// copy. The full-detail quad and coarse triangle have different silhouettes.
struct Panels : render::ScenePolicy {
    float error = 1;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.clusters = id ? 0u : clusters::NONE;
        style.clusterError = error;
    }
};
void surfaces(const gpu::Config& config, const std::filesystem::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, 1, 1}, .unlit = true},
                       {.name = "pane", .roughness = .05f},
                       {.name = "window", .shader = 0, .parameters = {3, 0, 0, 0}, .displacement = .5f}};
    scene.materials[1].lobes.transmission = 1;
    scene.materials[2].lobes.sheenColour = glm::vec3(.2f);
    if (samples == 4) {
        // Unmatched map widths force independent sampling for this camera.
        scene.textures = {{"white", 1, 1, 1, render::Format::srgb8, {255, 255, 255, 255}},
                          {"wide", 2, 1, 1, render::Format::rgba8, {255, 255, 255, 255, 255, 255, 255, 255}}};
        scene.materials[1].lobes.specularColourMap = 0;
        scene.materials[1].lobes.specularMap = 1;
    }
    glm::mat4 transform(1);
    transform[0][0] = .6f;
    transform[1][1] = .8f;
    transform[3].z = .6f;
    transform[3].x = -.7f;
    scene.nodes[1].local = transform;
    transform[3].x = .7f;
    scene.nodes.push_back({"window", -1, transform});
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.clusters.meshes = {gpu::test::clusterPanel(false)};
    scene.clusters.draws = {clusters::NONE, 0, 0};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 8,
                            .occlusionCulling = false,
                            .shaders = {"cluster_window"},
                            .lobes = true,
                            .scatterBlur = samples == 1,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto view = gpu::test::camera(config);
    gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .direction = {0, 0, 1}, .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = true};
    const auto prefix = "clusters-" + std::to_string(samples) + "-";
    const auto draw = [&](const char* name, float error) {
        scene.updateWorld();
        const auto frame = [&] { pipeline.draw(view, light, effects, Panels{.error = error}); };
        frame();
        for (unsigned i = 0; i < 600 && gpu::test::clustersComing(pipeline); ++i) {
            gpu::test::nextFrame();
            frame();
        }
        const auto g = pipeline.virtualGeometry();
        if (g.technique != gpu::GeometryTechnique::clusters || g.draws != 2 || g.missing || g.failed ||
            !pipeline.hasLobes() || pipeline.plainLobes())
            throw std::runtime_error(prefix + name + " missing clustered panels or material lobes. " +
                                     g.reason + g.error);
        pipeline.capture(output / (prefix + name + ".png"));
    };
    effects.disableLobes = true;
    draw("opaque", 1);
    effects.disableLobes = false;
    draw("glass", 1);
    draw("triangle", 100);
    scene.materials[0].base = {0, 1, 0, 1};
    scene.materials[2].parameters.w = .5f;
    draw("shift", 1);
    scene.materials[0].base = {0, 0, 1, 1};
    scene.materials[2].parameters.w = 0;
    draw("glass-again", 1);
    if (samples == 1) {
        scene.materials[1].roughness = .8f;
        scene.materials[1].lobes = {.scatter = 1, .scatterDistance = {.075f, .018f, .005f}};
        light.ambient = glm::vec3(.8f);
        light.radiance = glm::vec3(2);
        effects.scatterBlur = false;
        draw("edge", 100);
        effects.scatterBlur = true;
        draw("skin", 100);
        if (pipeline.scatterMode() != gpu::ScatterMode::blur)
            throw std::runtime_error("Missing clustered scattering pass");
    }
}
// Two bodies of one mesh before a lit wall, each bent by joints of its own. The same joints pose their ordinary
// triangles in a compute pass, so the silhouettes and the shadows have to agree.
struct Bent : render::ScenePolicy {
    std::array<std::array<glm::mat4, 2>, 2> joints{};
    float error = .5f;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (!id)
            return;
        style.joints = joints[id - 1];
        style.clusters = error > 0 ? 0u : clusters::NONE;
        style.clusterError = style.levelError = error;
    }
};
void bodies(const gpu::Config& config, const std::filesystem::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials[1] = {.name = "body", .unlit = true};
    scene.nodes.push_back({"other body"});
    for (const unsigned body : {1u, 2u}) {
        const auto first = unsigned(scene.vertices.size());
        for (unsigned i = 0; i < 4; ++i) {
            scene.vertices.push_back(scene.vertices[i]);
            scene.vertices.back().color = {0, 0, 1, 1};
        }
        for (const auto i : {0u, 1u, 2u, 0u, 2u, 3u})
            scene.indices.push_back(first + i);
        glm::mat4 place(1);
        place[0][0] = place[1][1] = .3f;
        place[3] = {body == 1 ? -.7f : .7f, .45f, .65f, 1};
        scene.nodes[body].local = place;
    }
    scene.draws.resize(1);
    scene.draws.push_back({1, 1, 6, 6, {-2, -1, 0}, {2, 1, 0}});
    scene.draws.push_back({2, 1, 12, 6, {-2, -1, 0}, {2, 1, 0}});
    scene.deform.firstVertex = 4;
    scene.deform.firstDraw = 1;
    scene.clusters.meshes = {gpu::test::clusterPanel(true, true)};
    scene.clusters.draws = {clusters::NONE, 0, 0};
    scene.updateWorld();
    std::array<render::SkinWeights, 4> weights{};
    for (unsigned i = 0; i < weights.size(); ++i) {
        weights[i].joints[0] = i < 2 ? 0 : 1; // The last two are the upper edge.
        weights[i].weights[0] = 1;
    }
    const auto rest = std::span(scene.vertices).subspan(4);
    const std::array<render::SkinActor, 2> actors{{{rest.first(4), weights, 2, 4}, {rest.last(4), weights, 2, 8}}};
    render::Skinning setup(scene, actors, render::Skinning::Rest::scene);
    scene.poser = &setup;
    // Two bodies are too few triangles to gain from clusters.
    gpu::clusters::Worth::from = 0;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 8,
                            .occlusionCulling = false,
                            .skinning = &setup,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(.08f), .direction = {0, 1, 1}, .radiance = glm::vec3(2)};
    gpu::Effects effects{.indirect = 0, .feedback = 0, .reflections = 0, .shadows = true};
    Bent policy;
    const auto draw = [&](const char* name, float left, float right, float error) {
        for (unsigned body = 0; body < 2; ++body) {
            policy.joints[body] = {glm::mat4(1), glm::mat4(1)};
            policy.joints[body][1][3].x = body ? right : left;
            if (!setup.setPalette(body, policy.joints[body]))
                throw std::runtime_error("Could not bend a body");
        }
        policy.error = error;
        // The first frame after a change draws triangles, and the counters come some frames later.
        gpu::GeometryState g;
        const auto drawn = [&] {
            return error > 0 ? g.technique == gpu::GeometryTechnique::clusters && g.draws == 2 && g.reason.empty() && g.clusters == 4
                             : g.technique != gpu::GeometryTechnique::clusters || !g.draws;
        };
        for (unsigned i = 0; i < 600 && (i < 4 || !drawn() || pipeline.layerShown() != effects.finish.layer); ++i) {
            gpu::test::nextFrame();
            pipeline.draw(view, light, effects, policy);
            g = pipeline.virtualGeometry();
        }
        std::printf("clusters-%u-%s: %u draws, %u clusters, %u triangles %s\n", samples, name, g.draws, g.clusters, g.triangles,
                    g.reason.c_str());
        if (!drawn() || pipeline.layerShown() != effects.finish.layer)
            throw std::runtime_error(std::string(name) + " did not draw both bodies and their shadows as asked. " + g.reason);
        pipeline.capture(output / ("clusters-" + std::to_string(samples) + "-" + name + ".png"));
    };
    draw("bodies", -1, .5f, .5f);
    draw("bodies-plain", -1, .5f, 0);
    draw("bodies-again", -1, .5f, .5f);
    draw("bodies-moved", .5f, -1, .5f);
    draw("bodies-coarse", .5f, -1, 100);
    effects.finish.layer = gpu::PictureLayer::clusters;
    draw("layer-bodies", -1, .5f, .5f);
    draw("layer-bodies-plain", -1, .5f, 0);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (const auto samples : {1u, 4u}) {
        check(config, argv[2], samples);
        if (!gpu::test::blendsAlike) // Its lobes need independentBlend.
            surfaces(config, argv[2], samples);
        bodies(config, argv[2], samples);
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Cluster rendering test failed. %s\n", e.what());
    return 1;
}
