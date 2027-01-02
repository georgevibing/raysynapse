#pragma once

#include "console.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>

namespace raysynapse::render {
// Scales, pauses and single-steps the game time. Pass the real duration of each frame to advance() and update the
// game with the returned duration. Use the real duration for the free camera and menus, so that they work while
// the game is paused.
class TimeControl {
  public:
    float stepSeconds = 1.f / 60; // Duration of a single step.

    // Game time of this frame in seconds. 0 while paused, except for requested steps.
    [[nodiscard]] float advance(float realSeconds) {
        float out = std::isfinite(realSeconds) && realSeconds > 0 ? std::min(realSeconds * speed_, std::numeric_limits<float>::max()) : 0;
        if (paused_)
            out = steps ? (--steps, stepSeconds) : 0;
        total += double(out);
        return out;
    }
    void pause(bool on = true) noexcept { paused_ = on, steps = 0; }
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    // Pauses, then advances by this many frames, one per advance().
    void step(unsigned frames = 1) noexcept { paused_ = true, steps = std::min(steps + frames, 100000u); }
    // Time scale: 1 is real time, 0.2 is slow motion. Any finite value from 0. Large values make long steps, which the
    // game has to divide for its simulation.
    void speed(float value) {
        if (!(value >= 0 && std::isfinite(value)))
            throw std::invalid_argument("TimeControl::speed must be finite and not negative");
        speed_ = value;
    }
    [[nodiscard]] float speed() const noexcept { return speed_; }
    // Accumulated game time in seconds.
    [[nodiscard]] double seconds() const noexcept { return total; }

  private:
    float speed_ = 1;
    unsigned steps = 0;
    bool paused_ = false;
    double total = 0;
};

// Adds the commands `pause`, `step` and `speed`. `time` must outlive the console.
inline void addCommands(Console& console, TimeControl& time) {
    using Words = Console::Words;
    console.command("pause", "Pauses or resumes the game", [&time](Words) {
        time.pause(!time.paused());
        return std::string(time.paused() ? "The game is paused. step advances it by one frame" : "The game is running");
    });
    console.command("step", "Advances a paused game by one frame. step 10 advances it by ten", [&time](Words words) {
        unsigned frames = 1;
        if (!words.empty())
            if (const auto [end, bad] = std::from_chars(words[0].data(), words[0].data() + words[0].size(), frames); bad != std::errc{} || !frames)
                return "step needs a whole number from 1, not " + std::string(words[0]);
        time.step(frames);
        return std::to_string(frames) + (frames == 1 ? " frame" : " frames");
    });
    console.command("speed", "Shows or sets the time scale. speed 0.2 is slow motion", [&time](Words words) {
        if (!words.empty()) {
            // std::from_chars for float is missing in some standard libraries.
            char* end = nullptr;
            const std::string text(words[0]);
            const float value = std::strtof(text.c_str(), &end);
            if (end != text.c_str() + text.size() || !(value >= 0 && std::isfinite(value)))
                return "speed needs a finite number from 0, not " + text;
            time.speed(value);
        }
        char out[48];
        std::snprintf(out, sizeof(out), "speed is %g", double(time.speed()));
        return std::string(out);
    });
}
} // namespace raysynapse::render
