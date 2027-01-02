#pragma once

// Plays the four loops with engine::sound, the same on Windows and in the browser. See audio/README.md.

#include "sound.hpp"
#include <array>
#include <cstddef>
#include <engine/sound/sound.hpp>
#include <filesystem>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace coal::sound {
class Playback {
public:
    enum class Mode { off, music, fire };
    enum class Status { off, loading, blocked, muted, silent, playing, failed }; // sound.mjs has the same list. silent: no speakers.
    static constexpr std::array<std::string_view, 4> files{"fire", "embers", "wind", "score"};

    // Without a folder the host brings the files with supply().
    explicit Playback(std::filesystem::path from = {}, engine::sound::Config config = {})
        : folder(std::move(from)), config(std::move(config)) {}

    // The audio output opens with the first call that needs it. Without sound it stays closed. After a
    // failure it tries again with fresh files.
    void set(Mode next) {
        if (failed())
            close();
        mode = next;
        if (sounds || mode == Mode::off)
            return;
        if (folder.empty())
            sounds = std::make_unique<engine::sound::Mixer>(config);
        else {
            sounds = std::make_unique<engine::sound::Mixer>(folder, config);
            for (auto name : files)
                missing |= !sounds->load(name);
        }
    }
    void cycle() { set(failed() ? Mode::music : Mode((int(mode) + 1) % 3)); }
    void supply(std::string_view name, std::vector<std::byte> file) {
        if (sounds)
            missing |= !sounds->load(name, std::move(file));
    }
    // All four from their first sample.
    void restart() {
        if (started)
            begin();
    }
    void close() {
        sounds.reset();
        mode = Mode::off;
        started = paused = missing = false;
    }

    // Once a frame, after the scene.
    Status update(const Frame& frame, float seconds, bool muted) {
        if (!sounds)
            return Status::off;
        const auto state = sounds->state();
        if (!started && !failed() && !state.loading && state.sounds == files.size())
            begin();
        if (const bool quiet = muted || mode == Mode::off; quiet != paused) {
            paused = quiet;
            paused ? sounds->pause(engine::sound::groups::all) : sounds->resume(engine::sound::groups::all);
        }
        const auto gains = mix(frame);
        // From one place both sides of a recording add up, so it is turned down to the level of the film.
        sounds->volume(voices[0], .8f * gains.fire, .08f);
        sounds->volume(voices[1], .8f * gains.embers, .08f);
        sounds->volume(voices[2], gains.wind, .08f);
        sounds->volume(voices[3], mode == Mode::fire ? 0 : gains.score, .2f);
        sounds->treble(voices[0], gains.cutoff, .08f);
        sounds->treble(voices[1], gains.cutoff, .08f);
        sounds->listen({.position = vec3(frame.eye), .forward = vec3(frame.forward), .up = vec3(frame.up)});
        sounds->update(seconds);
        if (failed() || state.status == engine::sound::Status::failed)
            return Status::failed;
        if (mode == Mode::off)
            return Status::off;
        if (!started)
            return Status::loading;
        if (state.status == engine::sound::Status::blocked)
            return Status::blocked;
        if (paused)
            return Status::muted;
        return state.status == engine::sound::Status::silent ? Status::silent : Status::playing;
    }
    [[nodiscard]] Mode playing() const { return mode; }
    [[nodiscard]] std::string json() const { return sounds ? sounds->json() : "{}"; }

private:
    [[nodiscard]] bool failed() const { return sounds && (missing || sounds->state().failed); }
    void begin() {
        for (std::size_t i = 0; i < files.size(); ++i) {
            sounds->stop(voices[i]);
            engine::sound::Play play{.volume = 0, .loop = true};
            if (i < 2) { // The bowl has a position. Its curve is flat, because mix() already applies the distance.
                play.at = bowl;
                play.space = {.reach = 100, .curve = engine::sound::curves::flat, .size = .28f, .air = 0};
            }
            if (i == 3)
                play.group = engine::sound::groups::music;
            voices[i] = sounds->play(files[i], play);
        }
        started = true;
    }

    std::filesystem::path folder;
    engine::sound::Config config;
    std::unique_ptr<engine::sound::Mixer> sounds;
    std::array<engine::sound::Voice, 4> voices{};
    Mode mode = Mode::off;
    bool started = false, paused = false, missing = false;
};
} // namespace coal::sound
