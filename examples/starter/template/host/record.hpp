#pragma once
// Records how long the frames of a scripted run take, for ./dev measure.

#include <engine/render/profile.hpp>

#include <algorithm>
#include <cstddef>
#include <string>

namespace host {
class Recording {
  public:
    // After the game is made. If the game already runs a profiler of its own, that one is read.
    // The first `warm` frames are left out of the sums, because programs and caches still fill.
    Recording(std::size_t frames, std::size_t warm)
        : own({.spans = std::size_t(1) << 18, .frames = std::max<std::size_t>(frames + 8, 1200)}),
          counted(frames - std::min(frames, warm)) {
        if (!engine::render::Profiler::active())
            own.start();
    }
    // Before each frame, and once after the last.
    void frame() { own.frame(); }

    [[nodiscard]] std::string json() const { return read().json(counted); }
    [[nodiscard]] std::string csv() const { return read().csv(); }
    [[nodiscard]] std::string trace() const { return read().trace(); }

  private:
    [[nodiscard]] const engine::render::Profiler& read() const {
        const auto* const active = engine::render::Profiler::active();
        return active ? *active : own;
    }
    engine::render::Profiler own;
    std::size_t counted;
};
} // namespace host
