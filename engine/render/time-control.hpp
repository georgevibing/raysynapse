#pragma once

#include "console.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace engine::render {
// How the time of a game runs. Give it the real seconds of each frame and move the game by what comes back. Move
// the free camera and the menus by the real seconds, so that they work while the game stands still.
class TimeControl {
  public:
    static constexpr float maxSpeed = 100;
    float stepSeconds = 1.f / 60; // How far one step goes.

    // Game seconds for this frame. Nothing while it is paused, unless a step was asked for.
    [[nodiscard]] float advance(float realSeconds) {
        float out = std::isfinite(realSeconds) && realSeconds > 0 ? realSeconds * speed_ : 0;
        if (paused_)
            out = steps ? (--steps, stepSeconds) : 0;
        total += double(out);
        return out;
    }
    void pause(bool on = true) noexcept { paused_ = on, steps = 0; }
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    // Pauses, and goes on by this many frames, one with each advance().
    void step(unsigned frames = 1) noexcept { paused_ = true, steps = std::min(steps + frames, 100000u); }
    // 1 is as on a clock, 0.2 is slow motion.
    void speed(float value) {
        if (!(value >= 0 && value <= maxSpeed))
            throw std::invalid_argument("TimeControl::speed must be from 0 to 100");
        speed_ = value;
    }
    [[nodiscard]] float speed() const noexcept { return speed_; }
    // All game seconds so far.
    [[nodiscard]] double seconds() const noexcept { return total; }

  private:
    float speed_ = 1;
    unsigned steps = 0;
    bool paused_ = false;
    double total = 0;
};

// Adds `pause`, `step` and `speed`. The time control must outlive the console.
inline void addCommands(Console& console, TimeControl& time) {
    using Words = Console::Words;
    console.command("pause", "Stops the game and lets it go on", [&time](Words) {
        time.pause(!time.paused());
        return std::string(time.paused() ? "The game stands still. step moves it by one frame" : "The game goes on");
    });
    console.command("step", "Moves a paused game by one frame. step 10 moves it by ten", [&time](Words words) {
        unsigned frames = 1;
        if (!words.empty())
            if (const auto [end, bad] = std::from_chars(words[0].data(), words[0].data() + words[0].size(), frames); bad != std::errc{} || !frames)
                return "step needs a whole number, not " + std::string(words[0]);
        time.step(frames);
        return std::to_string(frames) + (frames == 1 ? " frame" : " frames");
    });
    console.command("speed", "How fast the time runs. speed 0.2 is slow motion", [&time](Words words) {
        if (!words.empty()) {
            // Not from_chars, which some standard libraries lack for float.
            char* end = nullptr;
            const std::string text(words[0]);
            const float value = std::strtof(text.c_str(), &end);
            if (end != text.c_str() + text.size() || !(value >= 0 && value <= TimeControl::maxSpeed))
                return "speed needs a number from 0 to 100, not " + text;
            time.speed(value);
        }
        char out[48];
        std::snprintf(out, sizeof(out), "speed is %g", double(time.speed()));
        return std::string(out);
    });
}
} // namespace engine::render
