// The mix, rendered into a buffer and measured. No sound card, no files in the repository.
#include "decode.hpp"
#include "sound.hpp"
#include "test-files.inc"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <thread>

namespace {
using namespace engine::sound;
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
    std::shared_ptr<Offline> out = offline();
    Mixer sounds;
    std::vector<float> heard; // Interleaved.
    explicit Stage(Config c = {}) : sounds((c.output = out, c)) {}
    explicit Stage(const std::filesystem::path& p) : sounds(p, Config{.output = out}) {}
    void run(double seconds, double fps = 60) {
        const auto total = std::uint64_t(std::llround(seconds * core::RATE));
        std::uint64_t done = 0;
        for (std::uint64_t frame = 1; done < total; ++frame) {
            const auto until = std::min(total, std::uint64_t(std::llround(double(frame) * core::RATE / fps)));
            sounds.update(float(double(until - done) / core::RATE));
            mix(until - done);
            done = until;
        }
    }
    void mix(std::uint64_t frames) {
        const auto at = heard.size();
        heard.resize(at + std::size_t(frames) * 2);
        out->mix(std::span(heard).subspan(at));
    }
    float at(std::size_t frame, unsigned side = 0) const { return heard[frame * 2 + side]; }
    std::size_t frames() const { return heard.size() / 2; }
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
void loudness() {
    Stage s;
    s.sounds.load("tone", wav(48000, sine(220, .9)));
    for (int i = 0; i < 200; ++i)
        s.sounds.play("tone", {.pitch = 1 + float(i) * .01f, .loop = true});
    s.run(1);
    check(s.peak() <= core::Limiter::CEILING + 1e-6f, "200 loud sounds stay below -1 dBFS: " + std::to_string(s.peak()));
    check(s.peak() > .8f, "and use what there is");
    s.sounds.update(0);
    s.mix(28800);
    s.sounds.update(0);
    check(s.sounds.state().limited < -20, "the state says how much was taken off: " + std::to_string(s.sounds.state().limited));
    check(s.sounds.state().playing == 200 && s.sounds.state().heard == 200, "the state counts voices");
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
bool complains(const Stage& s, std::string_view about) {
    return std::ranges::any_of(s.sounds.problems(), [&](const Problem& p) { return p.message.find(about) != std::string::npos; });
}
void mistakes(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    fs::remove_all(folder);
    fs::create_directories(folder / "steps");
    const auto save = [&](const char* name, const std::vector<std::byte>& bytes) {
        std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    };
    const auto good = wav(4800, sine(500));
    save("jump.wav", good), save("steps/Stone.WAV", good), save("empty.wav", {}), save("two.wav", good), save("two.ogg", good);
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
    check(complains(s, "The file is empty") && complains(s, "not a sound file") && complains(s, "no sound in it"), "each says why");
    s.run(.2);
    check(s.peak() > .3f, "the other sounds play on");
    const auto json = s.sounds.json();
    check(json.find("\"status\":\"offline\"") != std::string::npos && json.find("Did you mean \\\"jump\\\"") != std::string::npos && json.find("\"failed\":3") != std::string::npos, "json tells it all: " + json);

    Stage other;
    const auto sound = s.sounds.load("jump");
    check(!other.sounds.play(sound) && complains(other, "another Mixer"), "a sound of another Mixer is refused");
    check(s.sounds.unload(sound) && !s.sounds.unload(sound) && !s.sounds.play(sound), "an unloaded sound does not play");
    check(bool(s.sounds.play("jump")), "but its name loads it again");
    Stage none(folder / "nothing");
    check(complains(none, "no such folder"), "a missing folder is named");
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
void replacing() {
    Stage s;
    const auto sound = s.sounds.load("tone", wav(48000, sine(300)));
    const auto old = s.sounds.play(sound, {.loop = true});
    s.run(.2);
    check(s.sounds.load("tone", std::vector<std::byte>(100)) == sound, "a sound keeps its handle when it is replaced");
    s.run(.1);
    check(s.sounds.playing(old) && s.sounds.info(sound).stage == Info::Stage::ready && complains(s, "The version before it plays on"), "a broken new version changes nothing");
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
            const auto message = decode(bad, out, 60);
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
        const auto why = decode(bad, pcm, 10);
        check(!why.empty() || (pcm.frames && pcm.samples.size() == std::size_t(pcm.frames) * pcm.channels && pcm.loopEnd <= pcm.frames), "damaged bytes");
    }
}
// One scene with a bit of everything, the same on every platform. Each number is a stretch of 20 ms multiplied
// with a fixed row of plus and minus ones, so any sample that differs moves it.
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
    const auto now = fingerprint(s.heard);
    double worst = 0;
    for (std::size_t i = 0; i < now.size(); ++i)
        worst = std::max(worst, i < std::size(expected) ? std::abs(double(now[i]) - double(expected[i])) : 1);
    if (now.size() != std::size(expected) || worst > 1e-4) { // Paste these after a change that is meant to be heard.
        for (std::size_t i = 0; i < now.size(); ++i)
            std::printf("%.7gf,%s", double(now[i]), i % 8 == 7 ? "\n" : " ");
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
    sounds.restart();
    run(.2);
    check(sounds.playing(loop) && sounds.state().time > s.time, "opening the speakers again changes nothing");
    std::printf("sound: %s, %s\n", statusName(s.status), s.reason.empty() ? "speakers open" : s.reason.c_str());
}
#endif
} // namespace

int main(int, char** argv) {
    playback(), together(), endings(), looping(), fades(), pausing(), placement(), speed(), loudness(), frames(), resting();
    mistakes(std::filesystem::path(argv[0]).parent_path() / "engine-sound-test-files");
    replacing(), ownGroups(), files(), compressed(), damage(), platforms();
#ifndef __EMSCRIPTEN__
    speakersOfThisComputer();
#endif
    std::puts(failures ? "sound: failed" : "sound: passed");
    return failures != 0;
}
