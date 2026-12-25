#pragma once
// What your game and the platform files agree on.

#include <engine/device/pipeline.hpp>
#include <engine/input/input.hpp>
#include <engine/save/save.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace host {
// Physical positions on a US keyboard. input.hpp gives most of them a button of a gamepad too. For controls of
// your own, use actions as main.cpp does.
enum class Key : unsigned {
    w, a, s, d, up, left, down, right, q, e, space, enter, shift, backtick, digit1, digit2, digit3, digit4,
    digit5, digit6, c
};

// How much the game asks of the computer. The web page picks one from what the browser
// reports about the device. Windows uses local memory headroom, --quality or F5 through F8.
// raster.hpp says what each one means for the renderer.
enum class Preset : unsigned { low, medium, high };
// The quality in use. The platform file sets it before createGame and before Game::choose.
inline Preset preset = Preset::high;
// Pinned locale for deterministic automated captures (default "en-US").
inline std::string locale = "en-US";
// True in automated runs, which make no noise. The platform file sets it before createGame.
inline bool quiet = false;
// Keyboard, mouse, gamepads and touch. The platform file opens them before createGame and polls them before
// every Game::update. Make your engine::input::Actions from them.
inline engine::input::Devices* devices = nullptr;
inline const engine::input::Actions* keys = nullptr; // The actions behind Input, for prompts.

struct Input {
    std::uint32_t held = 0, edges = 0; // One bit for each Key.
    glm::vec2 look{0};                 // Radians turned since the last frame. Right and up are positive.
    glm::vec2 stick{0};                // The left stick of a gamepad, or the one on a touchscreen.

    [[nodiscard]] bool down(Key key) const { return held >> unsigned(key) & 1; }
    [[nodiscard]] bool pressed(Key key) const { return edges >> unsigned(key) & 1; } // This frame only.
    // WASD, arrows or the stick. x is right, y is forward, never longer than 1.
    [[nodiscard]] glm::vec2 move() const {
        const auto axis = [&](Key a, Key b, Key c, Key d) {
            return float(down(a) || down(b)) - float(down(c) || down(d));
        };
        const glm::vec2 v = stick + glm::vec2(axis(Key::d, Key::right, Key::a, Key::left), axis(Key::w, Key::up, Key::s, Key::down));
        return v / std::max(1.f, glm::length(v));
    }
};

// What ./dev saw saved while the game runs.
enum class Saved {
    values,  // Only numbers and words in game.json.
    models,  // A model, or the list of models in game.json.
    shaders, // A surface shader, and perhaps the rest too.
    sounds,  // A file in sounds/.
};

// What the player chose, from one start to the next: controls, volume, language. Written soon after each change.
// Scripted runs find nothing and keep nothing, so a test never depends on who runs it. The same holds for saves.
[[nodiscard]] engine::save::Settings& settings();
// For the saved games of your game: engine::save::Store saves{host::saveOptions()};
[[nodiscard]] engine::save::Store::Options saveOptions();
// What the player sees, small, for a list of saves. Call it at the end of Game::draw. Empty in scripted runs.
[[nodiscard]] engine::save::Picture picture(unsigned width = 320, unsigned height = 180);

inline Input scripted(unsigned frame);

struct StateSnapshot;
class StateWriter;

// Thrown when a reload leaves no renderer. Everything else a reload throws keeps the game running.
struct Lost : std::runtime_error {
    using std::runtime_error::runtime_error;
};

namespace detail {
struct HudReport {
    bool active = false;
    bool hostOverlay = false;
    bool problemChannel = false;
    std::vector<std::string> lines;
    void reset(bool enable) {
        active = enable;
        hostOverlay = false;
        problemChannel = false;
        lines.clear();
    }
};
inline HudReport& observedHud() noexcept {
    static HudReport report;
    return report;
}
} // namespace detail

// Lightweight per-frame capture guard owned by Game. Does nothing while active is false.
struct Observed {
    bool active = false;
    bool hasCamera = false;
    engine::render::Perspective camera{};
    engine::gpu::Lighting lighting{};
    engine::gpu::FrameStats::Totals stats{};
    std::uint32_t localLights = 0;
    unsigned cascades = 0;
    bool autoExposure = false;
    bool ambientOcclusion = false; // Effects::ambientOcclusion of the last drawn frame.
    bool screenReflections = false;
    bool fog = false;

    // Returns a totals pointer for Pipeline::draw / renderTo while capturing, or nullptr in normal play.
    [[nodiscard]] engine::gpu::FrameStats::Totals* statsPtr() noexcept {
        if (!active)
            return nullptr;
        stats = {};
        return &stats;
    }
    // Record camera, lighting and counts when using Pipeline::renderTo / present instead of Observed::draw.
    void record(const engine::render::Perspective& cam, const engine::gpu::Lighting& light,
                unsigned sunCascades = 0, bool autoExp = false, std::uint32_t locals = 0) noexcept {
        if (!active)
            return;
        camera = cam;
        lighting = light;
        localLights = locals;
        cascades = sunCascades;
        autoExposure = autoExp;
        hasCamera = true;
    }
    // Draw to the window and record camera, frame stats and active local light count when capturing.
    template <class Policy>
    void draw(engine::gpu::Pipeline& pipeline, const engine::render::ViewInput& view,
              const engine::gpu::Lighting& light, const engine::gpu::Effects& effects, const Policy& policy,
              unsigned sunCascades = 0) {
        pipeline.draw(view, light, effects, policy, nullptr, statsPtr());
        record(view.camera, light, sunCascades, effects.exposure.mode == engine::gpu::ExposureMode::automatic,
               pipeline.lightStats().lights);
        if (active) {
            ambientOcclusion = effects.ambientOcclusion.enabled;
            screenReflections = pipeline.viewProfile().screenReflections && effects.reflections > 0;
            fog = effects.fog.enabled();
        }
    }
};

class Game {
  protected:
    Observed observed;

  public:
    virtual ~Game() = default;
    virtual void update(const Input& input, float seconds) = 0;
    virtual void draw(unsigned width, unsigned height) = 0;
    virtual engine::gpu::Pipeline& renderer() = 0;
    // Input for automated runs: --smoke and --tour on Windows, ?smoke=N in the browser.
    // Override it to play your own game the same way every time, for a test.
    virtual Input script(unsigned frame);
    // The active host::preset changed. Select prepared settings for this level.
    // A game that does not override this keeps the quality it started with.
    virtual void choose() {}
    // Escape or the start button of a gamepad went down. Return true when the game used it, for
    // example to close a panel or open a menu. Otherwise Escape closes the window on Windows. A page
    // cannot close itself. Asked once a press, before the update of that frame. Alt+F4 and the close
    // button always close.
    virtual bool escape() { return false; }

    // The player closes the game or turns to another tab, and may never come back. Save here.
    virtual void leave() {}

    // Used by ./dev while the game runs. A packaged game never calls these.
    // A model, a shader, a sound or game.json was saved.
    virtual void reload(Saved saved) { (void)saved; }
    // What to keep when a C++ edit restarts the game, and how to take it back.
    [[nodiscard]] virtual std::vector<float> save() const { return {}; }
    virtual void restore(std::span<const float> saved) { (void)saved; }
    // On-demand state snapshot hooks for ./dev check, ./dev shot and window.game.snapshot().
    // Keep observation off during normal play so ordinary frames pay nothing.
    virtual void observeState(bool enabled) {
        observed.active = enabled;
        if (enabled) {
            observed.hasCamera = false;
            detail::observedHud().reset(true);
        } else {
            detail::observedHud().active = false;
        }
    }
    virtual void inspect(StateSnapshot& out) const { (void)out; }
    // Override to add game-specific fields (for example score or health). Default adds nothing.
    virtual void state(StateWriter& out) const { (void)out; }
    std::string problem; // Why the last save could not be used. Show it until ./dev clears it.
};

// For ./dev shot with "record", after the draw of a picture. The first one after a cut has no earlier
// ones to build on and would look rough. Hold its moment in frames of no length until it is as clean
// as the others.
inline void settle(Game& game, const Input& input, unsigned width, unsigned height) {
    for (unsigned held = 0; held < 16 && game.renderer().temporalState().historyFrames == held; ++held) {
        game.update({.held = input.held}, 0);
        game.draw(width, height);
    }
}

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
    if (frame == 240)
        input.edges = bit(Key::digit3); // From the dissolve to the wobble.
    if (frame == 300)
        input.edges = bit(Key::digit1);
    return input;
}
inline Input Game::script(unsigned frame) {
    return scripted(frame);
}
} // namespace host
