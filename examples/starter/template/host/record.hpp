#pragma once
// Records how long the frames of a scripted run take, for ./dev measure.

#include <raysynapse/render/profile.hpp>

#include <algorithm>
#include <cstddef>
#include <string>

namespace host {
class Recording {
  public:
    // Create it after the game. If the game already runs a profiler, that one is read. The sums
    // leave out the first `warm` frames, in which programs and caches are still filling.
    Recording(std::size_t frames, std::size_t warm)
        : own({.spans = std::size_t(1) << 18, .frames = std::max<std::size_t>(frames + 8, 1200)}),
          counted(frames - std::min(frames, warm)) {
        if (!raysynapse::render::Profiler::active())
            own.start();
    }
    // Call before each frame and once after the last.
    void frame() { own.frame(); }

    [[nodiscard]] std::string json() const { return read().json(counted); }
    [[nodiscard]] std::string csv() const { return read().csv(); }
    [[nodiscard]] std::string trace() const { return read().trace(); }

  private:
    [[nodiscard]] const raysynapse::render::Profiler& read() const {
        const auto* const active = raysynapse::render::Profiler::active();
        return active ? *active : own;
    }
    raysynapse::render::Profiler own;
    std::size_t counted;
};
} // namespace host
