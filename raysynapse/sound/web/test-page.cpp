// A page that plays sound, for page.test.mjs.
#include "../sound.hpp"

#include <emscripten.h>

#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse::sound;
Mixer* sounds;
Voice hum, deep;

std::vector<std::byte> wav(std::uint32_t frames, double hertz) {
    std::vector<std::byte> out(44 + frames * 2);
    const auto put = [&](std::size_t at, std::uint32_t value, std::size_t bytes) { std::memcpy(out.data() + at, &value, bytes); };
    std::memcpy(out.data(), "RIFF", 4), std::memcpy(out.data() + 8, "WAVEfmt ", 8), std::memcpy(out.data() + 36, "data", 4);
    put(4, 36 + frames * 2, 4), put(16, 16, 4), put(20, 1, 2), put(22, 1, 2), put(24, 48000, 4), put(28, 96000, 4);
    put(32, 2, 2), put(34, 16, 2), put(40, frames * 2, 4);
    for (std::uint32_t i = 0; i < frames; ++i) {
        const auto sample = std::int16_t(std::lround(9000 * std::sin(6.283185307179586 * hertz * i / 48000)));
        std::memcpy(out.data() + 44 + 2 * i, &sample, 2);
    }
    return out;
}
} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE const char* json() {
    static std::string text;
    text = sounds->json();
    return text.c_str();
}
EMSCRIPTEN_KEEPALIVE void beep() { sounds->play("beep"); }
EMSCRIPTEN_KEEPALIVE void music(int which) {
    if (!which)
        return sounds->stopMusic({.when = When::now, .fade = 0});
    if (which == 2) // Many files to read while the music plays.
        for (int i = 0; i < 12; ++i)
            sounds->load("level " + std::to_string(i), wav(48000 * 45, 300 + i));
    sounds->music(Music{.layers = {{which == 1 ? "long" : "longer"}}, .tempo = 120}, {.when = When::beat, .fade = 0});
}
EMSCRIPTEN_KEEPALIVE void hush(int on) { on ? sounds->pause(hum) : sounds->resume(hum); }
EMSCRIPTEN_KEEPALIVE void replace() { sounds->load("beep", wav(4800, 1500)); }
EMSCRIPTEN_KEEPALIVE void restart() { sounds->restart(); }
EMSCRIPTEN_KEEPALIVE void place(float right, float front) { sounds->move(hum, {right, 0, -front}); }
EMSCRIPTEN_KEEPALIVE void headphones(int on) { sounds->headphones(on ? Headphones::on : Headphones::automatic); }
EMSCRIPTEN_KEEPALIVE int humming() { return sounds->playing(hum); }
// More held groups than the mixer has room for at first, so its tables grow on the audio thread.
EMSCRIPTEN_KEEPALIVE void hold(int count) {
    for (int i = 0; i < count; ++i)
        sounds->hold(sounds->group("held " + std::to_string(i)), .1f);
}
// The same tone in the last of these groups.
EMSCRIPTEN_KEEPALIVE void last(int count) {
    if (count)
        deep = sounds->play("hum", {.loop = true, .group = sounds->group("held " + std::to_string(count - 1))});
    else
        sounds->stop(deep);
}
// What a mixer with so many streams says, or nothing when it starts.
EMSCRIPTEN_KEEPALIVE const char* refusal(int streams) {
    static std::string text;
    text.clear();
    try {
        const Mixer mixer(Config{.streams = std::uint32_t(streams)});
    } catch (const std::invalid_argument& error) {
        text = error.what();
    }
    return text.c_str();
}
EMSCRIPTEN_KEEPALIVE void freeze() { emscripten_pause_main_loop(); }
EMSCRIPTEN_KEEPALIVE void go() { emscripten_resume_main_loop(); }
}

int main() {
    sounds = new Mixer;
    sounds->load("hum", wav(48000, 220)); // 220 whole waves, so the end meets the start.
    sounds->load("beep", wav(4800, 880));
    sounds->load("long", wav(48000 * 40, 110)); // More than one piece.
    sounds->load("longer", wav(48000 * 50, 220));
    sounds->load("bad", std::vector<std::byte>(99));
    sounds->listen(Listener{});
    hum = sounds->play("hum", {.loop = true});
    sounds->play("beep"); // Over before anybody clicks.
    sounds->play("nothing");
    emscripten_set_main_loop([] {
        static double last = emscripten_get_now();
        const double now = emscripten_get_now();
        sounds->update(float((now - last) / 1000));
        last = now;
    }, 0, false);
}
