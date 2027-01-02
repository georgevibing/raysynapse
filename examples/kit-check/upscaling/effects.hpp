#pragma once
// One small scene per effect, drawn with upscaling and without: diagnostic.mjs --part effects --effect <name>.
// Each group has a file of its own. A scene changes the starter's world, its quality or its frame, never the engine.
#include "host/world.hpp"
#include <raysynapse/device/pipeline.hpp>
#include <vector>

struct EffectFrame {
    unsigned frame; // 1 to 40. The camera turns slowly, time runs with 60 frames per second.
    raysynapse::render::ViewInput& view;
    raysynapse::gpu::Lighting& light;
    raysynapse::gpu::Effects& effects;
    raysynapse::gpu::Pipeline& pipeline;
    host::World& world;
};
struct EffectScene {
    const char* name;
    void (*quality)(raysynapse::gpu::Quality&) = nullptr;  // Before the Pipeline is made.
    void (*build)(host::World&) = nullptr;              // Materials and objects, also before.
    void (*ready)(raysynapse::gpu::Pipeline&, host::World&) = nullptr; // Once, after it is made.
    void (*frame)(EffectFrame&) = nullptr;              // Before each draw.
    const char* fallback = nullptr; // A reason of UpscaleState where FSR cannot draw this effect. Else FSR has to draw it.
};
#include "effects-air.hpp"
#include "effects-blend.hpp"
#include "effects-finish.hpp"

inline const std::vector<EffectScene>& effectScenes() {
    static const auto all = [] {
        std::vector<EffectScene> scenes;
        for (const auto& group : {airEffects(), blendEffects(), finishEffects()})
            scenes.insert(scenes.end(), group.begin(), group.end());
        return scenes;
    }();
    return all;
}
