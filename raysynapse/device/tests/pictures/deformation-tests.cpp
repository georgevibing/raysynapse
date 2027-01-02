// SPDX-License-Identifier: MIT
// Bend and weighted skinning must place the same four vertices at the same
// coordinates as a CPU reference, leaving a separate static mesh untouched.
#include "test-scene.hpp"
#include "../../../render/bend.hpp"
#include "../../../render/skinning.hpp"
#include <array>
#include <cstdio>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

render::Scene cards() {
    auto scene = gpu::test::receiverAndBlocker();
    const auto rest = scene.vertices;
    scene.vertices.insert(scene.vertices.end(), rest.begin(), rest.end());
    scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
    scene.draws[1].firstIndex = 6;
    scene.draws[1].maximum.x = 1.5f;
    scene.materials[0].unlit = scene.materials[1].unlit = true;
    for (unsigned i = 0; i < 2; ++i) {
        auto& world = scene.nodes[i].local;
        world = glm::mat4(glm::mat3(i ? .75f : .45f));
        world[3].x = i ? .45f : -1.05f;
    }
    scene.updateWorld();
    return scene;
}

// Two actors use the very same weight span, but only the lower edge gets a
// translated joint. A missing palette offset moves both edges.
void weights(const gpu::Config& config, const fs::path& output, const std::string& profile, size_t width,
             bool direct, bool repeated = false) {
    using Skin = render::Skinning;
    auto scene = cards();
    scene.deform.firstVertex = 4;
    scene.deform.firstDraw = 1;
    if (repeated) {
        // Identical blocks start with the upper edge. Drawing rows [2,6)
        // clips both blocks, using the lower edge of the first actor and
        // the upper edge of the second, each with a separate palette.
        const std::array block{scene.vertices[6], scene.vertices[7], scene.vertices[4], scene.vertices[5]};
        scene.vertices.resize(4);
        for (int i = 0; i < 2; ++i)
            scene.vertices.insert(scene.vertices.end(), block.begin(), block.end());
        for (auto& index : std::span(scene.indices).subspan(6))
            index += 2;
    }
    const auto tail = std::span(scene.vertices).subspan(4);
    const auto count = repeated ? 4u : 2u;
    std::array<render::SkinWeights, 4> storageRows{};
    const auto rows = std::span(storageRows).first(count);
    for (auto& row : rows) {
        row.joints = {0, 1, 0, 1, 0, 1, 0, 1};
        if (width == 32)
            row.weights = {.5f, .25f, 0, .125f, 0, 0, 0, .125f};
        else
            row.weights = {.5f, .125f, 0, .125f, 0, .125f, 0, .125f};
    }
    const std::array<render::SkinActor, 2> actors{{
        {tail.first(count), rows, 2, 4},
        {tail.last(count), rows, 2, 4 + count},
    }};
    const bool fixed = width == 64 || repeated;
    Skin setup(scene, actors, fixed ? Skin::Rest::fixedScene : Skin::Rest::scene,
               direct ? Skin::Output::scene : Skin::Output::separate,
               width == 64 ? Skin::Weights::shared : Skin::Weights::compact);
    if (!setup.sharedWeights() || setup.weightRows() != count || setup.weightStride() != width ||
        setup.restRows() != (repeated ? count : setup.vertices()))
        throw std::runtime_error("Wrong skin influence fixture");
    scene.poser = &setup;
    gpu::Pipeline pipeline(
        scene, config,
        {.shadowResolution = 128,
         .photometric = true,
         .skinning = &setup,
         .temporalScale = width == 48 ? gpu::TemporalScale::native : gpu::TemporalScale::off});
    // 256 bytes meets the storage binding alignment of every Vulkan 1.1 device.
    if (pipeline.directSkinning() != direct)
        throw std::runtime_error(profile + " skin destination was not selected");
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* frame) {
        pipeline.draw(view, light, effects);
        pipeline.capture(output / ("deform-" + profile + "-" + frame + ".png"));
    };
    draw("rest");
    const auto storage = pipeline.edit({});
#ifdef __EMSCRIPTEN__
    // A browser keeps one row for each vertex, see docs/skinning.md.
    const auto rests = setup.vertices(), influences = rests;
#else
    const auto rests = setup.restRows(), influences = setup.weightRows();
#endif
    const auto skinBytes = (rests + (direct ? 0 : setup.vertices())) * sizeof(render::Vertex) + influences * width;
    if (storage.skinning != skinBytes || storage.uploaded || storage.grew)
        throw std::runtime_error(profile + " unexpected skin storage after empty edit");
    if (direct) {
        const render::SceneEdit::Range overlap{3, 2};
        try {
            (void)pipeline.edit({.vertices = {&overlap, 1}});
            throw std::runtime_error("Accepted a write into the owned skin tail");
        } catch (const std::invalid_argument&) {
        }
    }
    if (!setup.writePalette(0, [](std::span<glm::mat4> pose) {
            pose[0] = pose[1] = glm::mat4(1);
            pose[1][3].x = 1;
            return true;
        }))
        throw std::runtime_error("Could not move the lower edge");
    const auto revision = setup.revision();
    if (setup.writePalette(0,
                           [](std::span<glm::mat4> pose) {
                               pose[1][3].x = 0;
                               return false;
                           }) ||
        setup.revision() != revision)
        throw std::runtime_error("Rejected skin palette changed the actor");
    draw("moved");
    if (repeated) {
        // The shifted actor must also select its own prior palette.
        effects.finish.layer = gpu::PictureLayer::motion;
        pipeline.draw(view, light, effects);
        draw("hold");
    }
    if (fixed)
        return;

    // Change only the rest positions. Prior palette rows alone would show no
    // motion. A retained pose shows a 24-pixel return trip at the lower edge.
    effects.finish.layer = gpu::PictureLayer::motion;
    pipeline.draw(view, light, effects);
    std::array shape{tail[0], tail[1]};
    for (auto& v : shape)
        v.position.x -= .5f;
    if (!setup.reshape(0, shape))
        throw std::runtime_error("Could not reshape the lower edge");
    draw("motion");
    draw("hold");
}

// Views of one window frame share a pose. A window that is lost before the
// queue accepts it ends the frame, so the next target must pose again.
void sharedPose(const gpu::Config& config, const fs::path& output, bool lose) {
    struct Refused {};
    struct Panel final : gpu::LastPass {
        bool refuse = false;
        void draw(const Frame&) override {
            if (refuse)
                throw Refused{};
        }
    } panel;
    auto scene = cards();
    scene.deform.firstVertex = 4;
    scene.deform.firstDraw = 1;
    std::array<render::SkinWeights, 4> weights{};
    for (unsigned i = 0; i < weights.size(); ++i) {
        weights[i].joints[0] = i < 2 ? 1 : 0; // The first two are the lower edge.
        weights[i].weights[0] = 1;
    }
    const render::SkinActor actor{std::span(scene.vertices).subspan(4), weights, 2, 4};
    render::Skinning setup(scene, std::span(&actor, 1), render::Skinning::Rest::scene);
    scene.poser = &setup;
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true, .skinning = &setup});
    const gpu::RenderTarget feed{config.width, config.height};
    pipeline.setTargets({&feed, 1});
    gpu::Hud hud;
    hud.target(0, {0, 0, config.width, config.height});
    pipeline.setHud(hud);
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    effects.lastPass = &panel;
    const auto move = [&](float lower) {
        std::array pose{glm::mat4(1), glm::mat4(1)};
        pose[1][3].x = lower;
        if (!setup.setPalette(0, pose))
            throw std::runtime_error("Could not move the shared pose");
        pipeline.renderTo(0, view, light, effects);
    };
    const auto show = [&](const char* name) {
        gpu::FrameStats::Totals stats{};
        pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &stats);
        if (stats.views != 1)
            throw std::runtime_error("The window did not show its target");
        pipeline.capture(output / (std::string("deform-feed-") + name + ".png"));
    };
    if (lose) {
        move(0);
        show("rest");
        move(.25f);
        panel.refuse = true;
        try {
            pipeline.draw(view, light, effects);
            throw std::runtime_error("Accepted a refused window");
        } catch (const Refused&) {
        }
        panel.refuse = false;
    }
    move(.5f);
    show(lose ? "after-loss" : "moved");
}

void check(const gpu::Config& config, const fs::path& output) {
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](gpu::Pipeline& pipeline, const char* name, const render::Bend* pose = nullptr) {
        pipeline.draw(view, light, effects, render::ScenePolicy{}, pose);
        pipeline.capture(output / (std::string("deform-") + name + ".png"));
    };
    // Both endpoints reach full deflection. Only the bottom edge shifts
    // right, by half a local unit. The reference does no GPU deformation.
    const render::Bend rest{.pivotScale = {0, 0, 0, .75f}, .reach = {2, -2, 0, 0}};
    auto shifted = rest;
    shifted.bottom.y = .5f;
    {
        auto reference = cards();
        for (auto& vertex : std::span(reference.vertices).subspan(4))
            vertex.position = shifted.point(vertex.position);
        gpu::Pipeline pipeline(reference, config, {.shadowResolution = 128, .photometric = true});
        if (pipeline.directSkinning())
            throw std::runtime_error("Unexpected GPU skin on a static scene");
        draw(pipeline, "reference");
    }
    auto scene = cards();
    scene.deform.firstVertex = 4;
    scene.deform.firstDraw = 1;
    {
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128, .computeBend = true, .photometric = true});
        std::printf("Compute bend on %s\n", pipeline.adapter().c_str());
        draw(pipeline, "bend-rest", &rest);
        try {
            pipeline.draw(view, light, effects);
            throw std::runtime_error("Accepted a missing bend field");
        } catch (const std::invalid_argument&) {
        }
        draw(pipeline, "bend-moved", &shifted);
        draw(pipeline, "bend-reset", &rest);
    }
    // The bend belongs to the construction of a pipeline, which then asks for a field with every view.
    for (const bool bent : {false, true}) {
        gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .computeBend = bent, .photometric = true});
        draw(pipeline, bent ? "bend-again" : "bend-off", bent ? &shifted : nullptr);
    }
    std::puts("State bend on deform-bend-moved, off deform-bend-off, again deform-bend-again");
    {
        std::array<render::SkinWeights, 4> weights{};
        for (unsigned i = 0; i < weights.size(); ++i) {
            weights[i].joints[1] = 1;
            weights[i].weights[0] = i < 2 ? .5f : 1.f;
            weights[i].weights[1] = i < 2 ? .5f : 0.f;
        }
        const render::SkinActor actor{std::span(scene.vertices).subspan(4), weights, 2, 4};
        render::Skinning setup(scene, std::span(&actor, 1), render::Skinning::Rest::scene);
        std::array pose{glm::mat4(1), glm::mat4(1)};
        if (!setup.setPalette(0, pose))
            throw std::runtime_error("Could not initialise joint palette");
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128, .photometric = true, .skinning = &setup});
        std::printf("Compute skinning on %s\n", pipeline.adapter().c_str());
        draw(pipeline, "skin-rest");
        pose[1][3].x = 1;
        if (!setup.setPalette(0, pose) || setup.setPalette(0, std::span(pose).first(1)))
            throw std::runtime_error("Failed palette validation");
        draw(pipeline, "skin-moved");
        // The actor is outside every view, so no pose is written for it.
        scene.nodes[1].visible = false;
        scene.updateWorld();
        draw(pipeline, "skin-off");
        scene.nodes[1].visible = true;
        scene.updateWorld();
        draw(pipeline, "skin-again");
        std::puts("State skinning on deform-skin-moved, off deform-skin-off, again deform-skin-again");
        pose[1][3].x = 0;
        if (!setup.setPalette(0, pose) || !setup.restart(0))
            throw std::runtime_error("Could not restart skinned actor");
        draw(pipeline, "skin-reset");
    }
    weights(config, output, "four", 32, true);
    weights(config, output, "pairs", 48, true);
    weights(config, output, "shared", 64, true);
    weights(config, output, "copy", 32, false);
    weights(config, output, "repeated", 32, true, true);
    sharedPose(config, output, false);
    sharedPose(config, output, true);
}
} // namespace

int main(int argc, char** argv) try {
    auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    config.width = 288;
    config.height = 192;
    check(config, argv[2]);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Deformation test failed. %s\n", error.what());
    return 1;
}
