// SPDX-License-Identifier: MIT
// Test-only schedule for the starter and District. Draw 394 frames.
// Each setting gets 120 frames, then ten Low -> High -> Medium -> Low round trips.
#pragma once
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace host {
inline void tierReplay(Game& game, unsigned frame, unsigned width, unsigned height) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    constexpr Preset sequence[]{Preset::low, Preset::high, Preset::medium};
    const auto next = sequence[frame < 360 ? frame / 120 : frame <= 390 ? (frame - 360) % 3 : 0];
    const bool change = next != preset;
    if (change) {
        apply(game, steps[firstStep(next)]);
#ifndef __EMSCRIPTEN__
        // Negative control only in the starter. This recreates all shader pipelines.
        std::size_t length = 0;
        if (getenv_s(&length, nullptr, 0, "RS_REBUILD_ON_SWITCH") == 0 && length > 1)
            game.reload(Saved::shaders);
#endif
        if (preset != next || !game.problem.empty())
            throw std::runtime_error("Tier change failed: " + game.problem);
    }
    auto& p = game.renderer();
    if (frame == 391) {
        const auto previous = p.rasterProfile();
        try {
            p.selectRaster({4, 4096}, 4, 80);
            throw std::runtime_error("Accepted an unprepared set");
        } catch (const std::invalid_argument& error) {
            if (previous != p.rasterProfile() || std::string(error.what()).find("alternateRaster") == std::string::npos)
                throw;
            std::printf("retained profile: %s\n", error.what());
        }
    }
    auto input = game.script(frame);
    // Keep the crowd and clothes schedule. Turn the camera on every transition.
    input.held = 0;
    input.edges &= ~(1u << unsigned(Key::enter));
    if (!frame)
        input.edges |= 1u << unsigned(Key::backtick);
    input.look.x = (frame + 15) / 30 % 2 ? -.008f : .008f;
    game.update(input, 1.f / 60);
    game.draw(width, height);
    double gpu = 0;
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    gpu = p.benchmarkSample().gpuMs;
#endif
    const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    const auto bytes = p.rasterStorage();
    // Each preset holds the same images every time, and no lower one pays for a higher one.
    static std::uint64_t held[3]{};
    auto& mine = held[unsigned(next)];
    if (mine && bytes.total() != mine)
        throw std::runtime_error("A preset holds other image bytes than on its first visit");
    mine = bytes.total();
    for (unsigned i = 1; i < 3; ++i)
        if (held[i] && held[i - 1] > held[i])
            throw std::runtime_error("A lower preset holds more image bytes than a higher one");
    std::printf("tier %u %u %u %u %u %.4f %.4f %llu %llu %llu %llu %llu\n",
                frame, unsigned(next), unsigned(change), width, height, elapsed, gpu,
                (unsigned long long)bytes.window, (unsigned long long)bytes.histories,
                (unsigned long long)bytes.sun, (unsigned long long)bytes.pages, (unsigned long long)bytes.targets);
}
} // namespace host
