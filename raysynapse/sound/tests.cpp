// The mix, rendered into a buffer and measured. No sound card, no files in the repository.
#include "debug-shapes.hpp"
#include "decode.hpp"
#include "sound.hpp"
#include "test-files.inc"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <new>
#include <random>
#include <ranges>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>

namespace {
std::atomic<std::size_t> largest{SIZE_MAX}; // A larger allocation fails, on every thread.
}
void* operator new(std::size_t size) {
    if (size <= largest)
        if (void* p = std::malloc(size ? size : 1))
            return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) {
    return operator new(size);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {
using namespace raysynapse::sound;
constexpr double TAU = 6.283185307179586;
constexpr unsigned LATENCY = core::Limiter::AHEAD - 1; // Samples the limiter looks ahead.

int failures = 0;
void check(bool condition, const std::string& label) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", label.c_str());
        ++failures;
    }
}
void near(double value, double expected, double within, const std::string& label) {
    check(std::abs(value - expected) <= within, label + ": " + std::to_string(value) + ", expected " + std::to_string(expected));
}

struct Wav {
    std::uint32_t rate = 48000, channels = 1, bits = 16, loopStart = 0, loopEnd = 0;
    bool real = false;
};
// signal(frame, channel) is from -1 to 1.
std::vector<std::byte> wav(std::uint32_t frames, const std::function<double(std::uint32_t, std::uint32_t)>& signal, Wav w = {}) {
    std::vector<std::byte> out;
    const auto text = [&](const char* s) { for (int i = 0; i < 4; ++i) out.push_back(std::byte(s[i])); };
    const auto word = [&](std::uint64_t v, unsigned bytes) { for (unsigned i = 0; i < bytes; ++i) out.push_back(std::byte(v >> (8 * i) & 255)); };
    const auto width = w.bits / 8, size = frames * w.channels * width;
    text("RIFF"), word(36 + size + (w.loopEnd ? 68 : 0), 4), text("WAVE"), text("fmt "), word(16, 4);
    word(w.real ? 3 : 1, 2), word(w.channels, 2), word(w.rate, 4), word(std::uint64_t(w.rate) * w.channels * width, 4), word(w.channels * width, 2), word(w.bits, 2);
    if (w.loopEnd) {
        text("smpl"), word(60, 4);
        for (int i = 0; i < 7; ++i)
            word(0, 4);
        word(1, 4), word(0, 4), word(0, 4), word(0, 4), word(w.loopStart, 4), word(w.loopEnd - 1, 4), word(0, 4), word(0, 4);
    }
    text("data"), word(size, 4);
    for (std::uint32_t i = 0; i < frames; ++i)
        for (std::uint32_t c = 0; c < w.channels; ++c) {
            const double v = std::clamp(signal(i, c), -1., 1.);
            if (w.real) {
                const auto f = float(v);
                std::uint32_t b;
                std::memcpy(&b, &f, 4);
                word(b, 4);
            } else if (w.bits == 8)
                word(std::uint64_t(std::clamp(std::lround(v * 128) + 128, 0l, 255l)), 1);
            else {
                const double top = std::ldexp(1., int(w.bits) - 1);
                word(std::uint64_t(std::int64_t(std::clamp(std::round(v * top), -top, top - 1))), width);
            }
        }
    return out;
}
auto sine(double hertz, double level = .5, double rate = 48000) {
    return [=](std::uint32_t i, std::uint32_t) { return level * std::sin(TAU * hertz * i / rate); };
}

struct Stage { // A Mixer that plays into a buffer.
    std::shared_ptr<Offline> out;
    Mixer sounds;
    std::vector<float> heard; // Interleaved.
    unsigned channels = 2;
    explicit Stage(Config c = {}, unsigned speakers = 2) : out(offline({.voices = c.voices, .streams = c.streams}, speakers)), sounds((c.output = out, c)), channels(speakers) {}
    explicit Stage(const std::filesystem::path& p, Config c = {}) : out(offline()), sounds(p, (c.output = out, c)) {}
    void run(double seconds, double fps = 60, const std::function<void(double)>& each = {}) { // each(time) before update().
        const auto total = std::uint64_t(std::llround(seconds * core::RATE));
        std::uint64_t done = 0;
        for (std::uint64_t frame = 1; done < total; ++frame) {
            const auto until = std::min(total, std::uint64_t(std::llround(double(frame) * core::RATE / fps)));
            if (each)
                each(double(until) / core::RATE);
            sounds.update(float(double(until - done) / core::RATE));
            mix(until - done);
            done = until;
        }
    }
    void mix(std::uint64_t frames) {
        const auto at = heard.size();
        heard.resize(at + std::size_t(frames) * channels);
        out->mix(std::span(heard).subspan(at));
    }
    float at(std::size_t frame, unsigned side = 0) const { return heard[frame * channels + side]; }
    std::size_t frames() const { return heard.size() / channels; }
    double rms(std::size_t from, std::size_t to, unsigned side = 0) const {
        double sum = 0;
        for (auto i = from; i < to; ++i)
            sum += double(at(i, side)) * at(i, side);
        return std::sqrt(sum / double(to - from));
    }
    float peak() const {
        float p = 0;
        for (const float x : heard)
            p = std::max(p, std::abs(x));
        return p;
    }
    // Largest jump from one sample to the next. A click stands out from the slope of the wave itself.
    double jump(std::size_t from, std::size_t to) const {
        double j = 0;
        for (auto i = std::max<std::size_t>(from, 1); i < to; ++i)
            for (unsigned s = 0; s < 2; ++s)
                j = std::max(j, std::abs(double(at(i, s)) - at(i - 1, s)));
        return j;
    }
};
// How much of the signal is this tone, and how much is anything else.
std::pair<double, double> tone(const Stage& s, double hertz, std::size_t from, std::size_t count, unsigned side = 0) {
    double a = 0, b = 0, weight = 0, c = 0;
    const auto window = [&](std::size_t i) { return .5 - .5 * std::cos(TAU * (double(i) + .5) / double(count)); };
    for (std::size_t i = 0; i < count; ++i) {
        const double w = window(i), x = s.at(from + i, side), t = TAU * hertz * double(i) / 48000;
        a += w * x * std::cos(t), b += w * x * std::sin(t), weight += w;
    }
    a *= 2 / weight, b *= 2 / weight;
    for (std::size_t i = 0; i < count; ++i) {
        const double t = TAU * hertz * double(i) / 48000, r = s.at(from + i, side) - a * std::cos(t) - b * std::sin(t);
        c += window(i) * r * r;
    }
    return {std::hypot(a, b), std::sqrt(2 * c / weight)};
}
double slope(double hertz, double level) { return TAU * hertz / 48000 * level; }

void playback() {
    Stage s;
    std::minstd_rand random(1);
    std::uniform_real_distribution<double> noise(-.4, .4);
    std::vector<double> kept;
    const auto file = wav(4800, [&](auto, auto) { return kept.emplace_back(std::round(noise(random) * 32768) / 32768); }, {.channels = 2});
    s.sounds.load("noise", file);
    const auto voice = s.sounds.play("Noise");
    check(bool(voice) && s.sounds.playing(voice), "a played sound plays");
    s.run(.2);
    std::size_t wrong = 0;
    double worst = 0;
    for (std::size_t i = 0; i < 4800 - 96; ++i)
        for (unsigned c = 0; c < 2; ++c) {
            const double off = std::abs(double(s.at(i + LATENCY, c)) - kept[i * 2 + c]);
            wrong += off != 0, worst = std::max(worst, off);
        }
    check(!wrong, "a stereo file at its own speed passes bit for bit: " + std::to_string(wrong) + " samples, " + std::to_string(worst * 32768) + " of 16 bits");
    check(!s.sounds.playing(voice), "a sound that ended does not play");
    check(!s.sounds.stop(voice) && !s.sounds.volume(voice, 1) && !s.sounds.pitch(voice, 1) && !s.sounds.pause(voice), "calls with an ended voice do nothing");
    check(s.rms(4800 + 200, s.frames()) == 0, "silence after the end is exact");
    check(s.sounds.problems().empty(), "nothing went wrong");
}
void together() { // One sound does not leave a trace in another.
    const auto alone = [](bool first, bool second) {
        Stage s;
        s.sounds.load("hum", wav(9600, sine(300, .2)));
        s.sounds.load("step", wav(4800, sine(700, .2), {.channels = 2}));
        if (first)
            s.sounds.play("hum");
        if (second)
            s.sounds.play("step", {.pan = .3f, .delay = .0508f});
        s.run(.25);
        return s.heard;
    };
    const auto a = alone(true, false), b = alone(false, true), both = alone(true, true);
    double worst = 0;
    for (std::size_t i = 0; i < both.size(); ++i)
        worst = std::max(worst, std::abs(double(both[i]) - a[i] - b[i]));
    check(worst < 1e-6, "two sounds together are the sum of both: off by " + std::to_string(worst));
}
void endings() {
    Stage s;
    s.sounds.load("cut", wav(3000, sine(440, .5))); // Ends in the middle of a wave.
    s.sounds.load("late", wav(3000, [](auto i, auto) { return .5 * std::cos(TAU * 440 * i / 48000); }));
    s.sounds.play("cut");
    s.run(.1);
    check(s.jump(0, s.frames()) < slope(440, .36) * 1.5, "a file that stops in a wave does not click: " + std::to_string(s.jump(0, s.frames())));
}
void looping() {
    Stage s;
    s.sounds.load("hum", wav(4800, sine(1000)));
    s.sounds.play("hum", {.loop = true});
    s.run(2);
    double worst = 0;
    for (std::size_t i = 0; i < s.frames() - LATENCY; ++i)
        worst = std::max(worst, std::abs(s.at(i + LATENCY) - .5 * std::sqrt(.5) * std::sin(TAU * 1000 * double(i) / 48000)));
    check(worst < 3e-5, "a loop has no seam: " + std::to_string(worst));

    Stage p; // At another speed the filter reads across the seam.
    p.sounds.load("hum", wav(4800, sine(1000)));
    p.sounds.play("hum", {.pitch = 1.37f, .loop = true});
    p.run(1.1);
    const auto [level, rest] = tone(p, 1370, 4800, 48000);
    near(level, .35355, .002, "level of a loop at another speed");
    check(rest / level < 1e-3, "a loop at another speed has no seam: " + std::to_string(rest / level));

    Stage q; // Loop points of the file: the start plays once.
    q.sounds.load("engine", wav(9600, [](auto i, auto) { return i < 4800 ? .25 * std::sin(TAU * 500 * i / 48000) : .5 * std::sin(TAU * 1000 * i / 48000); },
                                {.loopStart = 4800, .loopEnd = 9600}));
    q.sounds.play("engine", {.loop = true});
    q.run(1);
    near(q.rms(1000, 4000), .125, .002, "the part before the loop plays first");
    near(q.rms(6000, 40000), .25, .002, "then the loop repeats");
    check(q.jump(0, q.frames()) < slope(1000, .3536) * 1.05, "without a click");
}
void fades() {
    for (const float fade : {0.f, .02f, .3f}) {
        Stage s;
        s.sounds.load("tone", wav(48000, sine(300)));
        const auto voice = s.sounds.play("tone", {.loop = true, .fade = fade});
        s.run(.5);
        near(s.rms(38400 / 2, 24000), .25, .003, "full volume after a fade in");
        s.sounds.stop(voice, fade);
        check(!s.sounds.playing(voice), "a sound that was told to stop does not count as playing");
        const auto from = s.frames();
        s.run(.4);
        check(s.jump(0, s.frames()) < slope(300, .3536) * 1.2, "no click with a fade of " + std::to_string(fade) + ": " + std::to_string(s.jump(0, s.frames())));
        check(s.rms(from + std::size_t(double(fade) * 48000) + 512, s.frames()) == 0, "silent after a fade out");
        check(s.sounds.state().playing == 0, "a stopped sound gives its voice back");
    }
    Stage s;
    s.sounds.load("tone", wav(48000, sine(300)));
    const auto voice = s.sounds.play("tone", {.loop = true});
    s.run(.2);
    s.sounds.volume(voice, .25f, .1f);
    s.run(.3);
    near(s.rms(s.frames() - 4800, s.frames()), .0625, .001, "volume of a voice");
    s.sounds.volume(groups::effects, 2);
    s.run(.2);
    near(s.rms(s.frames() - 4800, s.frames()), .125, .002, "volume of its group");
    s.sounds.volume(groups::all, 0, .05f);
    s.run(.2);
    check(s.rms(s.frames() - 4800, s.frames()) == 0, "volume of everything");
    check(s.jump(0, s.frames()) < slope(300, .3536) * 1.2, "volume changes do not click");
}
void pausing() {
    Stage s, whole;
    for (auto* x : {&s, &whole})
        x->sounds.load("sweep", wav(48000, [](auto i, auto) { return .5 * std::sin(TAU * (200 + 300. * i / 48000) * i / 48000); }));
    const auto voice = s.sounds.play("sweep");
    whole.sounds.play("sweep");
    s.run(.25), whole.run(1);
    s.sounds.pause(voice);
    s.run(.5);
    check(s.rms(s.frames() - 4800, s.frames()) == 0 && s.sounds.playing(voice), "a paused sound is silent and still there");
    s.sounds.resume(voice);
    const auto from = s.frames();
    s.run(.7);
    double best = 1; // It continues where it stopped, within the few blocks of the fade.
    for (std::size_t skip = 12000 - 512; skip < 12000 + 1024; ++skip) {
        double worst = 0;
        for (std::size_t i = 1000; i < 6000; ++i)
            worst = std::max(worst, std::abs(double(s.at(from + i)) - whole.at(skip + i)));
        best = std::min(best, worst);
    }
    check(best < 1e-5, "a paused sound continues where it was: " + std::to_string(best));
    check(s.jump(0, s.frames()) < slope(800, .3536) * 1.2, "a pause does not click");

    s.sounds.pause(groups::effects);
    const auto held = s.sounds.play("sweep");
    s.run(1.5);
    check(s.rms(s.frames() - 4800, s.frames()) == 0 && s.sounds.playing(held), "a sound in a paused group waits");
    s.sounds.resume(groups::effects);
    s.run(.2);
    near(s.rms(s.frames() - 4800, s.frames()), .25, .01, "and starts with its group");
}
void placement() {
    for (const float pan : {-1.f, -.4f, 0.f, .7f, 1.f}) {
        Stage s;
        s.sounds.load("tone", wav(4800, sine(1000)));
        s.sounds.play("tone", {.pan = pan, .loop = true});
        s.run(.3);
        const double l = s.rms(4800, 9600, 0), r = s.rms(4800, 9600, 1);
        near(std::hypot(l, r), .35355, 1e-3, "a sound keeps its power across the pan");
        near(std::atan2(r, l), (double(pan) + 1) * TAU / 8, 1e-3, "position of a pan");
    }
    Stage s; // A delay and an offset are exact to the sample.
    s.sounds.load("click", wav(2000, [](auto i, auto) { return i == 1200 ? .5 : 0.; }));
    s.sounds.play("click", {.delay = .1f, .from = .02f});
    s.run(.2);
    std::size_t found = 0;
    for (std::size_t i = 0; i < s.frames(); ++i)
        if (std::abs(s.at(i)) > .1f)
            found = i;
    near(double(found), 4800 + 1200 - 960 + LATENCY, 0, "delay and from are exact to the sample");
}
void speed() {
    for (const float pitch : {.5f, .77f, 1.1f, 1.9f, 3.f}) {
        Stage s;
        s.sounds.load("tone", wav(48000, sine(1000)));
        s.sounds.play("tone", {.pitch = pitch, .loop = true});
        s.run(.6);
        const auto [level, rest] = tone(s, 1000 * double(pitch), 4800, 19200);
        near(level, .35355, .01, "level at speed " + std::to_string(pitch));
        check(rest / level < 1.5e-3, "purity at speed " + std::to_string(pitch) + ": " + std::to_string(20 * std::log10(rest / level)) + " dB");
    }
    Stage s; // A tone above what can be heard at this speed must not fold back.
    s.sounds.load("high", wav(48000, sine(20000)));
    s.sounds.play("high", {.pitch = 2.f, .loop = true});
    s.run(.5);
    check(s.rms(4800, 24000) < .25 * .1, "high tones do not fold back at double speed: " + std::to_string(20 * std::log10(s.rms(4800, 24000) / .25)) + " dB");
    Stage g; // A glide has no steps.
    g.sounds.load("tone", wav(48000, sine(400)));
    const auto voice = g.sounds.play("tone", {.loop = true});
    g.run(.2);
    g.sounds.pitch(voice, 2, .5f);
    g.run(.8);
    check(g.jump(0, g.frames()) < slope(800, .3536) * 1.02, "a glide does not click");
    check(tone(g, 800, g.frames() - 9600, 9600).first > .35, "a glide arrives");
}
bool complains(const Stage& s, std::string_view about) {
    return std::ranges::any_of(s.sounds.problems(), [&](const Problem& p) { return p.message.find(about) != std::string::npos; });
}

const Config ON{.headphones = Headphones::on}, OFF{.headphones = Headphones::off};
double decibel(double factor) { return 20 * std::log10(std::max(factor, 1e-9)); }
double both(const Stage& s, std::size_t from, std::size_t to) { return std::hypot(s.rms(from, to, 0), s.rms(from, to, 1)); }

void distances() {
    // A tone of a level that is easy to compare: .5 is 0 dB here.
    const auto level = [](float metres, Space space, float volume = 1) {
        Stage s(OFF);
        s.sounds.load("tone", wav(48000, sine(400), {}));
        s.sounds.listen({.position = {10, 2, 5}, .forward = {1, 0, 0}});
        s.sounds.play("tone", {.volume = volume, .loop = true, .at = glm::vec3(10 + metres, 2, 5), .space = space});
        s.run(.5);
        return decibel(both(s, 4800, 24000) / (.5 / std::sqrt(2.)));
    };
    near(level(0, {}), 0, .05, "at the ear a sound is as loud as recorded");
    near(level(1, {}), 0, .05, "and up to `close`");
    near(level(2, {.reach = 1000}), decibel((.5 - .001) / .999), .05, "twice as far is half as loud");
    near(level(20, {.close = 5, .reach = 1000, .air = 0}), decibel((.25 - .005) / .995), .05, "`close` moves the curve");
    near(level(25, {.curve = curves::linear, .air = 0}), decibel(25. / 49), .05, "a straight curve");
    near(level(49, {.curve = curves::flat, .air = 0}), 0, .05, "a flat curve");
    near(level(6, {.curve = [](float metres, float, float) { return metres / 12; }}), decibel(.5), .05, "a curve of the game");
    check(level(50, {}) < -150 && level(80, {}) < -150, "nothing is heard from `reach` on");
    near(level(2, {.reach = 1000}, .5f), decibel(.5 * (.5 - .001) / .999), .05, "distance and volume multiply");

    // Air takes the high tones of far sounds.
    const auto high = [](float metres, float air, float hertz) {
        Stage s(OFF);
        s.sounds.load("tone", wav(48000, sine(hertz)));
        s.sounds.listen(Listener{});
        s.sounds.play("tone", {.loop = true, .at = glm::vec3(0, 0, -metres), .space = {.reach = 1000, .curve = curves::flat, .air = air}});
        s.run(.5);
        return decibel(both(s, 4800, 24000) / (.5 / std::sqrt(2.)));
    };
    near(high(100, 1, 4000), -3, .3, "100 m of air take 3 dB at 4 kHz");
    near(high(100, 1, 200), 0, .05, "and nothing at 200 Hz");
    near(high(5, 1, 8000), 0, .05, "5 m of air take nothing");
    near(high(100, 0, 8000), 0, .05, "air can be turned off");
}
void directions() {
    // Two speakers. Forward is +x here, so +z is on the right.
    const auto from = [](glm::vec3 at, Config c, unsigned speakers = 2) {
        Stage s(c, speakers);
        s.sounds.load("tone", wav(48000, sine(500)));
        s.sounds.listen({.position = {0, 0, 0}, .forward = {1, 0, 0}});
        s.sounds.play("tone", {.loop = true, .at = at, .space = {.curve = curves::flat, .size = 0, .air = 0}});
        s.run(.3);
        std::vector<double> levels;
        for (unsigned c0 = 0; c0 < speakers; ++c0)
            levels.push_back(s.rms(4800, 14400, c0) / (.5 / std::sqrt(2.)));
        return levels;
    };
    auto l = from({5, 0, 0}, OFF);
    near(l[0], std::sqrt(.5), 1e-3, "in front, left"), near(l[1], std::sqrt(.5), 1e-3, "in front, right");
    l = from({0, 0, 5}, OFF);
    near(l[0], 0, 1e-3, "on the right, left"), near(l[1], 1, 1e-3, "on the right, right");
    l = from({0, 0, -5}, OFF);
    near(l[0], 1, 1e-3, "on the left, left"), near(l[1], 0, 1e-3, "on the left, right");
    l = from({0, 7, 0}, OFF);
    near(l[0], l[1], 1e-3, "above is in the middle");
    // 5.1 and 7.1: each speaker has its own direction, and the power is the same between them.
    const auto around = [&](double degrees, unsigned speakers) {
        const double a = degrees * TAU / 360;
        return from({float(5 * std::cos(a)), 0, float(5 * std::sin(a))}, OFF, speakers);
    };
    struct At {
        unsigned speakers;
        double degrees;
        unsigned channel;
    };
    for (const At a : {At{6, 0, 2}, {6, -30, 0}, {6, 30, 1}, {6, -110, 4}, {6, 110, 5}, {8, 0, 2}, {8, -30, 0}, {8, 30, 1}, {8, -90, 6}, {8, 90, 7}, {8, -150, 4}, {8, 150, 5}}) {
        const auto levels = around(a.degrees, a.speakers);
        for (unsigned c = 0; c < a.speakers; ++c)
            near(levels[c], c == a.channel, 2e-3, std::to_string(a.speakers) + " speakers, " + std::to_string(int(a.degrees)) + " degrees, channel " + std::to_string(c));
    }
    for (const unsigned speakers : {6u, 8u})
        for (double d = -180; d < 180; d += 17) {
            const auto levels = around(d, speakers);
            double power = 0;
            for (const double x : levels)
                power += x * x;
            near(power, 1, 5e-3, "the power of " + std::to_string(speakers) + " speakers at " + std::to_string(d));
            check(levels[3] == 0, "nothing goes to the low effects");
        }
    Stage music({}, 6);
    music.sounds.load("tone", wav(4800, sine(500), {.channels = 2}));
    music.sounds.play("tone");
    music.run(.1);
    check(music.rms(0, 4800, 0) > .3 && music.rms(0, 4800, 1) > .3 && music.rms(0, 4800, 2) == 0 && music.rms(0, 4800, 4) == 0, "music stays in the front pair");
    check(music.sounds.state().channels == 6 && music.sounds.json().find("\"channels\":6") != std::string::npos, "the state says how many speakers");
}
void headphones() {
    // A click from one side: how much later and how much quieter is it at the far ear?
    const auto click = [](glm::vec3 at) {
        Stage s(ON);
        s.sounds.load("click", wav(4800, [](auto i, auto) { return i == 1000 ? .9 : 0.; }));
        s.sounds.listen(Listener{});
        s.sounds.play("click", {.at = at, .space = {.curve = curves::flat, .air = 0}});
        s.run(.1);
        std::array<double, 2> when{}, energy{};
        for (unsigned ear = 0; ear < 2; ++ear) {
            double most = 0;
            for (std::size_t i = 0; i < s.frames(); ++i) {
                energy[ear] += double(s.at(i, ear)) * s.at(i, ear);
                most = std::max(most, std::abs(double(s.at(i, ear))));
            }
            for (std::size_t i = 1; i < s.frames() && !when[ear]; ++i) // Where the click begins, between two samples.
                if (std::abs(s.at(i, ear)) > most * .3)
                    when[ear] = double(i) - 1 + (most * .3 - std::abs(s.at(i - 1, ear))) / (std::abs(s.at(i, ear)) - std::abs(s.at(i - 1, ear)));
        }
        return std::array{(when[0] - when[1]) / 48, decibel(std::sqrt(energy[1] / energy[0])), decibel(std::sqrt((energy[0] + energy[1])) / .9)};
    };
    const auto right = click({4, 0, 0}), left = click({-4, 0, 0}), front = click({0, 0, -4}), back = click({0, 0, 4}), up = click({0, 4, 0});
    near(right[0], .69, .06, "a sound on the right reaches the left ear later, in ms"), near(left[0], -.69, .06, "and the other way round");
    check(right[1] > 8 && right[1] < 25, "it is louder in the near ear: " + std::to_string(right[1]) + " dB");
    near(left[1], -right[1], .01, "both sides are the same");
    for (const auto& middle : {front, back, up})
        near(middle[0], 0, .03, "the middle reaches both ears at once"), near(middle[1], 0, .7, "and is as loud in both");
    near(front[2], 0, 2.5, "headphones are as loud as speakers");
    // Front and back differ in their spectrum.
    const auto treble = [](glm::vec3 at, float hertz) {
        Stage s(ON);
        s.sounds.load("tone", wav(48000, sine(hertz)));
        s.sounds.listen(Listener{});
        s.sounds.play("tone", {.loop = true, .at = at, .space = {.curve = curves::flat, .air = 0}});
        s.run(.2);
        return decibel(both(s, 4800, 9600));
    };
    const double colour = treble({0, 0, -4}, 5000) - treble({0, 0, 4}, 5000);
    check(std::abs(colour) > 3, "in front and behind sound different: " + std::to_string(colour) + " dB at 5 kHz");

    // Turning headphones on and off while a tone plays makes no click, and what has no place does not change.
    Stage s(OFF);
    s.sounds.load("tone", wav(48000, sine(300, .3)));
    s.sounds.listen(Listener{});
    s.sounds.play("tone", {.loop = true, .at = glm::vec3(3, 0, -3), .space = {.curve = curves::flat}});
    s.run(.2);
    s.sounds.headphones(Headphones::on);
    s.run(.2);
    check(s.sounds.state().headphones && s.sounds.json().find("\"headphones\":true") != std::string::npos, "the state says that headphones are on");
    s.sounds.headphones(Headphones::off);
    s.run(.2);
    check(s.jump(0, s.frames()) < 2.2 * slope(300, .3), "headphones on and off without a click: " + std::to_string(s.jump(0, s.frames()) / slope(300, .3)));
    check(!s.sounds.state().headphones, "headphones are off again");
    Stage a(ON), b(OFF);
    for (auto* m : {&a, &b}) {
        m->sounds.load("tone", wav(4800, sine(300, .3), {.channels = 2}));
        m->sounds.play("tone", {.pan = .4f});
        m->run(.2);
    }
    check(a.heard == b.heard, "music is the same with headphones");
    // The last samples are still on their way to the ears when the file ends.
    Stage end(ON);
    end.sounds.load("edge", wav(960, sine(300, .5)));
    end.sounds.listen(Listener{});
    const auto voice = end.sounds.play("edge", {.at = glm::vec3(3, 0, 0)});
    end.run(.1);
    check(!end.sounds.playing(voice) && end.jump(0, end.frames()) < 2 * slope(300, .5), "a sound with headphones ends without a click");
    check(end.rms(2400, end.frames()) == 0, "and then there is silence");
}
void motion() {
    // A tone that circles the head at high speed, and one that passes through it.
    for (const bool on : {true, false})
        for (const bool through : {true, false}) {
            Stage s(on ? ON : OFF);
            s.sounds.load("tone", wav(48000, sine(200, .5)));
            s.sounds.listen(Listener{});
            const auto path = [&](double t) {
                return through ? glm::vec3(float(-5 + 10 * t), 0, 0) : glm::vec3(float(2 * std::cos(9 * t)), .5f, float(2 * std::sin(9 * t)));
            };
            const auto voice = s.sounds.play("tone", {.loop = true, .at = path(0)});
            s.run(1, 60, [&](double t) { s.sounds.move(voice, path(t)); });
            const double j = s.jump(200, s.frames()) / slope(200, .5);
            check(j < 1.6, std::string(on ? "headphones, " : "speakers, ") + (through ? "through the head" : "around the head") + " without a click: " + std::to_string(j));
        }
    // The listener may turn just as well, and a cut of the camera jumps at once.
    Stage s(OFF);
    s.sounds.load("tone", wav(48000, sine(200, .5)));
    s.sounds.listen({.forward = {1, 0, 0}, .shot = 1});
    s.sounds.play("tone", {.loop = true, .at = glm::vec3(3, 0, 0)});
    s.run(.2, 10);
    s.sounds.listen({.forward = {0, 0, -1}, .shot = 2});
    const auto cut = s.frames();
    s.run(.1, 10);
    check(s.rms(cut + 256, cut + 1216, 0) < 1e-3 && s.jump(cut, s.frames()) < 1.6 * slope(200, .5), "a cut is heard at once and without a click");
    s.sounds.listen({.forward = {1, 0, 0}, .shot = 2});
    const auto turn = s.frames();
    s.run(.1, 10);
    check(s.rms(turn + 256, turn + 1216, 0) < .2, "without one the sound glides there");

    // The distance is measured from the body, the direction from the camera.
    Stage t(OFF);
    t.sounds.load("tone", wav(48000, sine(400)));
    t.sounds.listen({.position = {0, 3, 8}, .forward = {0, 0, -1}, .body = glm::vec3(0)});
    t.sounds.play("tone", {.loop = true, .at = glm::vec3(1, 0, 0)});
    t.run(.3);
    near(decibel(both(t, 4800, 14400) / (.5 / std::sqrt(2.))), 0, .05, "a sound beside the character is near, although the camera is not");
    raysynapse::render::Perspective camera{};
    camera.eye = {0, 0, 0}, camera.forward = {0, 0, -1};
    t.sounds.listen(camera);
    t.run(.1);
}
void doppler() {
    // 20 m/s past the listener. The physical shift is from 1062 to 945 Hz.
    const auto pitch = [](float amount, bool listenerMoves, double at) {
        Stage s(OFF);
        s.sounds.load("tone", wav(48000, sine(1000)));
        s.sounds.listen(Listener{});
        const auto place = [&](double t) { return glm::vec3(0, 0, float(-60 + 20 * t)); };
        const auto voice = s.sounds.play("tone", {.loop = true, .at = listenerMoves ? glm::vec3(0) : place(0), .space = {.reach = 500, .curve = curves::flat, .doppler = amount, .air = 0}});
        s.run(6, 60, [&](double t) {
            if (listenerMoves)
                s.sounds.listen({.position = place(t)});
            else
                s.sounds.move(voice, place(t));
        });
        double best = 0, most = 0; // The strongest tone in half a second.
        for (double hertz = 880; hertz < 1130; hertz += 1)
            if (const double level = tone(s, hertz, std::size_t(at * 48000), 24000).first; level > most)
                most = level, best = hertz;
        return best;
    };
    near(pitch(1, false, 1), 1000. * 343 / 323, 1.5, "a siren that comes is higher"), near(pitch(1, false, 5), 1000. * 343 / 363, 1.5, "and lower when it goes");
    near(pitch(1, true, 1), 1000. * 363 / 343, 1.5, "a listener who comes hears it higher"), near(pitch(1, true, 5), 1000. * 323 / 343, 1.5, "and lower when leaving");
    near(pitch(0, false, 1), 1000, 1, "it is off unless the game asks for it");
    Stage jet(OFF); // 300 m/s. The physical shift is almost three octaves.
    jet.sounds.load("tone", wav(48000, sine(500))), jet.sounds.listen(Listener{});
    const auto path = [](double t) { return glm::vec3(0, 0, float(-900 + 300 * t)); };
    const auto voice = jet.sounds.play("tone", {.loop = true, .at = path(0), .space = {.reach = 5000, .curve = curves::flat, .doppler = 1, .air = 0}});
    jet.run(2, 60, [&](double t) { jet.sounds.move(voice, path(t)); });
    check(tone(jet, 500. * 343 / 43, 48000, 24000).first > .3, "a fast source has its physical shift too");
}
void cones() {
    const auto level = [](double degrees, float hertz) {
        Stage s(OFF);
        s.sounds.load("tone", wav(48000, sine(hertz)));
        s.sounds.listen({.position = {0, 0, 0}});
        const double a = degrees * TAU / 360;
        s.sounds.play("tone", {.loop = true, .at = glm::vec3(0, 0, -4), .facing = glm::vec3(float(std::sin(a)), 0, float(std::cos(a))),
                               .space = {.curve = curves::flat, .air = 0, .cone = {.inner = .5f, .outer = 1.5f, .volume = .25f, .treble = 2000}}});
        s.run(.3);
        return decibel(both(s, 4800, 14400) / (.5 / std::sqrt(2.)));
    };
    near(level(0, 300), 0, .05, "in front of a speaker"), near(level(20, 300), 0, .05, "within the inner angle");
    near(level(180, 200), decibel(.25), .1, "behind a speaker"), near(level(57.2958, 200), decibel(1 - .75 / 2), .1, "between the two angles");
    near(level(180, 2000), decibel(.25) - 3, .3, "behind it high tones are cut");
}
void anyFrameRate() { // The same ride at different frame rates: the level over time stays within a limit.
    const auto ride = [](double fps) {
        Stage s(OFF);
        s.sounds.load("tone", wav(48000, sine(400)));
        s.sounds.listen(Listener{});
        const auto place = [](double t) { return glm::vec3(float(-20 + 20 * t), 0, -3); };
        const auto voice = s.sounds.play("tone", {.loop = true, .at = place(0)});
        s.run(2, fps, [&](double t) { s.sounds.move(voice, place(t)); });
        std::vector<double> levels;
        for (std::size_t i = 2400; i + 2400 < s.frames(); i += 2400)
            levels.push_back(decibel(both(s, i, i + 2400)));
        return levels;
    };
    const auto reference = ride(240);
    for (const double fps : {30., 60., 144.}) {
        const auto other = ride(fps);
        double worst = 0;
        for (std::size_t i = 0; i < reference.size(); ++i)
            worst = std::max(worst, std::abs(other[i] - reference[i]));
        check(worst < 1, "a car that passes at 20 m/s sounds the same at " + std::to_string(int(fps)) + " frames a second: " + std::to_string(worst) + " dB");
        std::printf("sound: %3.0f frames a second are within %.2f dB of 240\n", fps, worst);
    }
}
void placeMistakes() {
    Stage s;
    s.sounds.load("tone", wav(48000, sine(400)));
    const auto voice = s.sounds.play("tone", {.loop = true, .at = glm::vec3(3, 0, 0)});
    check(!s.sounds.play("tone", {.at = glm::vec3(NAN, 0, 0)}) && complains(s, "Play::at or Play::facing is not finite"), "a broken place is refused");
    check(!s.sounds.move(voice, glm::vec3(0, INFINITY, 0)) && s.sounds.playing(voice), "and so is a broken move");
    s.run(1.5);
    check(complains(s, "Call listen(camera)"), "a missing listener is named");
    s.sounds.listen({.position = {NAN, 0, 0}});
    check(complains(s, "previous listener is kept"), "a broken listener is refused");
    s.sounds.listen({.position = {3, 0, 0}, .forward = {0, 1, 0}, .up = {0, 1, 0}}); // No side to turn to, and at the sound itself.
    s.run(.2);
    s.sounds.listen({.position = {3, 0, 0}, .forward = {0, 0, 0}, .up = {0, 0, 0}});
    s.run(.2);
    check(both(s, s.frames() - 4800, s.frames()) > .3, "a listener without a direction still hears");
    // Extreme and invalid values of Space.
    s.sounds.play("tone", {.at = glm::vec3(1), .facing = glm::vec3(0), .space = {.close = -1, .reach = NAN, .curve = nullptr, .size = -5, .doppler = INFINITY, .air = -1,
                                                                               .cone = {.inner = 9, .outer = -9, .volume = NAN, .treble = 0}}});
    s.run(.2);
    check(std::ranges::all_of(s.heard, [](float x) { return std::isfinite(x); }), "no setting breaks the mix");
    // A sound without a place can get one.
    Stage late(OFF);
    late.sounds.load("tone", wav(48000, sine(200, .5)));
    late.sounds.listen(Listener{});
    const auto free = late.sounds.play("tone", {.loop = true});
    late.run(.1);
    check(late.sounds.move(free, glm::vec3(1, 0, 0)), "a playing sound can move to a place");
    late.run(.1);
    check(late.rms(7200, 9600, 0) < 1e-3 && late.jump(200, late.frames()) < 1.6 * slope(200, .5), "and goes there without a click");
}
void loudness() {
    Stage s;
    s.sounds.load("tone", wav(48000, sine(220, .9)));
    for (int i = 0; i < 200; ++i)
        s.sounds.play("tone", {.pitch = 1 + float(i) * .01f, .loop = true});
    s.run(1);
    check(s.peak() <= core::CEILING + 1e-6f, "200 loud sounds stay below -1 dBFS: " + std::to_string(s.peak()));
    check(s.peak() > .8f, "and use what there is");
    s.sounds.update(0);
    s.mix(28800);
    s.sounds.update(0);
    check(s.sounds.state().limited < -20, "the state says how much was taken off: " + std::to_string(s.sounds.state().limited));
    check(s.sounds.state().playing == 200 && s.sounds.state().heard == 64, "the state counts voices, and 64 of them are mixed");
    for (const float ceiling : {.5f, 0.f}) {
        Stage other(Config{.ceiling = ceiling});
        other.sounds.load("tone", wav(48000, sine(220, .9)));
        for (int i = 0; i < 20; ++i)
            other.sounds.play("tone", {.loop = true});
        other.run(.5);
        if (ceiling > 0)
            check(other.peak() <= ceiling + 1e-6f && other.peak() > ceiling * .9f, "Config::ceiling sets the peak level: " + std::to_string(other.peak()));
        else
            check(other.peak() > 10 && other.sounds.state().limited == 0, "0 turns the limiter off: " + std::to_string(other.peak()));
    }
}
void settings() {
    const auto refusal = [](Config c) -> std::string {
        c.output = offline();
        try {
            const Mixer mixer(c);
        } catch (const std::invalid_argument& e) {
            return e.what();
        }
        return "accepted";
    };
    check(refusal({.voices = 0}).starts_with("Config::voices is 0. It must be from 1"), "no voices are refused: " + refusal({.voices = 0}));
    check(refusal({.streams = 0}).starts_with("Config::streams is 0. It must be from 1"), "no streams are refused: " + refusal({.streams = 0}));
    for (const float ceiling : {-1.f, 1.5f, NAN})
        check(refusal({.ceiling = ceiling}).starts_with("Config::ceiling is"), "a ceiling outside of 0 to 1 is refused");
    check(refusal({.voices = 1, .streams = 1, .ceiling = 1}) == "accepted" && refusal({}) == "accepted", "the smallest mixer works");

#ifdef __EMSCRIPTEN__
    // The speakers of a page need a sound module of their own, whose memory is fixed. It is checked before one starts.
    for (const auto& [config, name] : {std::pair{Config{.streams = 9000}, "Config::streams is 9000. "}, std::pair{Config{.voices = 4'000'000}, "Config::voices is 4000000. "}})
        try {
            const Mixer page(config);
            check(false, std::string("a page is refused: ") + name);
        } catch (const std::invalid_argument& e) {
            check(std::string_view(e.what()).starts_with(name) && std::string_view(e.what()).find(" 512 MB") != std::string_view::npos, std::string("the limit of a page is named: ") + e.what());
        }
#endif
    Stage crowd(Config{.voices = 5000});
    crowd.sounds.load("tone", wav(4800, sine(300)));
    for (int i = 0; i < 5000; ++i)
        crowd.sounds.play("tone", {.volume = .01f, .loop = true, .priority = i < 4999 ? Priority::normal : Priority::vital});
    crowd.run(.1);
    check(crowd.sounds.state().playing == 5000 && crowd.sounds.problems().empty(), "5000 voices play: " + std::to_string(crowd.sounds.state().playing));
    check(std::ranges::any_of(crowd.sounds.voices(), [](const Heard& h) { return h.heard && h.voice.slot == 4999; }), "and the last one is heard");
}
// Groups, rules, mixes and held groups grow with the game, and what plays already does not change.
void growing() {
    const auto scene = [](bool more) {
        auto stage = std::make_unique<Stage>();
        auto& s = *stage;
        s.sounds.load("tone", wav(48000, sine(300, .3))), s.sounds.load("words", wav(48000, sine(1000, .2)));
        const auto held = s.sounds.group("held");
        s.sounds.hold(held, .1f), s.sounds.duck(held, groups::speech, {.attack = 1, .from = 200}), s.sounds.save("far", {{groups::effects, .5f, 900}});
        s.sounds.blend("far", .5f, .6f);
        s.sounds.play("tone", {.loop = true, .group = held}), s.sounds.play("words", {.loop = true, .group = groups::speech});
        s.run(.3);
        for (int i = 0; more && i < 100; ++i) {
            const auto group = s.sounds.group("more " + std::to_string(i));
            check(s.sounds.hold(group, .9f) && s.sounds.duck(group, groups::menus, {.volume = .5f, .attack = .01f, .hold = .01f, .release = .01f, .from = i < 99 ? 2000.f : 0.f}) &&
                      s.sounds.save("mix " + std::to_string(i), {{group, .5f}}), "each of them is accepted");
        }
        s.run(.5);
        return stage;
    };
    const auto few = scene(false), many = scene(true);
    check(few->heard == many->heard && many->sounds.problems().empty(), "100 more groups, rules and mixes change nothing that plays");
    auto& s = *many;
    s.sounds.blend("far", 0, 0), s.sounds.stop(groups::all, 0), s.run(1);
    const auto last = s.sounds.group("more 99");
    s.sounds.play("tone", {.loop = true, .group = last});
    const auto level = [&] {
        s.run(.5);
        return tone(s, 300, s.frames() - 9600, 9600).first / (.3 / std::sqrt(2.));
    };
    near(level(), 1, .01, "the last of 100 groups is heard");
    s.sounds.blend("mix 99", 1, 0), near(level(), .5, .01, "the last of 100 mixes changes it"), s.sounds.blend("mix 99", 0, 0);
    s.sounds.hold(last, .05f), near(level(), .05 / (.3 / std::sqrt(2.)), .02, "it is held at a level of its own"), s.sounds.hold(last, 1), s.run(2);
    s.sounds.play("words", {.loop = true, .group = groups::menus}), near(level(), .5, .01, "and the last of 100 rules lowers it");
    s.sounds.stop(groups::menus, 0), s.out->restart(), near(level(), 1, .01, "a mixer that starts again has them all");
}
// Tables that another thread prepared. The mixer takes their memory and gives its own back.
void handover() {
    core::Core plain, grown;
    const auto file = wav(4800, sine(300));
    Pcm pcm;
    check(decode(file, pcm).empty(), "a file is read");
    core::Core::Tables tables({.groups = 64, .rules = 32, .mixes = 32, .lanes = 16});
    const auto two = [](const void* p, std::uint32_t (&to)[2]) { const auto a = std::uint64_t(reinterpret_cast<std::uintptr_t>(p)); to[0] = std::uint32_t(a), to[1] = std::uint32_t(a >> 32); };
    for (auto* c : {&plain, &grown}) {
        std::vector<std::uint32_t> words;
        core::Attach a{.version = 1, .frames = pcm.frames, .channels = 1, .loudness = pcm.loudness, .peak = pcm.peak};
        two(pcm.samples.data(), a.address);
        core::put(words, core::Op::beat, core::Beat{1}), core::put(words, core::Op::attach, a), core::put(words, core::Op::cap, core::Cap{2, .2f});
        core::put(words, core::Op::start, core::Start{.version = 1, .soundVersion = 1, .group = 2, .loop = 1});
        c->take(words);
    }
    core::Grow size{.groups = 64, .rules = 32, .mixes = 32, .lanes = 16};
    two(&tables, size.address);
    bool same = true;
    for (int block = 0; block < 200; ++block) {
        if (block == 50) {
            std::vector<std::uint32_t> words;
            core::put(words, core::Op::grow, size);
            (void)plain.mix();
            const float* last = grown.mix();
            const std::vector<float> kept(last, last + 2 * core::BLOCK);
            grown.take(words);
            check(std::ranges::any_of(kept, [](float x) { return x != 0; }), "the last block has a sound");
            check(std::equal(kept.begin(), kept.end(), last), "the last block stays valid while the tables grow");
        }
        const float *one = plain.mix(), *other = grown.mix();
        same &= std::equal(one, one + 2 * core::BLOCK, other);
    }
    check(same, "the mix goes on bit for bit in larger tables");
    core::Event e;
    check(grown.events({&e, 1}) == 1 && e.what == core::What::grown && e.voice == size.address[0] && e.version == size.address[1], "the old ones are given back");
    check(tables.buses.size() == core::Grow{}.groups && tables.lanes.size() == core::Grow{}.lanes + 1, "with the memory that the mixer had");
}
void treble() { // 12 dB for each octave, on a voice or on its group.
    const auto level = [](double hertz, bool group) {
        Stage s;
        s.sounds.load("tone", wav(48000, sine(hertz)));
        const auto inner = s.sounds.group("inner");
        s.sounds.play("tone", {.treble = group ? 24000.f : 1000.f, .loop = true, .group = inner});
        if (group)
            s.sounds.treble(groups::effects, 1000, 0), s.sounds.treble(inner, 5000, 0);
        s.run(.3);
        return decibel(both(s, 4800, 14400) / (.5 / std::sqrt(2.)));
    };
    for (const bool group : {false, true}) {
        const std::string who = group ? "a group" : "a voice";
        near(level(100, group), 0, .05, who + " that is muffled keeps low tones");
        near(level(1000, group), -3, .1, who + " is 3 dB down at the edge"), near(level(4000, group), -24.3, .5, who + " is 24 dB down two octaves higher");
    }
    Stage s;
    s.sounds.load("tone", wav(48000, sine(2000)));
    const auto voice = s.sounds.play("tone", {.loop = true});
    s.run(.1);
    s.sounds.treble(voice, 300, .1f), s.run(.2), s.sounds.treble(voice, 24000, .1f), s.run(.2);
    check(s.jump(200, s.frames()) < 1.05 * slope(2000, .5), "a tone is muffled and opened without a click");
    near(both(s, s.frames() - 4800, s.frames()), .5 / std::sqrt(2.), .001, "and is as before afterwards");
}
void ducking() {
    const auto play = [](double fps, float speechVolume, const std::function<void(Stage&, double)>& each = {}) {
        auto stage = std::make_unique<Stage>();
        auto& s = *stage;
        s.sounds.load("music", wav(48000, sine(440, .3)));
        // A second of speech with a pause of 0.3 s in it.
        s.sounds.load("speech", wav(48000, [](auto i, auto) { return i > 16800 && i < 31200 ? 0. : .3 * std::sin(TAU * 1500 * i / 48000); }));
        check(s.sounds.duck(groups::music, groups::speech, {.volume = .25f, .attack = .1f, .hold = .4f, .release = .5f}), "a rule is taken");
        s.sounds.play("music", {.loop = true, .group = groups::music});
        s.sounds.play("speech", {.volume = speechVolume, .delay = 1, .group = groups::speech});
        s.run(3.4, fps, [&](double t) { if (each) each(s, t); });
        return stage;
    };
    const auto music = [](const std::unique_ptr<Stage>& stage, double at) { return tone(*stage, 440, std::size_t(at * 48000), 4800).first / (.3 / std::sqrt(2.)); };
    const auto s = play(60, 1);
    near(music(s, .8), 1, .001, "music plays as it is before anybody speaks"), near(music(s, 1.15), .25, .003, "it is down 0.1 s after the first word");
    near(music(s, 1.5), .25, .003, "stays down in a pause"), near(music(s, 2.2), .25, .003, "and shortly after the last word");
    near(music(s, 3.1), 1, .003, "then it comes back");
    check(music(s, 2.6) > .3 && music(s, 2.6) < .95, "slowly");
    near(music(play(60, .003f), 1.3), 1, .001, "speech that is far away changes nothing");
    near(music(play(60, 1, [](Stage& t, double) { t.sounds.volume(groups::speech, 0, 0); }), 1.3), 1, .001, "speech that was turned off changes nothing");
    const auto slow = play(12, 1);
    double worst = 0;
    for (std::size_t i = 0; i < std::min(s->heard.size(), slow->heard.size()); ++i)
        worst = std::max(worst, std::abs(double(s->heard[i]) - slow->heard[i]));
    check(worst == 0, "the frame rate does not matter: " + std::to_string(worst));
    bool ended = false;
    const auto off = play(60, 1, [&](Stage& t, double at) {
        if (at > 1.2 && !std::exchange(ended, true)) {
            near(t.sounds.state().ducked, decibel(.25), .1, "the state says how much music is down");
            t.sounds.duck(groups::music, groups::speech, {.volume = 1});
        }
    });
    near(music(off, 1.75), 1, .003, "a rule that ends lets go");
    double steepest = 0; // Of the level from one millisecond to the next.
    for (double t = 1.18; t < 1.8; t += .01)
        steepest = std::max(steepest, std::abs(music(off, t + .01) - music(off, t)));
    check(steepest < .04, "without a jump: " + std::to_string(steepest));
    Mixer m(Config{.output = offline()});
    const auto shout = m.group("shout", groups::speech);
    check(!m.duck(groups::speech, shout) && !m.duck(groups::all, groups::speech) && !m.duck(groups::music, groups::music) && m.problems().size() == 3, "a rule that turns itself down is refused");
    check(m.duck(groups::music, shout), "a group below another can be listened for");
}
// The highest point of the curve through the samples, which is what speakers play.
float highest(const Stage& s, std::size_t from, std::size_t to) {
    double most = 0;
    to = std::min(to, s.frames());
    for (unsigned side = 0; side < 2; ++side)
        for (auto i = from; i < to; ++i)
            most = std::max(most, std::abs(double(s.at(i, side))));
    const double near = most * .6; // Lower samples have no higher point beside them.
    for (unsigned side = 0; side < 2; ++side)
        for (auto i = std::max<std::size_t>(from, 16); i + 17 < to; ++i)
            for (unsigned q = 1; q < 8 && std::max(std::abs(double(s.at(i, side))), std::abs(double(s.at(i + 1, side)))) > near; ++q) {
                double sum = 0;
                for (int t = -15; t <= 16; ++t) {
                    const double x = double(t) - q / 8., turn = std::numbers::pi * x;
                    sum += double(s.at(std::size_t(std::ptrdiff_t(i) + t), side)) * std::sin(turn) / turn * (.5 + .5 * std::cos(turn / 16.5));
                }
                most = std::max(most, std::abs(sum));
            }
    return float(most);
}
void holding() {
    // Music, and sixteen blows at once in a group of their own.
    const auto blow = [](std::uint32_t i, std::uint32_t) { return .9 * std::exp(-double(i) / 5000) * (.7 * std::sin(TAU * 90 * i / 48000) + .3 * std::sin(TAU * 1700 * i / 48000)); };
    const auto scene = [&](float level, unsigned blows, double fps = 60) {
        auto stage = std::make_unique<Stage>();
        auto& s = *stage;
        s.sounds.load("music", wav(48000, sine(440, .25))), s.sounds.load("blow", wav(24000, blow));
        const auto fight = s.sounds.group("fight");
        if (level < 1)
            check(s.sounds.hold(fight, level), "a group is held");
        s.sounds.play("music", {.loop = true, .group = groups::music});
        s.run(.5, fps);
        for (unsigned i = 0; i < blows; ++i)
            s.sounds.play("blow", {.volume = .7f, .group = fight});
        s.run(.8, fps);
        return stage;
    };
    const auto music = [](const Stage& s) { return tone(s, 440, 24000 + 480, 4800).first / (.25 / std::sqrt(2.)); };
    const auto loose = scene(1, 16), tight = scene(decibels(-7), 16), one = scene(decibels(-7), 1), none = scene(1, 1);
    check(decibel(music(*loose)) < -3, "sixteen blows press the music down: " + std::to_string(decibel(music(*loose))));
    near(decibel(music(*tight)), 0, .5, "and not when their group is held");
    check(highest(*tight, 24000, 40000) < decibels(-7) + .26f, "the sum is no louder than the level and the music");
    std::size_t other = 0;
    for (std::size_t i = 0; i < 20000; ++i)
        other += one->at(i) != none->at(i);
    check(!other, "a group that is held changes nothing else");
    const auto slow = scene(decibels(-7), 16, 24);
    check(slow->heard == tight->heard, "the frame rate does not matter");

    // Alone: the level is kept between two samples too, at every pitch, and what lies below it passes as it is.
    for (const double hertz : {60., 1000., 7000., 12000.}) {
        Stage s;
        s.sounds.load("tone", wav(48000, [&](auto i, auto) { return .7 * std::sin(TAU * hertz * i / 48000 + .785); }));
        s.sounds.hold(groups::effects, .25f);
        for (int i = 0; i < 6; ++i)
            s.sounds.play("tone", {.pitch = 1 + float(i) * .013f, .loop = true});
        s.run(.6);
        const float top = highest(s, 0, s.frames());
        check(top < .25f * 1.03f && top > .2f, "a held group keeps its level at " + std::to_string(int(hertz)) + " Hz: " + std::to_string(top));
        check(s.sounds.state().held < -3 && s.sounds.state().limited == 0, "the state says by how much it is held: " + std::to_string(s.sounds.state().held));
    }
    Stage quiet, plain;
    for (auto* s : {&quiet, &plain}) {
        s->sounds.load("noise", wav(24000, [random = std::minstd_rand(4)](auto, auto) mutable { return double(random() % 2001) / 5000 - .2; }));
        if (s == &quiet)
            s->sounds.hold(groups::effects, .5f);
        s->sounds.play("noise"), s->run(.7);
    }
    std::size_t wrong = 0;
    for (std::size_t i = 0; i + core::Press::LATE < plain.frames(); ++i)
        wrong += quiet.at(i + core::Press::LATE) != plain.at(i);
    check(!wrong && quiet.sounds.state().held == 0, "a sound below the level passes bit for bit, 2 ms later: " + std::to_string(wrong));

    // It begins, changes and ends under a tone without a click.
    Stage s;
    s.sounds.load("tone", wav(48000, sine(200, .8)));
    s.sounds.play("tone", {.loop = true});
    s.run(.3);
    const auto then = [&](float level, double seconds) {
        const auto from = s.frames();
        s.sounds.hold(groups::effects, level), s.run(seconds);
        check(s.jump(from, s.frames()) < 1.15 * slope(200, .8 / std::sqrt(2.) ), "no click at a level of " + std::to_string(level) + ": " + std::to_string(s.jump(from, s.frames()) / slope(200, .8 / std::sqrt(2.))));
        return highest(s, s.frames() - 4800, s.frames());
    };
    near(then(.2f, .4), .2, .004, "a tone that plays already is held"), near(then(.4f, .8), .4, .008, "a new level counts");
    near(then(1, 2.5), .8 / std::sqrt(2.), .001, "and without one it is as before");
    const auto from = s.frames();
    s.run(.2);
    near(tone(s, 200, from, 9600).first, .8 / std::sqrt(2.), .001, "and stays so");

    // The level counts before the volumes of the groups above, and one held group can lie in another.
    Stage deep;
    deep.sounds.load("tone", wav(48000, sine(300, .9)));
    const auto outer = deep.sounds.group("outer"), inner = deep.sounds.group("inner", outer), beside = deep.sounds.group("beside", outer);
    deep.sounds.hold(outer, .4f), deep.sounds.hold(inner, .1f), deep.sounds.volume(groups::effects, .5f, 0);
    const auto first = deep.sounds.play("tone", {.loop = true, .group = inner});
    deep.run(.5);
    near(highest(deep, 9600, 24000), .05, .002, "the inner group is held at its level, times the volume above");
    deep.sounds.play("tone", {.pitch = 1.3f, .loop = true, .group = beside}), deep.sounds.stop(first, 0);
    deep.run(.5);
    near(highest(deep, 38400, 48000), .2, .006, "and the outer one at its own");

    // With headphones, places and the echo of a room, which goes down as far as the sounds do.
    for (const auto ears : {Headphones::on, Headphones::off}) {
        const auto room = [&](float level) {
            auto stage = std::make_unique<Stage>(Config{.headphones = ears});
            auto& t = *stage;
            t.sounds.load("tone", wav(24000, sine(500, .2)));
            t.sounds.listen(Listener{}), t.sounds.rooms({}, {.seconds = 1, .volume = .5f}), t.sounds.hold(groups::effects, level);
            for (int i = 0; i < 3; ++i)
                t.sounds.play("tone", {.at = glm::vec3(float(i) - 1, 0, -1)});
            t.run(3);
            return std::array{both(t, 14400, 19200), both(t, 28800, 48000), both(t, t.frames() - 4800, t.frames())};
        };
        const auto open = room(1), held = room(.05f);
        near(decibel(held[1] / open[1]), decibel(held[0] / open[0]), 1, "the echo of a held group goes down with it"), check(held[0] < open[0] * .5 && held[1] > 1e-5, "and is there");
        check(held[2] < 1e-5, "until it rang out");
    }

    Mixer m(Config{.output = offline()});
    check(!m.hold(groups::music, 0) && !m.hold(groups::music, 2) && !m.hold(groups::music, NAN) && !m.hold(Group{99}, .5f), "a level that is none is refused");
    check(m.problems().size() == 1 && m.problems()[0].sound == "hold(music)" && m.problems()[0].times == 3, "and named");
}
void highTones() { // A duck that leaves the low tones alone.
    const auto level = [](double hertz, const Duck& how, bool two = false) {
        Stage s;
        s.sounds.load("tone", wav(48000, sine(hertz, .3))), s.sounds.load("words", wav(48000, sine(1500, .02)));
        const auto cars = s.sounds.group("cars");
        s.sounds.duck(cars, groups::speech, how);
        if (two)
            s.sounds.duck(cars, groups::menus, how), s.sounds.play("words", {.loop = true, .group = groups::menus});
        s.sounds.play("tone", {.loop = true, .group = cars}), s.sounds.play("words", {.loop = true, .group = groups::speech});
        s.run(1);
        check(s.jump(200, s.frames()) < 1.08 * (slope(hertz, .3 / std::sqrt(2.)) + slope(1500, .04)), "without a click at " + std::to_string(int(hertz)) + " Hz");
        return decibel(tone(s, hertz, 24000, 9600).first / (.3 / std::sqrt(2.)));
    };
    const Duck radio{.volume = .4f, .attack = .02f, .from = 2500};
    for (const double hertz : {60., 700., 1700., 2500.})
        near(level(hertz, radio), 0, .5, "a tone of " + std::to_string(int(hertz)) + " Hz stays");
    for (const double hertz : {6000., 9000., 15000.})
        near(level(hertz, radio), decibel(.4), .5, "one of " + std::to_string(int(hertz)) + " Hz goes down");
    near(level(9000, radio, true), decibel(.4), .5, "two rules do not add up");
    check(level(10000, {.volume = 0, .attack = .02f, .from = 2500}) < -35, "none of it is left when the volume is 0");
    near(level(9000, {.volume = .4f, .attack = .02f}), decibel(.4), .05, "without `from` all tones go down");

    // Without input in `under` the group passes bit-exact.
    Stage with, without;
    for (auto* s : {&with, &without}) {
        s->sounds.load("noise", wav(24000, [random = std::minstd_rand(4)](auto, auto) mutable { return double(random() % 2001) / 5000 - .2; }));
        if (s == &with)
            s->sounds.duck(groups::effects, groups::speech, {.from = 1000});
        s->sounds.play("noise"), s->run(.6);
    }
    check(with.heard == without.heard, "a rule that waits changes nothing");
}
void mixes() {
    Stage s;
    s.sounds.load("low", wav(48000, sine(200, .2))), s.sounds.load("high", wav(48000, sine(6000, .2)));
    for (const char* name : {"low", "high"})
        s.sounds.play(name, {.loop = true, .group = groups::effects});
    const auto levels = [&] {
        const auto from = s.frames();
        s.run(.2);
        return std::pair(tone(s, 200, from + 2400, 4800).first / (.2 / std::sqrt(2.)), tone(s, 6000, from + 2400, 4800).first / (.2 / std::sqrt(2.)));
    };
    s.sounds.volume(groups::effects, .8f, 0);
    check(s.sounds.save("under water", {{groups::effects, .5f, 600}}) && s.sounds.save("menu", {{groups::all, .5f}}), "mixes are saved");
    auto [low, high] = levels();
    near(low, .8, .001, "a saved mix does nothing before it is used"), near(high, .8, .001, "at any tone");
    check(s.sounds.blend("under water", 1, .1f), "it is blended in");
    s.run(.1);
    std::tie(low, high) = levels();
    near(low, .4 / std::sqrt(1 + std::pow(1 / 3., 4)), .001, "a mix goes on top of the volume that was chosen"), check(high < .01, "and muffles: " + std::to_string(high));
    near(s.sounds.volume(groups::effects), .8, 1e-6, "which stays what it was");
    s.sounds.blend("menu", .5f, 0);
    std::tie(low, high) = levels();
    near(low, .3, .002, "two mixes work together, one of them by half");
    s.sounds.blend("under water", 0, .1f), s.sounds.blend("menu", 0, .1f);
    s.run(.1);
    std::tie(low, high) = levels();
    near(low, .8, .001, "and are gone again"), near(high, .8, .001, "with all high tones");
    s.sounds.blend("menu", 1, 0), s.sounds.save("menu", {{groups::music, .5f}});
    std::tie(low, high) = levels();
    near(low, .8, .001, "a mix that is saved again forgets what it did");
    check(s.jump(200, s.frames()) < 1.1 * (slope(200, .2) + slope(6000, .2)), "nothing clicks");
    check(!s.sounds.blend("menus") && s.sounds.problems().back().message.find("under water, menu") != std::string::npos, "a wrong name lists the right ones");
}
void levels() {
    // The test signals of EBU Tech 3341 for a meter: 1 kHz at some dBFS for some seconds.
    struct Part {
        double seconds, front, centre = -200, back = -200;
    };
    const auto meter = [](const std::vector<Part>& parts, unsigned channels = 2) {
        core::Meter m;
        std::vector<float> block(std::size_t(channels) * core::BLOCK);
        std::uint64_t i = 0;
        double until = 0;
        for (const auto& p : parts)
            for (until += p.seconds * 48000; double(i) < until; i += core::BLOCK) {
                for (unsigned c = 0; c < channels; ++c)
                    for (unsigned k = 0; k < core::BLOCK; ++k)
                        block[c * core::BLOCK + k] = float(std::pow(10, (c < 2 ? p.front : c == 2 ? p.centre : c == 3 ? 0 : p.back) / 20) * std::sin(TAU * 1000 * double(i + k) / 48000));
                m.add(block.data(), channels);
            }
        return m;
    };
    near(meter({{20, -23}}).whole, -23, .1, "EBU 1: a tone at -23"), near(meter({{20, -33}}).whole, -33, .1, "EBU 2: a tone at -33");
    near(meter({{20, -23}}).recent, -23, .1, "EBU 1: over 3 seconds");
    near(meter({{10, -36}, {60, -23}, {10, -36}}).whole, -23, .1, "EBU 3: quiet parts do not count");
    near(meter({{10, -72}, {10, -36}, {60, -23}, {10, -36}, {10, -72}}).whole, -23, .1, "EBU 4: neither does silence");
    near(meter({{20, -26}, {20.1, -20}, {20, -26}}).whole, -23, .1, "EBU 5: loud and quiet");
    near(meter({{20, -28, -24, -30}}, 6).whole, -23, .1, "EBU 6: 5.1 without the low effects");
    check(meter({{5, -200}}).whole == -70, "silence has no loudness");

    // Files of any loudness come out alike.
    Stage s;
    s.sounds.load("quiet", wav(96000, sine(1000, .02))), s.sounds.load("loud", wav(96000, sine(1000, .9)));
    s.sounds.load("spiky", wav(96000, [](auto i, auto) { return i % 4800 ? .02 * std::sin(TAU * 1000 * i / 48000) : .9; }));
    const auto heard = [&](const char* name, float target) {
        s.sounds.level(groups::speech, target);
        s.sounds.play(name, {.group = groups::speech});
        s.run(.1);
        s.sounds.measure();
        s.run(1.5);
        s.sounds.update(0);
        const auto now = s.sounds.state();
        s.sounds.stop(groups::all, 0), s.run(.2);
        return now;
    };
    near(heard("quiet", -24).loudness, -24, .1, "a quiet file is turned up"), near(heard("loud", -24).loudness, -24, .1, "a loud one down");
    near(heard("loud", -30).loudnessNow, -30, .1, "to the loudness of its group");
    near(heard("quiet", 0).limited, 0, .01, "never so far that it would be limited"), check(heard("spiky", -10).limited == 0, "not even with loud peaks");
    near(heard("loud", 0).loudness, s.sounds.info(s.sounds.load("loud")).loudness, .1, "and 0 plays files as they are");
    check(s.sounds.json().find("\"loudness\":") != std::string::npos, "tools can read it");
}
void many() {
    // A voice that is not mixed advances silently and resumes at the exact sample.
    const auto noise = wav(30011, [r = std::minstd_rand(3)](auto, auto) mutable { return double(r() % 2001) / 4000 - .25; });
    for (const float pitch : {1.f, 1.37f}) {
        const auto play = [&](bool away) {
            auto stage = std::make_unique<Stage>(OFF);
            auto& s = *stage;
            s.sounds.load("noise", noise);
            s.sounds.listen(Listener{});
            const auto voice = s.sounds.play("noise", {.pitch = pitch, .loop = true, .at = glm::vec3(0, 0, -1), .space = {.air = 0}});
            s.run(3, 60, [&](double t) {
                s.sounds.move(voice, {0, 0, away && t > .5 && t < 2.2 ? -80 : -1});
                if (t > .8 && t < 2)
                    check(s.sounds.state().playing == 1 && s.sounds.state().heard == unsigned(!away), "a sound out of reach plays on and is not mixed");
                s.sounds.pitch(voice, t > 1 && t < 1.5 ? pitch * 1.2f : pitch, .1f);
            });
            return stage;
        };
        const auto here = play(false), back = play(true);
        double worst = 0;
        for (std::size_t i = std::size_t(2.3 * 48000) * 2; i < here->heard.size(); ++i)
            worst = std::max(worst, std::abs(double(here->heard[i]) - back->heard[i]));
        check(worst == 0, "it comes back to the sample at pitch " + std::to_string(pitch) + ": " + std::to_string(worst));
        check(back->rms(48000, 96000) == 0, "and is silent in between");
    }
    Stage end(OFF);
    end.sounds.load("noise", noise);
    const auto brief = end.sounds.play("noise", {.volume = 0});
    end.run(.6);
    check(end.sounds.playing(brief), "a silent sound takes as long as a loud one");
    end.run(.06);
    check(!end.sounds.playing(brief), "and ends when it is over");

    // More than can be mixed: priority first, then loudness. The choice is stable.
    Stage s(Config{.heard = 8});
    s.sounds.load("low", wav(48000, sine(150, .5))), s.sounds.load("word", wav(48000, sine(1000, .5))), s.sounds.load("other", wav(48000, sine(2500, .5)));
    for (int i = 0; i < 40; ++i)
        s.sounds.play("low", {.volume = .1f, .loop = true});
    s.run(.1);
    const auto start = s.frames();
    s.sounds.play("word", {.volume = .02f, .loop = true, .group = groups::speech});
    s.sounds.play("other", {.volume = .05f, .loop = true});
    s.run(.5);
    check(s.sounds.state().heard == 8 && s.sounds.state().playing == 42, "eight are mixed: " + std::to_string(s.sounds.state().heard));
    near(tone(s, 1000, s.frames() - 9600, 9600).first, .02 * .5 / std::sqrt(2.), 1e-4, "quiet speech is among them");
    near(tone(s, 2500, s.frames() - 9600, 9600).first, 0, 1e-4, "a quiet effect is not");
    near(tone(s, 150, s.frames() - 9600, 9600).first, 7 * .05 / std::sqrt(2.), 1e-3, "the other places go to loud effects");
    check(s.jump(start, s.frames()) < 1.3 * (slope(150, .5 * .8) + slope(1000, .01)), "and nothing clicks");
    const auto later = s.sounds.play("other", {.volume = .4f, .loop = true, .priority = Priority::low});
    s.run(.1);
    near(tone(s, 2500, s.frames() - 2400, 2400).first, 0, 1e-3, "a loud sound of low priority waits");
    s.sounds.stop(groups::effects), s.sounds.play(s.sounds.load("other"), {.volume = .4f, .loop = true, .priority = Priority::low});
    s.run(.2);
    check(!s.sounds.playing(later) && tone(s, 2500, s.frames() - 4800, 4800).first > .1, "until there is room");
}
void limits() {
    using Stop = Limit::Stop;
    const auto stage = [](const Limit& limit) {
        auto s = std::make_unique<Stage>(OFF);
        s->sounds.load("step", wav(48000, sine(300, .5))), s->sounds.load("shot", wav(48000, sine(500, .5)));
        s->sounds.limit("step", limit);
        return s;
    };
    auto s = stage({.copies = 2});
    const auto loud = s->sounds.play("step", {.volume = .8f, .loop = true}), quiet = s->sounds.play("step", {.volume = .2f, .loop = true});
    s->run(.05);
    check(!s->sounds.play("step", {.volume = .1f}), "a new copy that is the quietest does not start");
    const auto third = s->sounds.play("step", {.volume = .5f, .loop = true});
    check(third && s->sounds.playing(loud) && !s->sounds.playing(quiet) && s->sounds.playing(third), "a louder one takes the place of the quietest");
    check(bool(s->sounds.play("shot")), "other sounds are not limited");
    s->run(.1);
    const auto now = s->sounds.state();
    check(now.skipped == 1 && now.replaced == 1 && now.playing == 3 && s->sounds.problems().empty(), "the state counts both, and neither is a problem");
    check(s->jump(200, s->frames()) < 1.3 * (slope(300, .8) + slope(500, .5)), "making room does not click");
    s = stage({.copies = 2, .stop = Stop::oldest});
    const auto first = s->sounds.play("step", {.loop = true}), second = s->sounds.play("step", {.volume = .1f, .loop = true}), next = s->sounds.play("step", {.volume = .01f, .loop = true});
    check(!s->sounds.playing(first) && s->sounds.playing(second) && s->sounds.playing(next), "or the oldest makes room");
    s = stage({.copies = 1, .stop = Stop::none});
    const auto only = s->sounds.play("step", {.volume = .1f});
    check(!s->sounds.play("step") && s->sounds.playing(only), "or none does");
    s = stage({.copies = 100, .apart = .05f});
    int started = 0;
    s->run(1, 100, [&](double) { started += bool(s->sounds.play("step")) + bool(s->sounds.play("step")); });
    check(started >= 19 && started <= 21, "starts keep their distance in time: " + std::to_string(started));
    s = stage({});
    const auto guns = s->sounds.group("guns"), small = s->sounds.group("small", guns);
    s->sounds.limit(guns, {.copies = 3});
    for (int i = 0; i < 10; ++i)
        s->sounds.play("shot", {.volume = 1 + float(i), .loop = true, .group = small});
    s->run(.05);
    check(s->sounds.state().playing == 3 && s->sounds.state().replaced == 7, "the limit of a group counts what is below it");
    // Near sounds win over far ones.
    s = stage({.copies = 1});
    s->sounds.listen(Listener{});
    const auto far = s->sounds.play("step", {.loop = true, .at = glm::vec3(0, 0, -20)}), near2 = s->sounds.play("step", {.loop = true, .at = glm::vec3(0, 0, -2)});
    check(!s->sounds.playing(far) && s->sounds.playing(near2) && !s->sounds.play("step", {.at = glm::vec3(0, 0, -30)}), "the nearest copy plays");
}
void variations(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    fs::remove_all(folder);
    fs::create_directories(folder / "wood");
    const auto save = [&](const std::string& name, const std::vector<std::byte>& bytes) {
        std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    };
    for (int i = 1; i <= 4; ++i) // Told apart by how loud they are.
        save("wood/step_" + std::to_string(i) + ".wav", wav(2400, sine(500, std::exp2(i - 5))));
    save("bell.wav", wav(4800, sine(500))), save("bell2.wav", wav(4800, sine(900)));
    const auto steps = [&](std::uint32_t seed, int count) {
        Stage s(folder, seed ? Config{.seed = seed} : Config{});
        std::vector<int> out;
        for (int i = 0; i < count; ++i) {
            const auto from = s.frames();
            check(bool(s.sounds.play("wood/step")), "a name without its number plays one of the files");
            s.run(.1);
            double top = 0;
            for (auto k = from; k < s.frames(); ++k)
                top = std::max(top, std::abs(double(s.at(k))));
            // One file alone is .7 of its level on each of two speakers, and vary() takes up to a fifth.
            out.push_back(top > 0 ? int(std::ceil(std::log2(top * std::numbers::sqrt2 / 1.001))) + 5 : 0);
        }
        check(s.sounds.problems().empty() && s.sounds.state().sounds == 4, "the name is no file of its own: " + s.sounds.json());
        return out;
    };
    const auto heard = steps(0, 60);
    std::array<int, 5> times{};
    bool repeats = false;
    for (std::size_t i = 0; i < heard.size(); ++i) {
        ++times[std::size_t(std::clamp(heard[i], 0, 4))];
        repeats |= i && (heard[i] == heard[i - 1] || (i > 1 && heard[i] == heard[i - 2]));
    }
    check(!repeats, "none of the last two files plays again");
    check(!times[0] && std::ranges::all_of(times | std::views::drop(1), [](int n) { return n >= 8 && n <= 22; }), "all of them have their turn");
    check(steps(0, 20) == steps(1, 20) && steps(1, 20) != steps(2, 20), "the seed decides");
    { // Of three files, with three starts in each frame of which a limit lets one through.
        Stage s(folder);
        s.sounds.vary("three", {.files = {"wood/step_1", "wood/step_2", "wood/step_3"}}), s.sounds.limit("three", {.apart = .01f});
        std::vector<std::string> order;
        for (int i = 0; i < 60; ++i) {
            for (int k = 0; k < 3; ++k)
                s.sounds.play("three");
            order.push_back(s.sounds.voices().front().file), s.run(.1);
        }
        int back = 0, twice = 0;
        for (std::size_t i = 2; i < order.size(); ++i)
            back += order[i] == order[i - 2], twice += order[i] == order[i - 1];
        check(!twice && back > 12 && back < 45, "three files do not come in a fixed order, also when some are turned away: " + std::to_string(back));
    }

    Stage s(folder);
    const auto step = s.sounds.info(s.sounds.load("wood/step"));
    check(step.stage == Info::Stage::ready && step.bytes == 4 * s.sounds.info(s.sounds.load("wood/step_1")).bytes, "the name tells of all its files: " + std::to_string(step.bytes) + " bytes");
    s.sounds.play("bell");
    s.run(.2);
    near(tone(s, 500, 1000, 2400).first, .5 * std::numbers::sqrt2 / 2, .01, "a file with exactly this name comes first");
    check(!s.sounds.play("wood/stepp") && complains(s, "Did you mean \"wood/step\""), "the name is suggested");
    // Pitch and volume.
    check(s.sounds.vary("bell", {.pitch = .1f, .volume = .5f}), "one file can vary too");
    double low = 9, high = 0, quiet = 9, loud = 0;
    for (int i = 0; i < 60; ++i) {
        const auto from = s.frames();
        s.sounds.play("bell");
        s.run(.12);
        int up = 0;
        double top = 0;
        for (auto k = from + 200; k < from + 4200; ++k)
            up += s.at(k - 1) <= 0 && s.at(k) > 0, top = std::max(top, std::abs(double(s.at(k))));
        low = std::min(low, up / (4000. / 96)), high = std::max(high, up / (4000. / 96)), quiet = std::min(quiet, top), loud = std::max(loud, top);
    }
    check(low >= .87 && low < .95 && high > 1.05 && high <= 1.13, "pitch goes both ways, within its share: " + std::to_string(low) + " to " + std::to_string(high));
    check(quiet >= .176 && quiet < .2 && loud > .33 && loud <= .355, "volume only goes down: " + std::to_string(quiet) + " to " + std::to_string(loud));
    // Lists of the game.
    check(s.sounds.vary("clang", {.files = {"bell", "wood/step"}, .pitch = 0, .volume = 0}), "a list gets a name");
    s.sounds.limit("clang", {.copies = 2});
    for (int i = 0; i < 6; ++i)
        s.sounds.play("clang", {.loop = true});
    s.run(.1);
    check(s.sounds.state().playing == 2, "a limit counts all files of the name");
    s.sounds.stop(groups::all);
    s.run(.1);
    check(!s.sounds.vary("bell", {.files = {"bell2"}}) && complains(s, "Use another name for the list"), "a list cannot take the name of a file");
    check(!s.sounds.vary("nothing") && !s.sounds.vary("list", {.files = {"nowhere"}}) && complains(s, "There is no such file"), "files that are missing are named");
    // The same from memory, as a page loads them.
    Stage page;
    const auto hit = wav(4800, sine(500));
    page.sounds.load("hit2", hit), page.sounds.load("hit1", hit);
    const auto bytes = [&](const char* name) { return page.sounds.info(page.sounds.load(name)).bytes; };
    const auto one = bytes("hit1");
    check(page.sounds.play("hit") && one && bytes("hit") == 2 * one, "names with numbers from memory belong together");
    page.sounds.load("hit_3", hit);
    check(bytes("hit") == 3 * one, "one that comes later joins them");
    check(page.sounds.unload(page.sounds.load("hit1")) && bytes("hit") == 2 * one && page.sounds.play("hit") && page.sounds.problems().empty(), "one that is unloaded leaves them");
    page.sounds.vary("own", {.files = {"hit2"}}), page.sounds.load("own1", hit), page.sounds.load("own2", hit);
    check(bytes("own") == one, "a list of the game stays as it is");
    save("wood/step_2.wav", std::vector<std::byte>(100)), save("wood/step_3.wav", {});
    Stage broken(folder);
    int played = 0;
    for (int i = 0; i < 10; ++i)
        played += bool(broken.sounds.play("wood/step")), broken.run(.1);
    check(played >= 9 && broken.sounds.problems().size() == 2, "broken files are left out and named: " + broken.sounds.json());
    check(broken.sounds.unload(broken.sounds.load("wood/step")) && (broken.run(.1), broken.sounds.state().bytes == 0), "unloading the name frees them all");
    check(bool(broken.sounds.play("wood/step")), "and it can come back");
    fs::remove_all(folder);
}
void driven() {
    const Curve line{{{0, 1}, {10, 3}, {10, 5}, {20, 5}}};
    check(line.at(-1, 0) == 1 && line.at(5, 0) == 2 && line.at(15, 0) == 5 && line.at(99, 0) == 5 && Curve{}.at(3, 7) == 7, "a curve is level outside its points and can jump");
    const Driven engine{{.file = "idle", .volume = {{{0, 1}, {1000, 0}}}}, {.file = "high", .volume = {{{0, 0}, {1000, 1}}}, .pitch = {{{0, .5f}, {1000, 1}}}}};
    const auto stage = [] {
        auto s = std::make_unique<Stage>(OFF);
        s->sounds.load("idle", wav(48000, sine(300, .4))), s->sounds.load("high", wav(48000, sine(1000, .4)));
        return s;
    };
    auto s = stage();
    const auto car = s->sounds.drive(engine, 0);
    s->run(.3);
    const auto end = [&](double hertz) { return tone(*s, hertz, s->frames() - 9600, 9600).first * std::numbers::sqrt2; }; // Of the file: each of two speakers has .7 of it.
    check(s->sounds.playing(car) && s->sounds.state().playing == 2, "both loops play");
    near(end(300), .4, .002, "the first loop alone at 0"), near(end(500), 0, .001, "and not the second");
    check(s->sounds.drive(car, 500), "a voice of drive() takes a value");
    s->run(.4);
    near(end(300), .2, .002, "half of each in the middle"), near(end(750), .2, .002, "at the pitch in between");
    s->sounds.volume(car, .5f), s->sounds.pitch(car, 2);
    s->run(.4);
    near(end(600), .1, .002, "volume and pitch of the voice count too"), near(end(1500), .1, .002, "for all of its loops");
    s->sounds.drive(car, 1000);
    s->run(.4);
    near(end(600), 0, .001, "and stay when the value changes"), near(end(2000), .2, .002, "for each loop");
    check(!s->sounds.drive(car, NAN) && !s->sounds.drive(Voice{}, 1), "a value that is not a number changes nothing");
    s->sounds.pause(car);
    s->run(.2);
    check(s->rms(s->frames() - 2400, s->frames()) == 0, "they pause together");
    s->sounds.resume(car), s->run(.2), s->sounds.stop(car, .1f), s->run(.3);
    check(s->sounds.state().playing == 0 && !s->sounds.playing(car), "and stop together");
    check(s->jump(200, s->frames()) < 1.4 * (slope(2000, .4) + slope(600, .4)), "without a click");
    // The value changes in steps of a frame and is heard as a line, at any frame rate.
    std::vector<double> levels;
    for (const double fps : {20., 60., 144.}) {
        auto r = stage();
        const auto v = r->sounds.drive(engine, 0);
        r->run(2, fps, [&](double t) { r->sounds.drive(v, float(500 * t)); });
        levels.push_back(tone(*r, 300, 48000 - 4800, 9600).first);
        check(r->jump(200, r->frames()) < 1.4 * (slope(300, .4) + slope(1000, .4)), "a value that rises does not click");
    }
    near(levels[0], levels[1], .012, "20 frames a second sound like 60"), near(levels[2], levels[1], .006, "and so do 144");
    s = stage();
    s->sounds.listen(Listener{});
    const auto there = s->sounds.drive(engine, 500, {.at = glm::vec3(-5, 0, 0)});
    s->run(.3);
    const auto left = s->rms(s->frames() - 4800, s->frames(), 0), right = s->rms(s->frames() - 4800, s->frames(), 1);
    s->sounds.move(there, glm::vec3(5, 0, 0));
    s->run(.5);
    check(left > 3 * right && s->rms(s->frames() - 4800, s->frames(), 1) > 3 * s->rms(s->frames() - 4800, s->frames(), 0), "all loops move together");
    const Driven falling{{.file = "idle", .volume = {{{1, 0}, {0, 1}}}}};
    check(!s->sounds.drive(Driven{}, 0) && complains(*s, "no loops") && !s->sounds.drive(falling, 0) && complains(*s, "rising order"), "mistakes are named");
    const auto half = s->sounds.drive({{.file = "missing"}, {.file = "idle"}}, 0);
    check(half && s->sounds.playing(half) && s->sounds.problems().back().sound == "missing", "a missing loop is named and the others play");
}
void deviceReports() {
    // Let the device open or fail between the HUD and a state capture, without relying on a thread race.
    struct Device final : Backend {
        std::shared_ptr<Offline> buffer = offline();
        OutputState report;
        mutable unsigned reads = 0;
        void load(std::uint32_t slot, std::uint32_t version, Source file) override { buffer->load(slot, version, std::move(file)); }
        void send(std::vector<std::uint32_t>& words) override { buffer->send(words); }
        std::uint32_t live() const override { return buffer->live(); }
        void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Report& to) override {
            buffer->poll(loaded, events, to);
        }
        OutputState state() const override { ++reads; return report; }
        void restart() override { buffer->restart(); }
    };
    const auto device = std::make_shared<Device>();
    Mixer sounds(Config{.output = device});
    sounds.load("alarm", wav(4800, sine(440)));
    const auto loop = sounds.play("alarm", {.volume = 0, .loop = true});
    const auto verify = [&](Status status, const std::string& reason) {
        const auto all = sounds.voices();
        check(all.size() == 1 && !all.front().heard && all.front().why == reason, "the HUD gives the reason for this frame");
        check(sounds.why("alarm") == reason && sounds.state().status == status, "the device and voice agree");
        const auto json = sounds.json();
        check(json.find(std::string("\"status\":\"") + statusName(status) + "\"") != std::string::npos &&
              json.find("\"why\":\"" + reason + "\"") != std::string::npos, "the same device and reason reach the tools");
    };
    verify(Status::starting, "The sound is starting");
    sounds.update(0);
    const auto hud = sounds.voices();
    device->report = {.status = Status::playing, .device = "Headset", .latency = .025f, .headphones = true};
    verify(Status::starting, "The sound is starting");
    check(hud.size() == 1 && hud.front().why == sounds.why("alarm"), "opening the device between reads keeps the HUD and state together");
    sounds.update(.01f);
    verify(Status::playing, "Its volume is 0");
    check(sounds.state().device == "Headset" && sounds.state().headphones && sounds.state().latency == .025f, "automatic headphones follow the new output");
    device->report = {.status = Status::failed, .reason = "Device failed"};
    verify(Status::playing, "Its volume is 0");
    sounds.update(.01f);
    verify(Status::failed, "Device failed");
    check(sounds.state().reason == "Device failed" && !sounds.state().headphones, "a failure replaces the old device report");
    sounds.restart();
    device->report = {.status = Status::playing, .device = "Speakers", .channels = 6};
    verify(Status::failed, "Device failed");
    sounds.update(.01f);
    verify(Status::playing, "Its volume is 0");
    check(sounds.playing(loop) && sounds.state().channels == 6 && sounds.state().reason.empty(), "the loop survives recovery");
    check(device->reads == 5, "one report at construction and one for each update");
}
void reasons(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    fs::remove_all(folder);
    fs::create_directories(folder);
    const auto save = [&](const std::string& name, const std::vector<std::byte>& bytes) {
        std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    };
    for (const char* name : {"a", "b", "c"})
        save(name + std::string(".wav"), wav(48000, sine(500)));
    save("bad.wav", {});
    Stage s(folder, Config{.heard = 2, .headphones = Headphones::off});
    const auto why = [&](std::string_view file, std::string_view says) {
        const auto said = s.sounds.why(file);
        check(said.find(says) != std::string::npos, "why(" + std::string(file) + ") says \"" + std::string(says) + "\": " + said);
    };
    s.sounds.listen(Listener{});
    why("a", "never played"), why("aa", "Did you mean \"a\"");
    s.sounds.play("bad"), why("bad", "The file is empty");
    const auto a = s.sounds.play("a", {.loop = true});
    why("a", "It has just started"), s.run(.1), why("a", "It is heard, at -");
    s.sounds.pause(a), s.run(.1), why("a", "It is paused");
    s.sounds.resume(a), s.sounds.pause(groups::effects), s.run(.1), why("a", "Its group \"effects\" is paused");
    s.sounds.resume(groups::effects), s.sounds.volume(groups::effects, 0), s.run(.2), why("a", "The volume of its group \"effects\" is 0");
    s.sounds.volume(groups::effects, 1), s.sounds.volume(a, 0), s.run(.2), why("a", "Its volume is 0");
    s.sounds.volume(a, .0002f), s.run(.2), why("a", "too quiet to be heard");
    s.sounds.move(a, {0, 0, -90}), s.sounds.volume(a, 1), s.run(.2), why("a", "It is 90 m away and reaches 50 m");
    s.sounds.move(a, {0, 0, -4}), s.run(.2), why("a", "It is heard");
    const auto b1 = s.sounds.play("b", {.loop = true}), b2 = s.sounds.play("b", {.loop = true});
    s.run(.2), why("a", "Louder or more important sounds use all 2 voices that are mixed");
    const auto all = s.sounds.voices();
    check(all.size() == 3 && all[0].file == "b" && all[0].heard && all[2].file == "a" && !all[2].heard && all[2].voice == a && all[2].group == "effects", "voices() lists them, heard ones first");
    raysynapse::render::DebugDraw shapes;
    drawVoices(shapes, s.sounds);
    check(shapes.labelCount() == std::size_t(std::ranges::count_if(all, [](const auto& v) { return v.at.has_value(); })), "each sound with a place is drawn");
    if (all.size() == 3)
        near(all[2].distance, 4, .001, "with their distance"), check(all[2].level < all[0].level && all[0].level < 0, "and their level");
    s.sounds.stop(b1), s.sounds.stop(b2), s.run(.2), why("b", "It has ended, 0.2 s ago");
    s.sounds.limit("c", {.copies = 0}), s.sounds.play("c"), s.run(.1), why("c", "Its limit of copies was reached, 0.1 s ago");
    s.sounds.play("a", {.volume = 0, .delay = 5}), why("a", "It is heard");
    const auto json = s.sounds.json();
    check(json.find("\"voices\":[{\"sound\":\"a\",\"group\":\"effects\",\"db\":-") != std::string::npos && json.find("\"away\":[{\"sound\":\"c\",\"why\":\"Its limit of copies") != std::string::npos, "tools read the same: " + json);
    // Saved while the game runs.
    s.sounds.stop(groups::all), s.run(.1);
    check(s.sounds.reload() == 0, "nothing was saved");
    const auto old = s.sounds.play("a", {.loop = true});
    s.run(.1);
    save("a.wav", wav(24000, sine(1000))), save("bad.wav", wav(4800, sine(500))), save("new.wav", wav(4800, sine(500)));
    check(s.sounds.reload() == 2, "the changed files are read again");
    s.run(.2);
    check(tone(s, 500, s.frames() - 4800, 4800).first > .35, "a copy that plays goes on");
    s.sounds.stop(old), s.sounds.play("a"), s.run(.25);
    check(tone(s, 1000, s.frames() - 4800, 4800).first > .35, "the next one is the new version");
    check(bool(s.sounds.play("bad")) && bool(s.sounds.play("new")) && s.sounds.problems().empty(), "a file that was repaired and a new one play: " + s.sounds.json());
    save("a.wav", std::vector<std::byte>(200));
    check(s.sounds.reload() == 1 && bool(s.sounds.play("a")) && complains(s, "The previous version keeps playing"), "a broken save changes nothing");
    fs::remove_all(folder);
}
// Seconds until a sound that ended is 60 dB quieter, from how it falls between 5 and 35 dB.
double decay(const std::vector<double>& x) {
    std::vector<double> rest(x.size() + 1);
    for (auto i = x.size(); i-- > 0;)
        rest[i] = rest[i + 1] + x[i] * x[i];
    const auto when = [&](double down) { return double(std::ranges::find_if(rest, [&](double e) { return e < rest[0] * std::pow(10, down / 10); }) - rest.begin()); };
    return (when(-35) - when(-5)) * 2 / core::RATE;
}
void rooms() {
    for (const float seconds : {.4f, 1.5f, 5.f})
        for (const unsigned speakers : {2u, 6u}) {
            Stage s(OFF, speakers);
            s.sounds.load("clap", wav(480, [r = std::minstd_rand(2)](auto i, auto) mutable { return (double(r() % 2001) / 1000 - 1) * (1 - i / 480.); }));
            s.sounds.rooms({{.half = glm::vec3(5), .room = {.seconds = seconds, .volume = 1, .treble = 20000, .size = 4 + 5 * seconds}}});
            s.sounds.listen(Listener{});
            s.sounds.play("clap", {.at = glm::vec3(1, 0, 0), .space = {.air = 0}});
            s.run(double(seconds) * 1.8 + .3);
            std::vector<double> left, right;
            double both = 0, l2 = 0, r2 = 0;
            for (std::size_t i = 4800; i < s.frames(); ++i)
                left.push_back(s.at(i, 0)), right.push_back(s.at(i, 1)), both += left.back() * right.back(), l2 += left.back() * left.back(), r2 += right.back() * right.back();
            near(decay(left) / double(seconds), 1, .15, "an echo of " + std::to_string(seconds) + " s with " + std::to_string(speakers) + " speakers lasts that long");
            check(std::abs(both) < .15 * std::sqrt(l2 * r2), "and is another one in each ear: " + std::to_string(both / std::sqrt(l2 * r2)));
            near(decibel(std::sqrt(l2 / r2)), 0, 1.5, "and as loud");
            check(s.at(s.frames() - 1) == 0 && s.sounds.state().echo == seconds, "it ends, and the state says how long it is");
        }
    // How loud: noise in a room with the volume 0.5, far from walls and next to them.
    const auto level = [](float volume, glm::vec3 listener, glm::vec3 sound, float echo = 1) {
        Stage s(OFF);
        s.sounds.load("noise", wav(96000, [r = std::minstd_rand(2)](auto, auto) mutable { return (double(r() % 2001) / 1000 - 1) * .2; }));
        s.sounds.rooms({{.at = {0, 0, 0}, .half = glm::vec3(10, 5, 4), .turn = 1.5707963f, .blend = 4, .room = {.seconds = .5f, .volume = volume, .treble = 20000, .size = 5}}});
        s.sounds.listen({.position = listener, .forward = {0, 0, -1}});
        s.sounds.play("noise", {.loop = true, .at = sound, .space = {.close = 1, .reach = 1000, .air = 0, .echo = echo}});
        s.run(2);
        const double all = both(s, 48000, 96000);
        return all * all / (.2 * .2 / 3); // Power against the dry sound from near.
    };
    near(level(0, {}, {0, 0, -1}), 1, .03, "without a volume there is no echo"), near(level(.5f, {}, {0, 0, -1}), 1.2, .06, "an echo has the volume it was given"); // High tones die sooner, so noise is a little under 1.25.
    near(level(.5f, {}, {0, 0, -1}, 0), 1, .03, "a sound can stay out of it");
    near(level(.5f, {}, {0, 0, -4}), 1 / 16. + .2 / 4, .015, "far sounds echo more than they sound");
    near(level(.5f, {0, 0, 9}, {0, 0, 8}), 1.2, .06, "a zone can be turned"), near(level(.5f, {9, 0, 0}, {8, 0, 0}), 1, .03, "outside of it nothing echoes");
    near(level(.5f, {6, 0, 0}, {5, 0, 0}), 1 + .25 / 4, .04, "half of the way it is half as loud");
    // Walk from a small room into a hall and out, with a steady tone.
    Stage s(OFF);
    s.sounds.load("tone", wav(48000, sine(220, .3)));
    s.sounds.rooms({{.at = {0, 0, 0}, .half = glm::vec3(4), .room = {.seconds = .3f, .volume = .5f, .size = 3}}, {.at = {20, 0, 0}, .half = glm::vec3(10), .room = {.seconds = 3, .volume = .8f, .size = 25}}});
    const auto voice = s.sounds.play("tone", {.loop = true, .at = glm::vec3(0), .space = {.curve = curves::flat, .air = 0}});
    s.run(4, 60, [&](double t) {
        const glm::vec3 at(float(t) * 10 - 2, 0, 0);
        s.sounds.listen({.position = at}), s.sounds.move(voice, at + glm::vec3(0, 0, -2));
    });
    check(s.jump(200, s.frames()) < 2 * slope(220, .3), "rooms blend without a click: " + std::to_string(s.jump(200, s.frames()) / slope(220, .3)));
    check(s.sounds.state().echo == 0, "and outside it is quiet again");
}
void walls() {
    Stage s(OFF);
    s.sounds.load("low", wav(48000, sine(150, .4))), s.sounds.load("high", wav(48000, sine(4000, .4)));
    s.sounds.listen(Listener{});
    int asked = 0;
    float blocked = 1;
    s.sounds.walls([&](const glm::vec3& from, const glm::vec3& to) {
        ++asked;
        check(from == glm::vec3(0, 0, -1) && to == glm::vec3(0), "the question is about the sound and the listener");
        return Barrier{.direct = blocked};
    }, {.volume = .5f, .treble = 700, .every = .1f});
    s.sounds.play("low", {.loop = true, .at = glm::vec3(0, 0, -1), .space = {.air = 0}}), s.sounds.play("high", {.loop = true, .at = glm::vec3(0, 0, -1), .space = {.air = 0}});
    check(asked == 2, "a sound that starts is asked about at once");
    s.run(.3);
    const auto part = [&](double hertz) { return tone(s, hertz, s.frames() - 4800, 4800).first / (.4 / std::sqrt(2.)); };
    near(part(150), .5, .005, "a wall takes its share of low tones"), check(part(4000) < .02, "and nearly all of the high ones");
    check(asked >= 5 && asked <= 10, "it is asked every 0.1 s and not in every frame: " + std::to_string(asked));
    check(s.sounds.state().muffled == 2, "the state counts what is muffled");
    blocked = 0;
    const auto open = s.frames();
    s.run(.8);
    near(part(150), 1, .01, "without the wall both are back"), near(part(4000), 1, .02, "as they were");
    check(s.jump(open, s.frames()) < 1.15 * (slope(150, .4) + slope(4000, .4)), "without a click");
    s.sounds.walls({}), asked = 0, s.run(.3);
    check(asked == 0, "an empty question ends it");
    // Through a door on the right.
    Stage t(OFF);
    t.sounds.load("tone", wav(48000, sine(300, .4)));
    t.sounds.listen(Listener{});
    t.sounds.walls([](const glm::vec3&, const glm::vec3&) { return Barrier{.through = glm::vec3(4, 0, 0)}; });
    t.sounds.play("tone", {.loop = true, .at = glm::vec3(4, 0, -4), .space = {.close = 1, .reach = 1000, .air = 0}});
    t.run(.3);
    check(t.rms(4800, 14400, 0) < .02 * t.rms(4800, 14400, 1), "a sound comes from the door it passes");
    near(both(t, 4800, 14400) / (.4 / std::sqrt(2.)), curves::natural(8, 1, 1000), .003, "from as far as the way around is");
    // Many sounds do not ask all at once.
    Stage many(OFF);
    many.sounds.load("tone", wav(48000, sine(300, .01)));
    many.sounds.listen(Listener{});
    for (int i = 0; i < 100; ++i)
        many.sounds.play("tone", {.loop = true, .at = glm::vec3(1, 0, float(i))});
    int most = 0, now = 0, total = 0;
    many.sounds.walls([&](const glm::vec3&, const glm::vec3&) { return ++now, Barrier{}; });
    many.run(1, 60, [&](double) { most = std::max(most, now), total += std::exchange(now, 0); });
    check(most == 8 && total > 280 && total < 480, "questions are spread over frames: " + std::to_string(most) + ", " + std::to_string(total));
    // An invalid answer is ignored.
    many.sounds.walls([](const glm::vec3&, const glm::vec3&) { return Barrier{NAN, -4, glm::vec3(INFINITY)}; });
    many.sounds.rooms({{.at = glm::vec3(NAN)}, {.half = glm::vec3(-3), .blend = -1, .room = {-1, 99, NAN, 1e9f}}});
    many.run(.5);
    check(std::ranges::all_of(many.heard, [](float x) { return std::isfinite(x); }) && complains(many, "The position or size of a zone is not finite"), "bad numbers are left out");
}
// A long file is read in pieces while it plays. What comes out is the same as from memory, to the last bit.
void longFiles() {
    const auto play = [](float stream, const std::vector<std::byte>& file, const Play& how, double seconds, double fps = 60, bool* streamed = nullptr) {
        Stage s(Config{.stream = stream, .headphones = Headphones::off});
        const auto sound = s.sounds.load("long", file);
        if (streamed)
            *streamed = s.sounds.info(sound).streamed;
        s.sounds.play(sound, how);
        s.run(seconds, fps);
        check(s.sounds.state().stalls == 0 && s.sounds.problems().empty(), "nothing comes too late");
        return s.heard;
    };
    const auto song = [](double rate) {
        return [=](std::uint32_t i, std::uint32_t c) { return .3 * std::sin(TAU * (c ? 331 : 220) * i / rate) + .2 * std::sin(1e-6 * double(i) * i); };
    };
    const auto same = [&](const std::string& what, const std::vector<std::byte>& file, const Play& how, double seconds) {
        bool one = false, other = true;
        const auto pieces = play(.5f, file, how, seconds, 60, &one), whole = play(1e6f, file, how, seconds, 25, &other);
        check(one && !other, what + " is read while it plays only when it is long");
        std::size_t at = 0;
        while (at < whole.size() && pieces[at] == whole[at])
            ++at;
        check(at == whole.size(), what + " sounds the same in pieces, but not from sample " + std::to_string(at / 2));
    };
    const auto stereo = wav(48000 * 4, song(48000), {.channels = 2});
    same("a file", stereo, {}, 4.5), same("a loop", stereo, {.loop = true}, 9);
    same("another pitch", stereo, {.pitch = 1.37f, .loop = true}, 7), same("double speed", stereo, {.pitch = 2, .loop = true}, 5);
    same("a loop with an intro", wav(48000 * 4, song(48000), {.loopStart = 30001, .loopEnd = 150007}), {.loop = true}, 9);
    same("a file with 44100 samples", wav(44100 * 4, song(44100), {.rate = 44100, .channels = 2}), {.loop = true}, 9);
    same("a file with 96000 samples", wav(96000 * 2, song(96000), {.rate = 96000}), {.loop = true}, 5);
    // In the middle it takes a moment until the first piece is there.
    Stage middle(Config{.stream = .5f});
    middle.sounds.load("long", stereo), middle.sounds.play("long", {.loop = true, .from = 2}), middle.run(1);
    Stage memory;
    memory.sounds.load("long", stereo), memory.sounds.play("long", {.loop = true, .from = 2}), memory.run(1);
    check(std::equal(middle.heard.begin() + 4800, middle.heard.end(), memory.heard.begin() + 4800), "it can start in the middle");
    const auto info = middle.sounds.info(middle.sounds.load("long"));
    check(info.seconds == 4 && info.bytes == 16384 * 4 + stereo.size(), "it takes little memory: " + std::to_string(info.bytes));
    // More than can be read at once.
    Stage many(Config{.stream = .5f});
    many.sounds.load("long", stereo);
    for (int i = 0; i < 20; ++i)
        many.sounds.play("long", {.volume = .02f + .01f * float(i), .loop = true});
    many.run(1);
    check(many.sounds.state().heard == 16 && complains(many, "More than 16 streamed files"), "too many of them are named");
    Stage more(Config{.stream = .5f, .streams = 20});
    more.sounds.load("long", stereo);
    for (int i = 0; i < 20; ++i)
        more.sounds.play("long", {.volume = .02f + .01f * float(i), .loop = true});
    more.run(1);
    check(more.sounds.state().heard == 20 && more.sounds.problems().empty(), "Config::streams makes room for more: " + std::to_string(more.sounds.state().heard));
    // Pitch and Doppler together ask for more than the mixer resamples.
    const auto fast = [&](float stream) {
        Stage s(Config{.stream = stream, .headphones = Headphones::off});
        s.sounds.load("long", stereo), s.sounds.listen(Listener{});
        const auto path = [](double t) { return glm::vec3(0, 0, float(-900 + 300 * t)); };
        const auto voice = s.sounds.play("long", {.pitch = 8, .loop = true, .at = path(0), .space = {.reach = 5000, .curve = curves::flat, .doppler = 1}});
        s.run(1, 60, [&](double t) { s.sounds.move(voice, path(t)); });
        return s.heard;
    };
    check(fast(.5f) == fast(1e6f), "a file that is read while it plays keeps up with the highest speed");
    // Ten minutes and more in memory, while Config::memory has room.
    constexpr std::uint32_t frames = 601 * 48000;
    auto silence = wav(1, [](auto, auto) { return 0.; }, {.bits = 8});
    silence.resize(44 + frames, std::byte(128));
    for (const auto& [at, value] : {std::pair{4u, 36 + frames}, std::pair{40u, frames}})
        std::memcpy(silence.data() + at, &value, 4);
    Stage whole(Config{.stream = 1e6f});
    const auto kept = whole.sounds.info(whole.sounds.load("silence", silence));
    check(kept.stage == Info::Stage::ready && !kept.streamed && kept.seconds == 601 && kept.bytes == frames * 2ull, "a long recording can stay in memory: " + std::string(kept.problem));
    Track refused(silence, 1e6f, 50'000'000);
    check(!refused.step() && refused.problem.starts_with("Its samples need 55 MB, which exceeds the 48 MB of Config::memory"), "one that is too large is refused before it is decoded: " + refused.problem);
}
// A streamed loop counts its frames in 32 bits. It moves back by whole repetitions while it plays, and nobody hears it.
void longLoops() {
    constexpr std::uint32_t LOOP = 30001, END = 150007, HEAD = 16384;
    const auto sample = [](std::uint32_t f) { return std::int16_t(std::lround(9000 * std::sin(1e-6 * double(f) * f) + 3000 * std::sin(TAU * 331 * f / 48000))); };
    const auto play = [&](float from, float pitch) {
        core::Core core;
        std::vector<std::int16_t> head(HEAD), pool(core::poolSize(core.limits().streams));
        for (std::uint32_t f = 0; f < HEAD; ++f)
            head[f] = sample(f);
        const auto two = [](const std::int16_t* p, std::uint32_t (&to)[2]) { const auto a = std::uint64_t(reinterpret_cast<std::uintptr_t>(p)); to[0] = std::uint32_t(a), to[1] = std::uint32_t(a >> 32); };
        core::Pool p;
        two(pool.data(), p.address);
        // With so many frames the voice starts where `from` says. A shorter file would start inside its loop.
        core::Attach a{.version = 1, .frames = UINT32_MAX, .channels = 1, .loopStart = LOOP, .loopEnd = END, .loudness = -20, .peak = .5f, .head = HEAD};
        two(head.data(), a.address);
        std::vector<std::uint32_t> words;
        core::put(words, core::Op::beat, core::Beat{1}), core::put(words, core::Op::pool, p), core::put(words, core::Op::attach, a);
        core::put(words, core::Op::start, core::Start{.version = 1, .soundVersion = 1, .loop = 1, .pitch = pitch, .from = from});
        core.take(words);
        std::vector<float> heard;
        for (int block = 0; block < 300; ++block) {
            const float* out = core.mix();
            heard.insert(heard.end(), out, out + 2 * core::BLOCK);
            for (core::Want w; core.wants({&w, 1}); core.have(w))
                for (std::uint32_t i = 0; i < core::PIECE; ++i) {
                    const auto f = w.frame + i;
                    pool[w.place() + i] = sample(f < END ? f : LOOP + (f - LOOP) % (END - LOOP));
                }
        }
        return heard;
    };
    // Shortly before 2^31 frames the voice moves back while it plays. Shortly before 2^32 it moves back in its first block.
    // Each is compared with the same place of the loop in its second repetition.
    for (const std::uint32_t seconds : {44739u, 89478u})
        for (const float pitch : {1.f, 1.37f, 4.f, 16.f}) {
            const auto early = LOOP + (seconds * 48000 - LOOP) % (END - LOOP) + (END - LOOP);
            const auto late = play(float(seconds), pitch), same = play(float(early / 48000.), pitch);
            const auto last = std::span(same).last(2 * core::BLOCK);
            check(std::ranges::any_of(last, [](float x) { return std::abs(x) > .01f; }), "the loop is heard");
            check(late == same, "a loop goes on after " + std::to_string(seconds) + " s at pitch " + std::to_string(pitch));
        }
}
// A start two hours into a file.
void farStart() {
    struct Recorder final : Backend { // Keeps the commands of the Mixer.
        std::shared_ptr<Offline> buffer = offline();
        std::vector<std::uint32_t> sent;
        void load(std::uint32_t slot, std::uint32_t version, Source file) override { buffer->load(slot, version, std::move(file)); }
        void send(std::vector<std::uint32_t>& words) override { sent.insert(sent.end(), words.begin(), words.end()), buffer->send(words); }
        std::uint32_t live() const override { return buffer->live(); }
        void poll(std::vector<Loaded>& loaded, std::vector<core::Event>& events, core::Report& report) override { buffer->poll(loaded, events, report); }
        OutputState state() const override { return buffer->state(); }
    };
    const auto recorder = std::make_shared<Recorder>();
    Mixer sounds(Config{.output = recorder});
    sounds.load("tone", wav(4800, sine(440))), recorder->sent.clear();
    sounds.play("tone", {.loop = true, .from = 7200});
    core::Start start;
    const auto& sent = recorder->sent;
    for (std::size_t at = 0; at < sent.size(); at += 1 + (sent[at] & 0xFFFF))
        if (core::Op(sent[at] >> 16) == core::Op::start)
            std::memcpy(static_cast<void*>(&start), sent.data() + at + 1, sizeof start);
    check(start.from == 7200, "the start is not cut: " + std::to_string(start.from));

    core::Core core;
    std::vector<std::int16_t> head(16384), pool(core::poolSize(core.limits().streams));
    const auto two = [](const std::int16_t* p, std::uint32_t (&to)[2]) { const auto a = std::uint64_t(reinterpret_cast<std::uintptr_t>(p)); to[0] = std::uint32_t(a), to[1] = std::uint32_t(a >> 32); };
    core::Pool p;
    two(pool.data(), p.address);
    core::Attach a{.version = 1, .frames = 8000 * 48000, .channels = 1, .loudness = -20, .peak = .5f, .head = 16384};
    two(head.data(), a.address);
    std::vector<std::uint32_t> words;
    core::put(words, core::Op::beat, core::Beat{1}), core::put(words, core::Op::pool, p), core::put(words, core::Op::attach, a);
    core::put(words, core::Op::start, core::Start{.version = 1, .soundVersion = 1, .from = 7200});
    core.take(words);
    core.mix();
    core::Want want;
    check(core.wants({&want, 1}) == 1 && want.frame <= 7200u * 48000 && want.frame + core::PIECE > 7200u * 48000 - core::BLOCK, "and the mixer asks for that part of the file: " + std::to_string(want.frame));
}
// The audio thread alone, with a reader that is too slow.
void mouths() { // An "ah" for 0.2 s, then as much silence, again and again.
    const auto talk = [](double seconds) {
        // Glottal pulses through the first three formants of an open vowel.
        std::array<std::array<double, 2>, 3> memory{};
        double turn = 0, loud = 0;
        return wav(std::uint32_t(seconds * 48000), [=](std::uint32_t i, std::uint32_t) mutable {
            constexpr std::array tones{730., 1090., 2440.};
            loud += ((i / 9600 % 2 ? 0. : 1.) - loud) * .004;
            turn += 120. / 48000, turn -= std::floor(turn);
            double x = loud * (turn < .5 ? std::sin(TAU * turn) : 0.) * (turn < .4 ? 1. : 0.);
            for (std::size_t t = 0; t < 3; ++t) {
                const double r = std::exp(-TAU / 2 * (60 + tones[t] * .04) / 48000), c = 2 * r * std::cos(TAU * tones[t] / 48000);
                const double y = (1 - c + r * r) * x + c * memory[t][0] - r * r * memory[t][1];
                memory[t] = {y, memory[t][0]}, x = y;
            }
            return std::clamp(.3 * x, -.9, .9);
        });
    };
    const auto shut = [](const std::array<float, 15>& m) { return m[0] + m[1] + m[2] > .5f; }; // Rest, or lips on lips or teeth, as between two syllables.
    // The share of a second in which the mouth is open while the file speaks and shut while it does not.
    const auto follows = [&](Stage& t, Voice v, double from, double rate, double seconds) {
        int right = 0, all = 0;
        for (double at = 0; at < seconds; at += .01, ++all) {
            const double place = from + at * rate + .05; // It moves a little ahead of the sound.
            right += shut(t.sounds.mouth(v)) == (int(place / .2) % 2 == 1);
            t.run(.01);
        }
        return double(right) / all;
    };
    for (const float whole : {20.f, .5f}) { // In memory, and read while it plays.
        const std::string kind = whole > 1 ? "" : " in a long file";
        Stage t({.stream = whole});
        t.sounds.load("talk", talk(4));
        const auto v = t.sounds.play("talk", {.group = groups::speech});
        check(follows(t, v, 0, 1, 1) > .85, "a mouth follows its voice" + kind);
        t.sounds.pause(v), t.run(.05);
        check(shut(t.sounds.mouth(v)), "the mouth is shut in a pause" + kind);
        t.sounds.resume(v), t.run(1);
        t.sounds.pitch(v, 1.5f);
        check(follows(t, v, 2, 1.5, 1) > .8, "the mouth of a faster voice moves faster" + kind);
        t.run(1);
        check(!t.sounds.playing(v) && shut(t.sounds.mouth(v)), "the mouth is shut after the last word" + kind);
    }
    Stage t;
    t.sounds.load("talk", talk(4));
    const auto from = t.sounds.play("talk", {.from = 1.2f, .group = groups::speech});
    check(follows(t, from, 1.2, 1, 1) > .85, "a voice that starts in the middle");
    const auto other = t.sounds.play("talk"), second = t.sounds.play("talk");
    check(shut(t.sounds.mouth(other)) && shut(t.sounds.mouth(second)), "nobody has listened to them yet");
    t.run(.04);
    check(follows(t, other, .04, 1, 1) > .8, "a sound of another group is listened to when somebody asks");
    check(!shut(t.sounds.mouth(second)) || !shut((t.run(.2), t.sounds.mouth(second))), "and so is its next copy");
    check(shut(t.sounds.mouth({})), "nobody has a shut mouth");
    std::vector<Voice> crowd;
    for (int i = 0; i < 40; ++i)
        crowd.push_back(t.sounds.play("talk", {.volume = .02f, .group = groups::speech}));
    t.run(.1);
    int open = 0;
    for (const auto v : crowd)
        open += !shut(t.sounds.mouth(v));
    check(open == int(crowd.size()), "every voice has a mouth: " + std::to_string(open));
    t.sounds.reload(), t.out->restart(), t.run(.05);
    check(!shut(t.sounds.mouth(crowd.back())) || !shut((t.run(.2), t.sounds.mouth(crowd.back()))), "a mixer that starts again reports them again");
}
void slowReader() {
    core::Core core;
    std::vector<std::int16_t> file(48000 * 4), pool(core::poolSize(core.limits().streams));
    for (std::size_t i = 0; i < file.size(); ++i)
        file[i] = std::int16_t(std::lround(9000 * std::sin(TAU * 220 * double(i) / 48000)));
    const auto two = [](const std::int16_t* p, std::uint32_t (&to)[2]) { const auto a = std::uint64_t(reinterpret_cast<std::uintptr_t>(p)); to[0] = std::uint32_t(a), to[1] = std::uint32_t(a >> 32); };
    std::vector<std::uint32_t> words;
    core::Pool p;
    two(pool.data(), p.address);
    core::Attach a{.version = 1, .frames = std::uint32_t(file.size()), .channels = 1, .loudness = -20, .peak = .27f, .head = 16384};
    two(file.data(), a.address);
    core::put(words, core::Op::beat, core::Beat{1}), core::put(words, core::Op::pool, p), core::put(words, core::Op::attach, a);
    core::put(words, core::Op::start, core::Start{.version = 1, .soundVersion = 1, .loop = 1});
    core.take(words);
    std::vector<core::Want> late;
    std::vector<float> heard;
    for (int block = 0; block < 750; ++block) { // 2 s. Nothing is read from 0.5 to 1.3 s.
        const float* out = core.mix();
        heard.insert(heard.end(), out, out + core::BLOCK);
        for (core::Want w; core.wants({&w, 1});)
            late.push_back(w);
        if (block < 187 || block > 487) {
            for (const auto& w : late) {
                for (unsigned i = 0; i < core::PIECE; ++i)
                    pool[w.place() + i] = file[(w.frame + i) % file.size()];
                core.have(w);
            }
            late.clear();
        }
    }
    double jump = 0, off = 0, level = 0;
    for (std::size_t i = 1; i < heard.size(); ++i)
        jump = std::max(jump, std::abs(double(heard[i]) - heard[i - 1]));
    for (std::size_t i = 72000; i < heard.size(); ++i)
        off = std::max(off, std::abs(double(heard[i]) - file[i - LATENCY] / 32768. * std::sqrt(.5)));
    for (std::size_t i = 53000; i < 60000; ++i)
        level = std::max(level, std::abs(double(heard[i])));
    check(core.snapshot().stalls == 1 && level == 0, "a reader that is too slow is counted, and the sound waits in silence");
    check(jump < 1.3 * slope(220, 9000 / 32768.), "without a click: " + std::to_string(jump / slope(220, 9000 / 32768.)));
    check(off < 1e-4, "then it goes on where it would be: " + std::to_string(off));
}
void music() {
    const auto marks = [](double level, std::uint32_t every) { return [=](std::uint32_t i, std::uint32_t) { return i % every ? 0. : level; }; };
    const auto from = [](const Stage& s, double least, std::size_t at) { // The first sample from `at` on that is at least this loud.
        while (at < s.frames() && std::abs(s.at(at)) < least)
            ++at;
        return at - LATENCY;
    };
    // 120 beats a minute: a beat is 24000 samples and a bar is 96000. The new piece begins with a mark.
    for (const float stream : {1e6f, .5f})
        for (const double fps : {20., 60., 144.}) {
            Stage s(Config{.stream = stream});
            s.sounds.load("calm", wav(48000 * 8, sine(200, .1))), s.sounds.load("fight", wav(48000 * 8, marks(.9, 48000 * 8)));
            const Music calm{.layers = {{"calm"}}, .tempo = 120}, fight{.layers = {{"fight"}}, .tempo = 120};
            s.sounds.music(calm);
            s.run(.7, fps);
            check(s.sounds.state().music == "calm" && s.at(20000) != 0, "music starts at once when there is none");
            s.sounds.music(fight, {.when = When::bar, .fade = 0});
            s.run(.1, fps);
            check(s.sounds.state().musicNext == "fight" && s.sounds.state().music == "calm", "a change waits for the bar, and the state says so");
            s.run(2, fps);
            check(from(s, .5, 0) == 96000, "it comes with the bar, to the sample, at " + std::to_string(int(fps)) + " frames a second: " + std::to_string(from(s, .5, 0)));
            check(s.sounds.state().music == "fight" && s.sounds.state().playing == 1, "then the old piece is gone");
            near(s.sounds.beat(), (double(s.frames()) - 96000) / 24000, .11, "the beat is known, from the last frame");
        }
    const auto change = [&](const Music& first, const Change& how, double when) { // The sample at which the second piece begins.
        Stage s;
        s.sounds.load("one", wav(150000, sine(200, .1))), s.sounds.load("two", wav(48000, marks(.9, 48000)));
        s.sounds.music(first), s.run(when), s.sounds.music(Music{.layers = {{"two"}}}, how), s.run(4);
        return from(s, .5, 0);
    };
    const Music one{.layers = {{"one"}}, .tempo = 120};
    check(change(one, {.when = When::beat, .fade = 0}, .7) == 48000, "the next beat");
    check(change(one, {.when = When::end, .fade = 0}, .7) == 150000, "the end of the file");
    check(change(one, {.when = When::bar, .fade = 0}, 2.5) == 150000, "a loop that ends within a bar ends the bar");
    check(change({.layers = {{"one"}}, .tempo = 90, .beats = 3, .first = .25f}, {.fade = 0}, .3) == 12000 + 96000, "three beats in a bar after a pickup");
    near(double(change({.layers = {{"one"}}}, {.fade = 0}, .5)), 24000, 300, "without a tempo it does not wait");
    // Two layers that cancel each other out only when they are in step.
    for (const float stream : {1e6f, .5f}) {
        Stage s(Config{.stream = stream});
        const auto noise = [](double level) { return [=, r = std::minstd_rand(5)](auto, auto) mutable { return level * (double(r() % 2001) / 1000 - 1); }; };
        s.sounds.load("up", wav(48000 * 3, noise(.4))), s.sounds.load("down", wav(48000 * 3, noise(-.4)));
        s.sounds.music(Music{.layers = {{"up"}, {"down", 0}}});
        s.run(4);
        check(s.rms(150000, 190000) > .1 && s.sounds.state().heard == 1, "a silent layer costs nothing");
        s.sounds.layer(1, 1, .5f), s.run(2);
        check(s.rms(240000, 280000) < 1e-6, "layers stay in step, also when one was silent: " + std::to_string(s.rms(240000, 280000)));
        s.sounds.layer(1, 0, 0), s.run(.5);
        check(s.rms(295000, 310000) > .1 && !s.sounds.layer(2, 1), "a layer can be turned down again, and one that is not there is refused");
    }
    // A change keeps the level.
    Stage s;
    const auto hiss = [](unsigned seed) { return [r = std::minstd_rand(seed)](auto, auto) mutable { return .3 * (double(r() % 2001) / 1000 - 1); }; };
    s.sounds.load("a", wav(48000, hiss(3))), s.sounds.load("b", wav(50000, hiss(4))), s.sounds.load("hit", wav(4800, marks(.9, 9999)));
    s.sounds.music("a", {.fade = 0}), s.run(1), s.sounds.music("b", {.fade = 2}), s.run(3);
    for (std::size_t at = 24000; at + 12000 <= s.frames(); at += 12000)
        near(decibel(s.rms(at, at + 12000) / s.rms(10000, 40000)), 0, .6, "a fade from one piece to another keeps the level");
    check(s.sounds.state().music == "b" && s.sounds.state().playing == 1, "one piece is left");
    for (int i = 0; i < 100; ++i)
        s.sounds.music("b");
    s.run(.2);
    check(s.sounds.state().playing == 1 && s.sounds.state().musicNext.empty(), "asking for the same piece again changes nothing");
    // A new change in every frame, then none.
    for (int i = 0; i < 30; ++i)
        s.sounds.music(i % 2 ? "a" : "b", {.fade = .1f}), s.run(1 / 60.);
    s.sounds.music("a", {.fade = .1f}), s.run(.6);
    check(s.sounds.state().music == "a" && s.sounds.state().playing == 1 && s.rms(s.frames() - 4800, s.frames()) > .05, "the last wish counts");
    // What cannot be played does not end what plays.
    s.sounds.load("broken", std::vector<std::byte>(50)), s.sounds.music("broken"), s.sounds.music("ab"), s.run(.3);
    check(s.sounds.state().music == "a" && s.rms(s.frames() - 4800, s.frames()) > .05, "a broken file leaves the music as it is");
    s.sounds.music(Music{.layers = {{"b"}, {"broken"}}}, {.when = When::now, .fade = 0}), s.run(.3);
    check(s.sounds.state().music == "b" && s.sounds.state().playing == 1, "a broken layer is left out");
    // Paused with its group, stopped, over.
    s.sounds.pause(groups::music), s.run(.1), s.sounds.music("a", {.fade = 0}), s.run(.3);
    check(s.rms(s.frames() - 4800, s.frames()) == 0, "paused music is silent");
    s.sounds.resume(groups::music), s.run(.3);
    check(s.sounds.state().music == "a" && s.rms(s.frames() - 4800, s.frames()) > .05, "and goes on");
    s.sounds.stopMusic({.when = When::now, .fade = .1f}), s.run(.4);
    check(s.sounds.state().music.empty() && s.sounds.state().playing == 0 && s.rms(s.frames() - 4800, s.frames()) == 0, "music stops");
    s.sounds.music("a", {.fade = 0}), s.run(.2), s.sounds.stop(groups::all, .01f), s.run(.5);
    check(s.sounds.state().playing == 0, "stopping everything stops the music for good");
    s.sounds.music(Music{.layers = {{"a"}}, .loop = false}, {.fade = 0}), s.run(1.5);
    check(s.sounds.state().music.empty() && s.sounds.state().playing == 0, "a piece without a loop ends");
    // A sound on the beat.
    Stage beat;
    beat.sounds.load("one", wav(150000, sine(200, .1))), beat.sounds.load("hit", wav(4800, marks(.9, 9999)));
    beat.sounds.play("hit", {.when = When::beat}), beat.run(.2);
    check(from(beat, .5, 0) == 0, "without music a sound does not wait for it");
    beat.sounds.music(one), beat.run(.6);
    const std::size_t begun = 9600;
    beat.sounds.play("hit", {.when = When::beat}), beat.run(1);
    check(from(beat, .5, 10000) == begun + 48000 || from(beat, .5, 10000) == begun + 24000, "with music it comes on the beat: " + std::to_string(double(from(beat, .5, 10000) - begun) / 24000));
}
void frames() {
    // The same calls at the same times give the same samples at any frame rate.
    std::vector<std::vector<float>> all;
    for (const double fps : {15., 30., 60., 120., 240., 375.}) {
        Stage s;
        s.sounds.load("tone", wav(24000, sine(330)));
        s.sounds.load("noise", wav(9000, [r = std::minstd_rand(5)](auto, auto) mutable { return double(r() % 2001) / 4000 - .25; }));
        const auto voice = s.sounds.play("tone", {.pitch = 1.21f, .loop = true, .fade = .1f});
        s.run(.4, fps);
        s.sounds.volume(voice, .3f, .2f), s.sounds.pitch(voice, .8f, .3f), s.sounds.play("noise", {.pan = -.3f, .delay = .05f});
        s.run(.4, fps);
        s.sounds.stop(voice, .1f);
        s.run(.4, fps);
        all.push_back(std::move(s.heard));
    }
    for (const auto& a : all)
        check(a == all.front(), "the same samples at any frame rate");
}
void resting() {
    Stage s;
    s.sounds.load("tone", wav(48000, sine(300)));
    const auto voice = s.sounds.play("tone", {.loop = true});
    s.run(.5);
    s.mix(96000); // The game stopped calling.
    check(s.rms(s.frames() - 24000, s.frames()) == 0, "the mix rests when the game stops");
    check(s.jump(0, s.frames()) < slope(300, .3536) * 1.2, "without a click");
    s.run(.3);
    near(s.rms(s.frames() - 4800, s.frames()), .25, .003, "and comes back with it");
    check(s.sounds.playing(voice), "with the same voice");
    Stage p{Config{.keepPlaying = true}};
    p.sounds.load("tone", wav(48000, sine(300)));
    p.sounds.play("tone", {.loop = true});
    p.run(.1);
    p.mix(96000);
    near(p.rms(p.frames() - 4800, p.frames()), .25, .003, "keepPlaying goes on without the game");
}
void mistakes(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    fs::remove_all(folder);
    fs::create_directories(folder / "steps");
    const auto save = [&](const char* name, const std::vector<std::byte>& bytes) {
        std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    };
    const auto good = wav(4800, sine(500));
    save("jump.wav", good), save("steps/Stone.WAV", good), save("empty.wav", {}), save("two.wav", good), save("two.ogg", good), save("gone.wav", good);
    save("text.wav", std::vector<std::byte>(500, std::byte('a')));
    save("short.wav", {good.begin(), good.begin() + 30});
    Stage s(folder);
    check(bool(s.sounds.play("jump")) && bool(s.sounds.play("jump.wav")) && bool(s.sounds.play("steps/stone")), "files play by name, in any case");
    check(s.sounds.load("jump") == s.sounds.load("jump.wav") && s.sounds.state().sounds == 2, "one file is read once");
    check(!s.sounds.play("jumo") && complains(s, "Did you mean \"jump\""), "a missing file is named with the closest one");
    s.sounds.play("jumo");
    check(s.sounds.problems().size() == 1 && s.sounds.problems()[0].times == 2, "the same problem is kept once");
    s.sounds.play("two");
    check(complains(s, "Several files have this name"), "two files with one name are named");
    for (const char* name : {"empty", "text", "short"}) {
        const auto sound = s.sounds.load(name);
        check(s.sounds.info(sound).stage == Info::Stage::failed && !s.sounds.info(sound).problem.empty() && !s.sounds.play(sound), std::string("broken file ") + name);
    }
    check(complains(s, "The file is empty") && complains(s, "not a sound file") && complains(s, "contains no samples"), "each says why");
    s.run(.2);
    check(s.peak() > .3f, "the other sounds play on");
    const auto json = s.sounds.json();
    check(json.find("\"status\":\"offline\"") != std::string::npos && json.find("Did you mean \\\"jump\\\"") != std::string::npos && json.find("\"failed\":3") != std::string::npos, "json tells it all: " + json);
    fs::remove(folder / "gone.wav"); // After the Mixer has listed it.
    s.sounds.load("gone");
    check(complains(s, "gone.wav: " + std::make_error_code(std::errc::no_such_file_or_directory).message()), "a file that cannot be opened is named with the cause from the system: " + s.sounds.json());

    Stage other;
    const auto sound = s.sounds.load("jump");
    check(!other.sounds.play(sound) && complains(other, "another Mixer"), "a sound of another Mixer is refused");
    check(s.sounds.unload(sound) && !s.sounds.unload(sound) && !s.sounds.play(sound), "an unloaded sound does not play");
    check(bool(s.sounds.play("jump")), "but its name loads it again");
    Stage none(folder / "nothing");
    check(complains(none, "folder of the sounds does not exist"), "a missing folder is named");
    fs::remove_all(folder);

    Stage full{Config{.voices = 4}};
    full.sounds.load("tone", wav(48000, sine(300)));
    for (int i = 0; i < 5; ++i)
        full.sounds.play("tone", {.loop = true});
    check(complains(full, "All 4 voices are in use"), "too many voices are reported");
    full.sounds.stop(groups::all);
    full.run(.1);
    check(full.sounds.state().playing == 0 && bool(full.sounds.play("tone")), "and stopping them all makes room");
}
// A file that does not fit in memory fails alone, and the next one is read.
void outOfMemory(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    fs::remove_all(folder);
    fs::create_directories(folder);
    const auto save = [&](const char* name, const std::vector<std::byte>& bytes) {
        std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    };
    save("long.wav", std::vector<std::byte>(4 << 20, std::byte('a'))), save("short.wav", wav(4800, sine(500)));
    const auto load = [&](Mixer& sounds, const std::string& where) {
        const auto wait = [&] {
            for (int i = 0; i < 2000 && !sounds.ready(); ++i) {
                sounds.update(.005f);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        };
        largest = 3 << 20;
        const auto first = sounds.load("long");
        wait();
        largest = SIZE_MAX;
        const auto failed = sounds.info(first);
        check(failed.stage == Info::Stage::failed && failed.problem.starts_with("The file could not be read: "), "a file without memory for it is named " + where + ": " + std::string(failed.problem));
        const auto second = sounds.load("short");
        wait();
        check(sounds.info(second).stage == Info::Stage::ready, "the next file is read " + where);
    };
    Stage buffer(folder);
    load(buffer.sounds, "in a buffer");
#ifndef __EMSCRIPTEN__
    {
        Mixer sounds(folder);
        load(sounds, "on the reader thread");
    }
#endif
    fs::remove_all(folder);
}
// A browser opens its sound late, or again. The mixer then gets all rules once more.
void startingOver() {
    const auto play = [](bool again) {
        auto s = std::make_unique<Stage>(OFF);
        s->sounds.load("tone", wav(48000, sine(440, .3))), s->sounds.load("words", wav(48000, sine(1000, .2))), s->sounds.load("steps", wav(48000, sine(3000, .2)));
        s->sounds.duck(groups::music, groups::speech, {.volume = .25f}), s->sounds.level(groups::speech, -30), s->sounds.volume(groups::effects, .5f), s->sounds.hold(groups::effects, .05f);
        s->sounds.save("far", {{groups::effects, .5f}}), s->sounds.blend("far"), s->sounds.listen(Listener{});
        s->sounds.play("tone", {.loop = true, .group = groups::music}), s->sounds.play("words", {.loop = true, .group = groups::speech});
        s->sounds.play("steps", {.loop = true, .at = glm::vec3(3, 0, 0)});
        s->run(1.5);
        if (again)
            s->sounds.restart();
        s->run(1.5);
        return s;
    };
    const auto once = play(false), twice = play(true);
    near(once->sounds.state().ducked, decibel(.25), .1, "music is down"), near(twice->sounds.state().ducked, decibel(.25), .1, "and still after the mixer started over");
    for (const double hertz : {440., 1000., 3000.})
        for (const unsigned side : {0u, 1u})
            near(tone(*twice, hertz, 3 * 48000 - 9600, 9600, side).first, tone(*once, hertz, 3 * 48000 - 9600, 9600, side).first, .001, "all is as loud as before");
    const auto now = once->sounds.voices();
    check(now.size() == 3, "all three play");
    for (const auto& v : now)
        near(v.level, v.file == "words" ? -30 : v.file == "tone" ? decibel(.3) - 3.7 : v.level, .8, "voices() knows the loudness that a group asks for: " + v.file);
}
void replacing() {
    Stage s;
    const auto sound = s.sounds.load("tone", wav(48000, sine(300)));
    const auto old = s.sounds.play(sound, {.loop = true});
    s.run(.2);
    check(s.sounds.load("tone", std::vector<std::byte>(100)) == sound, "a sound keeps its handle when it is replaced");
    s.run(.1);
    check(s.sounds.playing(old) && s.sounds.info(sound).stage == Info::Stage::ready && complains(s, "The previous version keeps playing"), "a broken new version changes nothing");
    s.sounds.load("tone", wav(48000, sine(900)));
    s.run(.2);
    check(tone(s, 300, s.frames() - 4800, 4800).first > .35, "a copy that plays goes on with the old samples");
    const auto before = s.sounds.state().bytes;
    s.sounds.stop(old);
    s.sounds.play(sound, {.loop = true});
    s.run(.3);
    check(tone(s, 900, s.frames() - 4800, 4800).first > .35, "the next copy has the new ones");
    check(before == 192000 && s.sounds.state().bytes == 96000, "and the old ones leave memory");
    s.sounds.stop(groups::all);
    for (int i = 0; i < 3000; ++i) { // More than the mixer has room for at once.
        s.sounds.load("tone", wav(100, sine(900)));
        if (i % 7 == 0)
            s.sounds.play("tone");
        s.run(.01);
    }
    check(s.sounds.state().sounds == 1 && s.sounds.state().bytes <= 2000 && s.sounds.problems().size() == 1, "replacing a sound many times leaks nothing: " + s.sounds.json());
}
void ownGroups() {
    Stage s;
    s.sounds.load("tone", wav(48000, sine(300)));
    const auto engines = s.sounds.group("engines"), again = s.sounds.group("engines"), left = s.sounds.group("left", engines);
    check(engines == again && !(left == engines), "a name gives one group");
    s.sounds.play("tone", {.loop = true, .group = left});
    s.sounds.volume(engines, .5f, 0);
    s.run(.2);
    near(s.rms(4800, 9600), .125, .002, "a group turns down what is below it");
    s.sounds.volume(groups::music, 0, 0);
    s.run(.1);
    near(s.rms(s.frames() - 2400, s.frames()), .125, .002, "and nothing else");
    s.sounds.stop(engines);
    s.run(.1);
    check(s.sounds.state().playing == 0, "stopping a group stops what is below it");
}

void files() {
    const auto read = [](const std::vector<std::byte>& bytes) {
        Pcm pcm;
        const auto why = decode(bytes, pcm);
        check(why.empty(), "a good file is read: " + why);
        return pcm;
    };
    for (const Wav w : {Wav{.bits = 8}, Wav{.bits = 16}, Wav{.bits = 24}, Wav{.bits = 32}, Wav{.bits = 32, .real = true}}) {
        const auto pcm = read(wav(4800, sine(1000), w));
        double worst = 0;
        for (std::size_t i = 0; i < 4800; ++i)
            worst = std::max(worst, std::abs(pcm.samples[i] / 32768. - .5 * std::sin(TAU * 1000 * double(i) / 48000)));
        check(pcm.frames == 4800 && worst < (w.bits == 8 ? 5e-3 : 3.2e-5), "WAV with " + std::to_string(w.bits) + " bits: " + std::to_string(worst));
    }
    for (const std::uint32_t rate : {22050u, 32000u, 44100u, 96000u}) { // A file that loops keeps looping.
        const auto pcm = read(wav(rate, sine(1000, .5, rate), {.rate = rate}));
        double worst = 0;
        for (std::size_t i = 0; i < pcm.frames; ++i)
            worst = std::max(worst, std::abs(pcm.samples[i] / 32768. - .5 * std::sin(TAU * 1000 * double(i) / 48000)));
        check(pcm.frames == 48000 && worst < 6e-5, "from " + std::to_string(rate) + " samples a second: " + std::to_string(worst));
    }
    // ITU-R BS.1770-5: 997 Hz at full scale in one channel is -3.01 LUFS. EBU Tech 3341, signals 1 and 2.
    near(double(read(wav(480000, [](auto i, auto c) { return c ? 0. : std::sin(TAU * 997 * i / 48000); }, {.channels = 2})).loudness), -3.01, .02, "loudness of the reference tone");
    for (const double level : {-23., -33.})
        near(double(read(wav(960000, sine(1000, std::pow(10., level / 20)), {.channels = 2})).loudness), level, .1, "EBU Tech 3341 stereo tone");
    near(double(read(wav(480000, [](auto i, auto) { return std::pow(10., (i < 240000 ? -26 : -66) / 20.) * std::sin(TAU * 1000 * i / 48000); }, {.channels = 2})).loudness), -26, .15, "quiet parts are gated");
    check(read(wav(48000, [](auto, auto) { return 0.; })).loudness == -70, "silence");
    // Six channels fold down to two.
    const auto wide = read(wav(4800, [](auto i, auto c) { return c == 2 ? .5 * std::sin(TAU * 1000 * i / 48000) : 0.; }, {.channels = 6}));
    check(wide.channels == 2 && std::abs(wide.samples[24] - wide.samples[25]) <= 1 && std::abs(wide.samples[24]) > 11000, "the centre goes to both sides");
}
std::vector<std::byte> bytesOf(std::span<const unsigned char> file) {
    const auto bytes = std::as_bytes(file);
    return {bytes.begin(), bytes.end()};
}
void compressed() {
    for (const auto& [name, file, frames] : {std::tuple{"Ogg Vorbis", bytesOf(fixtures::vorbis), 4800u}, std::tuple{"MP3", bytesOf(fixtures::mp3), 4800u}}) {
        Pcm pcm;
        const auto why = decode(file, pcm);
        check(why.empty() && std::string(name) == pcm.format && pcm.channels == 1, std::string(name) + " is read: " + why);
        near(pcm.frames, frames, 0, std::string("length of ") + name + " without what the encoder added");
        // The tone starts at the first sample. An encoder's silence left in would move it.
        double a = 0, b = 0;
        for (std::size_t i = 960; i < std::min<std::size_t>(3840, pcm.frames); ++i) {
            a += pcm.samples[i] / 32768. * std::sin(TAU * 1000 * double(i) / 48000) / 1440;
            b += pcm.samples[i] / 32768. * std::cos(TAU * 1000 * double(i) / 48000) / 1440;
        }
        near(std::hypot(a, b), .5, .01, std::string("level of ") + name);
        near(std::atan2(b, a), 0, .05, std::string("start of ") + name);
        std::minstd_rand random(3); // Damaged files of both kinds.
        for (int i = 0; i < 400; ++i) {
            auto bad = file;
            for (int k = 0; k < 6; ++k)
                bad[random() % (i % 3 ? bad.size() : std::min<std::size_t>(bad.size(), 400))] = std::byte(random());
            bad.resize(bad.size() - (i % 4 ? 0 : random() % bad.size()));
            Pcm out;
            const auto message = decode(bad, out, 60 * 48000 * 4);
            check(!message.empty() || out.frames, "damaged " + std::string(name));
        }
    }
}
void damage() { // Any bytes give an answer.
    std::minstd_rand random(7);
    const auto good = wav(600, sine(500), {.rate = 44100, .channels = 2, .loopStart = 10, .loopEnd = 500});
    for (int i = 0; i < 3000; ++i) {
        auto bad = good;
        for (int k = 0; k < 4; ++k)
            bad[random() % (i % 2 ? bad.size() : 112)] = std::byte(random());
        bad.resize(random() % (bad.size() + 1));
        Pcm pcm;
        const auto why = decode(bad, pcm, 10 * 48000 * 4);
        check(!why.empty() || (pcm.frames && pcm.samples.size() == std::size_t(pcm.frames) * pcm.channels && pcm.loopEnd <= pcm.frames), "damaged bytes");
    }
}
// One scene that covers every feature, the same on every platform. Each number is a stretch of 20 ms multiplied with a
// fixed row of plus and minus ones, so any sample that differs changes it.
std::vector<float> fingerprint(const std::vector<float>& heard) {
    std::vector<float> out;
    std::uint32_t bits = 0xACE1;
    for (std::size_t at = 0; at + 1920 <= heard.size(); at += 1920) {
        double sum = 0;
        for (std::size_t i = 0; i < 1920; ++i) {
            bits = bits >> 1 ^ (bits & 1 ? 0xB400u : 0u);
            sum += bits & 1 ? double(heard[at + i]) : -double(heard[at + i]);
        }
        out.push_back(float(sum / std::sqrt(1920.)));
    }
    return out;
}
// Places in every kind of output: moving, with Doppler, a cone, air and a stereo file.
std::vector<float> places(Config c, unsigned speakers) {
    Stage s(c, speakers);
    s.sounds.load("noise", wav(24000, [r = std::minstd_rand(5)](auto, auto) mutable { return double(r() % 2001) / 4000 - .25; }));
    s.sounds.load("pair", wav(24000, [](auto i, auto side) { return .3 * std::sin(TAU * (side ? 440 : 330) * i / 48000); }, {.channels = 2}));
    s.sounds.listen({.position = {0, 1.7f, 0}});
    const auto path = [](double t) { return glm::vec3(float(-6 + 20 * t), 1, float(-4 + 6 * t)); };
    const auto car = s.sounds.play("noise", {.pitch = .8f, .loop = true, .at = path(0), .space = {.close = 2, .reach = 90, .size = 1, .doppler = 1}});
    s.sounds.play("pair", {.loop = true, .at = glm::vec3(2, 3, 3), .facing = {1, 0, 0}, .space = {.cone = {.inner = .3f, .outer = 2}}});
    s.run(.6, 60, [&](double t) {
        s.sounds.move(car, path(t));
        s.sounds.listen({.position = {0, 1.7f, 0}, .forward = {float(std::sin(t)), 0, -float(std::cos(t))}});
    });
    return s.heard;
}
void platforms() {
    Stage s;
    s.sounds.load("tone", wav(44100, [](auto i, auto c) { return .4 * std::sin(TAU * (c ? 331 : 220) * i / 44100); }, {.rate = 44100, .channels = 2}));
    s.sounds.load("vorbis", bytesOf(fixtures::vorbis)), s.sounds.load("mp3", bytesOf(fixtures::mp3));
    s.sounds.load("noise", wav(9000, [r = std::minstd_rand(5)](auto, auto) mutable { return double(r() % 2001) / 2000 - .5; }));
    const auto tone = s.sounds.play("tone", {.pitch = 1.21f, .loop = true, .fade = .1f});
    s.sounds.play("vorbis", {.pan = -.6f, .loop = true, .delay = .03f, .group = groups::music});
    s.run(.2);
    for (int i = 0; i < 12; ++i)
        s.sounds.play("noise", {.volume = .9f, .pitch = .5f + float(i) * .17f, .pan = float(i) / 6 - 1, .delay = float(i) * .01f});
    s.sounds.play("mp3", {.pitch = 2.3f, .pan = .8f, .loop = true});
    s.sounds.volume(groups::music, .3f, .15f), s.sounds.pitch(tone, .7f, .2f);
    s.run(.3);
    s.sounds.pause(groups::effects);
    s.run(.1);
    s.sounds.resume(groups::effects), s.sounds.stop(tone, .1f);
    s.run(.2);
    constexpr float expected[]{
#include "test-mix.inc"
    };
    auto now = fingerprint(s.heard);
    for (const auto& more : {places(OFF, 2), places(ON, 2), places(OFF, 6), places(OFF, 8)}) {
        const auto part = fingerprint(more);
        now.insert(now.end(), part.begin(), part.end());
    }
    { // Tones, a duck and a mix.
        Stage t;
        t.sounds.load("noise", wav(24000, [r = std::minstd_rand(9)](auto, auto) mutable { return double(r() % 2001) / 4000 - .25; }));
        t.sounds.duck(groups::music, groups::speech), t.sounds.save("far", {{groups::all, .6f, 900}}), t.sounds.level(groups::speech, -20);
        t.sounds.play("noise", {.loop = true, .group = groups::music}), t.sounds.play("noise", {.volume = .7f, .pan = .5f, .treble = 3000, .delay = .1f, .group = groups::speech});
        t.sounds.blend("far", .7f, .4f);
        t.sounds.listen(Listener{}), t.sounds.rooms({}, {.seconds = .6f, .volume = .5f}), t.sounds.play("noise", {.at = glm::vec3(2, 0, 0)});
        t.run(.7);
        const auto part = fingerprint(t.heard);
        now.insert(now.end(), part.begin(), part.end());
    }
    for (const auto& ears : {OFF, ON}) { // A held group, and one that loses its high tones.
        Stage t(ears);
        t.sounds.load("noise", wav(24000, [r = std::minstd_rand(9)](auto, auto) mutable { return double(r() % 2001) / 4000 - .25; }));
        const auto guns = t.sounds.group("guns");
        t.sounds.hold(guns, .12f), t.sounds.duck(guns, groups::speech, {.volume = .2f, .attack = .05f, .from = 3000});
        t.sounds.listen(Listener{}), t.sounds.rooms({}, {.seconds = .6f, .volume = .5f}), t.sounds.play("noise", {.pitch = .8f, .loop = true, .group = guns, .at = glm::vec3(-2, 0, 1)});
        t.sounds.play("noise", {.volume = .4f, .delay = .2f, .group = groups::speech});
        t.run(.35), t.sounds.hold(guns, 1), t.run(.35);
        const auto part = fingerprint(t.heard);
        now.insert(now.end(), part.begin(), part.end());
    }
    double worst = 0;
    for (std::size_t i = 0; i < now.size(); ++i)
        worst = std::max(worst, i < std::size(expected) ? std::abs(double(now[i]) - double(expected[i])) : 1);
    if (now.size() != std::size(expected) || worst > 1e-4) { // Paste these after a change that is meant to be heard.
        for (std::size_t i = 0; i < now.size(); ++i)
            std::printf("%.7gf,%s", double(now[i]), i % 8 == 7 || i + 1 == now.size() ? "\n" : " ");
        check(false, "every platform mixes the same: off by " + std::to_string(20 * std::log10(worst)) + " dB");
    } else
        std::printf("sound: this platform is within %.0f dB of the reference mix\n", 20 * std::log10(std::max(worst, 1e-9)));
}
#ifndef __EMSCRIPTEN__
void speakersOfThisComputer() { // With or without a sound card. A build server has none.
    using clock = std::chrono::steady_clock;
    Mixer sounds;
    const auto start = clock::now();
    const auto run = [&](double seconds) {
        const auto until = clock::now() + std::chrono::duration<double>(seconds);
        while (clock::now() < until) {
            sounds.update(.005f);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    const auto quiet = sounds.load("tone", wav(4800, sine(300, .001)));
    const auto once = sounds.play(quiet);
    const auto loop = sounds.play(quiet, {.volume = .01f, .loop = true});
    while (!sounds.ready() && clock::now() - start < std::chrono::seconds(10))
        run(.01);
    run(.5);
    const auto s = sounds.state();
    check(s.status == Status::playing || s.status == Status::silent, std::string("the speakers are open or missing: ") + statusName(s.status) + ". " + s.reason);
    check(s.status != Status::silent || !s.reason.empty(), "a reason is given when nothing is heard");
    check(!sounds.playing(once) && sounds.playing(loop) && s.playing == 1, "sounds end and loops go on, with a sound card or without");
    check(s.time > .3 && s.time < 15, "the mix keeps pace with the clock: " + std::to_string(s.time));
    for (int i = 0; i < 100; ++i) { // Larger tables go to the audio thread and back while it plays.
        const auto name = std::to_string(i);
        const auto group = sounds.group(name);
        sounds.hold(group, .5f), sounds.duck(group, groups::speech, {.from = 2000}), sounds.save(name, {{group, .5f}});
        run(.005);
    }
    run(.2);
    check(sounds.playing(loop) && sounds.problems().empty(), "the mixer grows while it plays");
    sounds.restart();
    run(.2);
    check(sounds.playing(loop) && sounds.state().time > s.time, "opening the speakers again changes nothing");
    std::printf("sound: %s, %s\n", statusName(s.status), s.reason.empty() ? "speakers open" : s.reason.c_str());
}
#endif
} // namespace

int main(int, char** argv) {
    playback(), together(), endings(), looping(), fades(), pausing(), placement(), speed(), distances(), directions(), headphones(), motion(), doppler(), cones(), anyFrameRate(), placeMistakes(), loudness(), settings(), treble(), ducking(), holding(), growing(), handover(), highTones(), mixes(), levels(), many(), limits(), driven(), rooms(), walls(), longFiles(), longLoops(), farStart(), mouths(), slowReader(), music(), frames(), resting();
    mistakes(std::filesystem::path(argv[0]).parent_path() / "raysynapse-sound-test-files");
    variations(std::filesystem::path(argv[0]).parent_path() / "raysynapse-sound-test-steps");
    deviceReports();
    reasons(std::filesystem::path(argv[0]).parent_path() / "raysynapse-sound-test-reasons");
    outOfMemory(std::filesystem::path(argv[0]).parent_path() / "raysynapse-sound-test-memory");
    startingOver(), replacing(), ownGroups(), files(), compressed(), damage(), platforms();
#ifndef __EMSCRIPTEN__
    speakersOfThisComputer();
#endif
    std::puts(failures ? "sound: failed" : "sound: passed");
    return failures != 0;
}
