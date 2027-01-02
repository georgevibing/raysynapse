// SPDX-License-Identifier: MIT
#include "../../passes/effect-set.hpp"
#include "recorded.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu;
using test::Recorded;
using Effects = passes::EffectSet<Recorded>;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

// The names of the effects that exist. Each says so by itself.
std::vector<std::string_view> present(const Effects& set) {
    std::vector<std::string_view> names;
    const auto ask = [&](std::string_view name, bool there) {
        if (there)
            names.push_back(name);
    };
    ask("skins", set.skins.direct()), ask("pyramid", set.farthest.ready()), ask("hidden objects", set.hiding.ready());
    ask("clusters", set.picks.ready()), ask("field", bool(set.field)), ask("host resolve", bool(set.hosted));
    ask("light points", set.lightPoints.ready(1) || set.lightPoints.ready(4)), ask("bounce", set.bounce.ready());
    ask("contacts", set.contacts.ready(1) || set.contacts.ready(4)), ask("occlusion", set.occlusion.ready());
    ask("air", set.air.ready()), ask("fog", set.fog.ready()), ask("smoke", set.volumes.ready()), ask("skin light", set.scatter.ready());
    ask("scene copy", set.sceneCopy.ready()), ask("sky", set.sky.isPanorama() || set.sky.isAtmosphere()), ask("display", set.mapping.ready());
    ask("focus", set.focus.ready()), ask("outlines", set.outlines.ready()), ask("debug shapes", set.debugShapes.ready()), ask("HUD", set.hudPass.ready());
    return names;
}

// What a game did not ask for costs no program and no memory, and one effect brings no other.
void alone() {
    Recorded gpu;
    Effects set;
    require(present(set).empty() && gpu.kernels == 0 && gpu.alive() == 0, "An effect exists before anybody asked for it");
    set.hudPass.create(gpu, 1);
    require(present(set) == std::vector<std::string_view>{"HUD"}, "The HUD brought another effect");
}

// Another raster profile brings new effects of a view. Those of the scene stay as they are.
void profiles() {
    struct Pipeline {
        passes::SceneEffects<Recorded> scene;
        std::unique_ptr<passes::ViewEffects<Recorded>> view = std::make_unique<passes::ViewEffects<Recorded>>();
    } pipeline;
    Recorded gpu;
    pipeline.scene.hiding.add(gpu, 1, false);
    pipeline.view->hudPass.create(gpu, 1);
    pipeline.view = std::make_unique<passes::ViewEffects<Recorded>>();
    require(pipeline.scene.hiding.ready() && !pipeline.view->hudPass.ready(), "Another profile lost an effect of the scene or kept one of a view");
}

// Releasing the images of one view keeps those of another. An effect that was not requested has none.
void views() {
    Recorded gpu;
    Effects set;
    set.scatter.create(gpu, 2, 1), set.focus.create(gpu, 2);
    passes::scatter::ScatterPass<Recorded> own; // What an adapter keeps beside the set.
    own.create(gpu, 2, 1);
    const auto programs = gpu.alive();
    const auto fill = [&](unsigned view) {
        set.scatter.reserve(gpu, view, {64, 40}), set.focus.prepare(gpu, view, {64, 40}), own.reserve(gpu, view, {64, 40});
    };
    fill(0);
    const auto one = gpu.alive();
    fill(1);
    passes::releaseView(1, set, own);
    require(one > programs && gpu.alive() == one, "A view that went away kept images, or took those of another");
    passes::releaseView(0, set, own);
    require(gpu.alive() == programs, "The last view kept images");
}
} // namespace

int main() try {
    alone();
    profiles();
    views();
    std::cout << "The set of effects starts empty and keeps the two lifetimes apart\n";
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
