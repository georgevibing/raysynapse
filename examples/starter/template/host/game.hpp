#pragma once
// What your game and the platform files agree on.

#include <engine/device/pipeline.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>

namespace host {
// Physical positions on a US keyboard. To add one, extend windows.cpp and web/host.mjs in the same order.
enum class Key : unsigned {
    w, a, s, d, up, left, down, right, q, e, space, enter, shift, backtick, digit1, digit2, digit3
};

struct Input {
    std::uint32_t held = 0, edges = 0; // One bit for each Key.
    glm::vec2 look{0};                 // Radians dragged since the last frame. Right and up are positive.

    [[nodiscard]] bool down(Key key) const { return held >> unsigned(key) & 1; }
    [[nodiscard]] bool pressed(Key key) const { return edges >> unsigned(key) & 1; } // This frame only.
    // WASD or arrows. x is right, y is forward, never longer than 1.
    [[nodiscard]] glm::vec2 move() const {
        const auto axis = [&](Key a, Key b, Key c, Key d) {
            return float(down(a) || down(b)) - float(down(c) || down(d));
        };
        const glm::vec2 v(axis(Key::d, Key::right, Key::a, Key::left), axis(Key::w, Key::up, Key::s, Key::down));
        return v / std::max(1.f, glm::length(v));
    }
};

class Game {
  public:
    virtual ~Game() = default;
    virtual void update(const Input& input, float seconds) = 0;
    virtual void draw(unsigned width, unsigned height) = 0;
    virtual engine::gpu::Pipeline& renderer() = 0;
};

// Defined in main.cpp. content holds fonts/ and the imported models/.
std::unique_ptr<Game> createGame(const engine::gpu::Config& config, const std::filesystem::path& content);

constexpr unsigned minimumSize = 16, maximumSize = 8192;

// Input for automated runs. Walks, then shows each look.
inline Input scripted(unsigned frame) {
    const auto bit = [](Key key) { return 1u << unsigned(key); };
    Input input;
    if (frame < 30)
        input.held = bit(Key::d);
    if (frame == 60)
        input.edges = bit(Key::digit2);
    if (frame == 120)
        input.edges = bit(Key::digit3);
    if (frame == 300)
        input.edges = bit(Key::digit1);
    return input;
}
} // namespace host
