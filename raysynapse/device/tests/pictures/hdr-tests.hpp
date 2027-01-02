// SPDX-License-Identifier: MIT
#pragma once
#include "test-scene.hpp"
#include <cstdio>
#include <string>

namespace raysynapse::gpu::test {
// The unlit grey receiver and emissive card at the end of the output fixture
// make the transfer curve measurable without a monitor or an exposure meter.
inline void checkHdr(Pipeline& pipeline, const Config& config, const std::filesystem::path& output) {
    auto view = camera(config);
    view.cut = true;
    Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto save = [&](const char* name, bool linear = false) {
        const auto stem = std::string("output-hdr-") + name;
        pipeline.capture(output / (stem + ".png"));
        if (linear)
            pipeline.capture(output / (stem + ".pfm"));
    };
    const auto draw = [&](const char* name, bool linear = false) {
        pipeline.draw(view, {}, effects);
        save(name, linear);
    };
    const auto checkSdr = [&](bool requested) {
        const auto state = pipeline.output();
        if (state.hdr || state.paperWhite || state.peak || state.reason.empty() == requested)
            throw std::runtime_error("Expected SDR and a reason only for an unavailable HDR display");
    };
    const auto force = [&](float white) {
        pipeline.setOutput({.hdr = Hdr::always, .paperWhite = white, .peak = white * 5});
        const auto state = pipeline.output();
        if (!state.hdr || state.paperWhite != white || state.peak != white * 5 || !state.reason.empty() ||
            state.format.empty())
            throw std::runtime_error("Expected HDR with the requested paper white and peak");
        std::printf("Forced %s, paper white %.0f, peak %.0f nits\n", state.format.c_str(), state.paperWhite,
                    state.peak);
    };
    checkSdr(false);
    pipeline.setOutput({.hdr = Hdr::available});
    checkSdr(true);
    draw("fallback");
    force(160);
    draw("scene", true);
    try {
        pipeline.setOutput({.hdr = Hdr::always, .paperWhite = 160, .peak = 120});
        throw std::runtime_error("Accepted a peak below paper white");
    } catch (const std::invalid_argument&) {
        save("rejected");
    }
    effects.finish = {.focusDistance = 3, .defocus = 24};
    draw("focus", true);
    if (pipeline.focusBlur() != FocusTechnique::layered)
        throw std::runtime_error("Expected layered focus in HDR");
    effects.finish = {};
    effects.finish.debug = Finish::layers;
    draw("layers");
    effects.finish = {.focusDistance = 3, .defocus = 24};
    draw("focus-again");
    effects.finish = {};

    // Render a feed while the display is HDR. Its content must remain SDR,
    // even after a new output request or a repeat that renders no new view.
    const RenderTarget feed{144, 96};
    pipeline.setTargets({&feed, 1});
    auto target = view;
    target.width = feed.width;
    target.height = feed.height;
    Hud hud;
    hud.target(0, {8, 8, 144, 96});
    hud.rect({168, 16, 48, 48}, {1, 1, 1, 1});
    hud.rect({224, 16, 48, 48}, {.2f, .4f, .6f, 1});
    hud.rect({168, 80, 48, 48}, {.8f, .1f, .2f, .5f});
    constexpr glm::vec4 clear{.02f, .06f, .18f, 1};
    pipeline.renderTo(0, target, {}, effects);
    try {
        pipeline.setOutput({});
        throw std::runtime_error("Accepted output change during a target batch");
    } catch (const std::logic_error&) {
    }
    pipeline.present(hud, clear);
    save("hud", true);
    pipeline.present(hud, clear);
    save("kept");
    force(320);
    pipeline.present(hud, clear);
    save("brighter", true);
    pipeline.setOutput({});
    checkSdr(false);
    pipeline.present(hud, clear);
    save("sdr-hud");
    pipeline.setTargets({});

    force(160);
    pipeline.resize(253, 171);
    view.width = 253;
    view.height = 171;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resized", true);
    pipeline.resize(config.width, config.height);
    view = camera(config);
    view.cut = true;
    draw("restored");
    pipeline.setOutput({});
    checkSdr(false);
    draw("off");
}
} // namespace raysynapse::gpu::test
