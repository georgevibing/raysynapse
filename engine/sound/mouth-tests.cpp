// Mouth shapes for synthetic sound: silence, noise, vowels, closed lips and invalid input. The accuracy on recorded speech is
// measured in tools/mouth, with recordings that are not in the repository.
#include "mouth.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {
std::size_t allocations = 0;
}
void* operator new(std::size_t size) {
    ++allocations;
    if (void* p = std::malloc(size ? size : 1))
        return p;
    std::abort();
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {
using namespace engine::sound;
constexpr double TAU = 6.283185307179586;
enum Shape { sil, PP, FF, TH, DD, kk, CH, SS, nn, RR, aa, E, ih, oh, ou };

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

std::vector<Mouth> read(std::span<const float> sound, unsigned rate, std::size_t piece = 4800) {
    MouthReader reader(rate);
    std::vector<Mouth> out;
    Mouth mouth;
    const auto take = [&] {
        while (reader.next(mouth))
            out.push_back(mouth);
    };
    while (!sound.empty()) {
        sound = sound.subspan(reader.push(sound.first(std::min(piece, sound.size()))));
        take();
    }
    reader.finish(), take();
    return out;
}
double largest(const std::vector<Mouth>& a, const std::vector<Mouth>& b) { // Largest difference of a shape.
    double out = a.size() == b.size() ? 0 : 1;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        for (unsigned s = 0; s < Mouth::SHAPES; ++s)
            out = std::max(out, std::abs(double(a[i].shapes[s]) - double(b[i].shapes[s])));
    return out;
}
double average(const std::vector<Mouth>& m, double from, double to, std::initializer_list<Shape> shapes) {
    double sum = 0;
    unsigned count = 0;
    for (std::size_t i = std::size_t(std::ceil(from / double(Mouth::STEP))); i < m.size() && double(i) * double(Mouth::STEP) < to; ++i, ++count)
        for (const auto s : shapes)
            sum += double(m[i].shapes[s]);
    return count ? sum / count : 0;
}
// Opening of the mouth, 0 to 1, as a weighted sum of all shapes.
double open(const Mouth& m) {
    constexpr double by[]{0, 0, .1, .2, .2, .25, .2, .1, .2, .25, 1, .6, .35, .7, .35};
    double sum = 0;
    for (unsigned s = 0; s < Mouth::SHAPES; ++s)
        sum += by[s] * double(m.shapes[s]);
    return sum;
}

struct Dice { // Gives the same sequence on every platform.
    std::uint32_t state = 1;
    double next() { return double((state = state * 1664525 + 1013904223) >> 8) / 8388608 - 1; }
};

// A simple formant synthesizer: glottal pulses and noise through four resonators.
struct Sound { // One segment of an utterance.
    double seconds, voice, noise;          // Duration, amplitude of the pulses and of the noise.
    std::array<double, 4> tones{};         // Formant frequencies in hertz.
    double low = 0;                        // Above 0: closed lips, which pass only low frequencies.
};
std::vector<float> speak(std::initializer_list<Sound> parts, double rate = 48000, double pitch = 120) {
    std::vector<float> out;
    std::array<std::array<double, 2>, 4> memory{};
    std::array<double, 4> tones = parts.begin()->tones;
    Dice dice;
    double turn = 0, voice = 0, noise = 0, soft = 0, closed = 0, time = 0, last = 0;
    for (const auto& part : parts) {
        const auto count = std::size_t(std::llround(part.seconds * rate));
        for (std::size_t i = 0; i < count; ++i, time += 1 / rate) {
            const double near = 1 - std::exp(-1 / (.008 * rate)); // Smooths all parameters with a time constant of 8 ms.
            voice += (part.voice - voice) * near, noise += (part.noise - noise) * near, closed += ((part.low > 0) - closed) * near;
            turn += pitch * (1 + .04 * std::sin(TAU * 5 * time)) / rate;
            turn -= std::floor(turn);
            const double pulse = turn < .6 ? std::sin(TAU * turn / 1.2) * (turn < .5 ? .6 : 1 - (turn - .5) * 10) : 0;
            const double hiss = dice.next();
            double x = voice * (pulse - std::exchange(last, pulse)) * rate / 8000 + noise * hiss * .3; // The difference models the radiation at the lips.
            for (unsigned t = 0; t < 4; ++t) {
                if (part.tones[t] > 0)
                    tones[t] += (part.tones[t] - tones[t]) * near;
                if (tones[t] <= 0)
                    continue;
                const double width = 60 + tones[t] * .04, r = std::exp(-TAU / 2 * width / rate), c = 2 * r * std::cos(TAU * tones[t] / rate);
                const double y = (1 - c + r * r) * x + c * memory[t][0] - r * r * memory[t][1];
                memory[t] = {y, memory[t][0]};
                x = y;
            }
            soft += (x - soft) * (1 - std::exp(-TAU * 250 / rate));
            out.push_back(float(x + (soft * .6 - x) * closed + dice.next() * .0003)); // Recording noise.
        }
    }
    float most = 1e-9f;
    for (const float x : out)
        most = std::max(most, std::abs(x));
    for (auto& x : out)
        x *= .5f / most;
    return out;
}
constexpr std::array<double, 4> AH{730, 1090, 2440, 3400}, EE{270, 2290, 3010, 3600}, OO{300, 870, 2240, 3300};
std::vector<float> sentence(double rate = 48000) {
    return speak({{.4, 0, 0, AH}, {.3, 1, 0, AH}, {.1, .5, 0, AH, 1}, {.3, 1, 0, EE}, {.15, 0, .2, EE}, {.3, 1, 0, OO}, {.09, 0, 0, OO}, {.3, 1, 0, AH}, {.4, 0, 0, AH}}, rate);
}

void silence() {
    for (const auto& m : read(std::vector<float>(48000), 48000))
        check(m.shapes[sil] > .95f, "Silence shuts the mouth");
    check(read({}, 48000).empty(), "No sound, no shapes");
    check(read(std::vector<float>(1), 48000).size() == 1 && read(std::vector<float>(960), 48000).size() == 1 && read(std::vector<float>(961), 48000).size() == 2, "One shape for every 20 ms that begin");
    near(double(Mouth{}.shapes[sil]), 1, 0, "A mouth is shut at first");
}
void noises() {
    Dice dice;
    std::vector<float> hiss(48000 * 4), hum(48000 * 4);
    for (std::size_t i = 0; i < hiss.size(); ++i) {
        hiss[i] = float(dice.next() * .1);
        hum[i] = float(.2 * std::sin(TAU * 50 * double(i) / 48000) + .1 * std::sin(TAU * 150 * double(i) / 48000));
    }
    for (const auto* sound : {&hiss, &hum}) {
        const auto m = read(*sound, 48000);
        check(average(m, .5, 4, {sil}) > .8, "Steady noise does not speak: " + std::to_string(average(m, .5, 4, {sil})));
    }
}
void pieces() {
    const auto sound = sentence();
    const auto whole = read(sound, 48000, sound.size());
    check(whole.size() == (sound.size() + 959) / 960, "As many shapes as the sound is long");
    for (const std::size_t piece : {1, 7, 441, 960, 10007})
        check(largest(whole, read(sound, 48000, piece)) == 0, "The pieces make no difference: " + std::to_string(piece));
    for (const auto& m : whole) {
        float sum = 0;
        for (const float s : m.shapes)
            sum += s, check(s >= 0 && s <= 1, "Shapes are from 0 to 1");
        near(double(sum), 1, 1e-5, "Shapes are 1 together");
    }
}
void volumes() {
    const auto sound = sentence();
    const auto whole = read(sound, 48000);
    for (const float by : {.05f, .3f, 4.f, 100.f}) {
        auto other = sound;
        for (auto& x : other)
            x *= by;
        near(largest(whole, read(other, 48000)), 0, .03, "The volume makes no difference: " + std::to_string(by));
    }
}
void rates() {
    const auto whole = read(sentence(), 48000);
    for (const unsigned rate : {16000u, 22050u, 32000u, 44100u, 96000u, 192000u}) {
        const auto m = read(sentence(rate), rate);
        check(m.size() + 1 >= whole.size() && m.size() <= whole.size() + 1, "As many shapes at " + std::to_string(rate));
        double off = 0;
        for (std::size_t i = 0; i < std::min(m.size(), whole.size()); ++i)
            off += std::abs(open(m[i]) - open(whole[i])) / double(whole.size());
        check(off < .06, "The same mouth at " + std::to_string(rate) + ": " + std::to_string(off));
    }
}
void broken() {
    const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
    auto sound = sentence();
    const auto good = sound;
    for (std::size_t i = 0; i < 400; ++i)
        sound[100 + i * 7] = std::array{nan, inf, -inf, 1e30f, -1e38f, nan, 1e-40f}[i % 7];
    for (const unsigned rate : {0u, 1u, 7999u, 48000u, 192001u, 4000000000u}) {
        const auto m = read(sound, rate);
        for (const auto& one : m)
            for (const float s : one.shapes)
                check(s >= 0 && s <= 1, "Broken sound gives a mouth all the same");
        check(!m.empty(), "A rate out of range is taken as the nearest one");
    }
    auto holes = good;
    for (std::size_t i = 0; i < holes.size(); i += 4801)
        holes[i] = nan;
    check(largest(read(good, 48000), read(holes, 48000)) < .5, "A few broken samples do not matter much");
    // A second finish() and a push() after it have no effect.
    MouthReader reader(48000);
    check(reader.push(std::span(good).first(9600)) == 9600, "All samples are taken");
    reader.finish(), reader.finish();
    check(reader.push(good) == 0, "Nothing is taken after the end");
    Mouth mouth;
    unsigned count = 0;
    while (reader.next(mouth))
        ++count;
    check(count == 10, "All shapes are there after the end");
    // A full output queue stops push(). No shape is lost.
    const std::vector<float> minute(48000 * 60);
    MouthReader slow(48000);
    count = 0;
    for (std::span<const float> left(minute); !left.empty();) {
        const auto used = slow.push(left);
        check(used >= std::min<std::size_t>(left.size(), 48000 * 5), "Five seconds always fit");
        left = left.subspan(used);
        while (slow.next(mouth))
            ++count;
    }
    slow.finish();
    while (slow.next(mouth))
        ++count;
    check(count == 3000, "No shape is lost when they are taken late");
}
void voices() {
    for (const double pitch : {100., 160., 230.}) {
        const auto name = " at " + std::to_string(int(pitch)) + " Hz";
        const auto say = [&](std::array<double, 4> tones) {
            for (auto& t : tones)
                t *= pitch > 200 ? 1.15 : 1; // Formants of a shorter vocal tract.
            return read(speak({{.3, 0, 0, tones}, {.4, 1, 0, tones}, {.3, 0, 0, tones}}, 48000, pitch), 48000);
        };
        const auto ah = say(AH), ee = say(EE), oo = say(OO);
        check(average(ah, .4, .65, {aa, oh, E}) > .6 && average(ah, .4, .65, {aa}) > .35, "ah opens the mouth" + name + ": " + std::to_string(average(ah, .4, .65, {aa})));
        check(average(ee, .4, .65, {ih, E}) > .6, "ee makes it wide" + name + ": " + std::to_string(average(ee, .4, .65, {ih, E})));
        check(average(oo, .4, .65, {ou, oh}) > .5, "oo makes it round" + name + ": " + std::to_string(average(oo, .4, .65, {ou, oh})));
        check(average(ah, 0, .25, {sil}) > .9 && average(ah, .78, 1, {sil}) > .8, "It is shut before and after" + name);
        // Time of the opening.
        std::size_t i = 0;
        while (i < ah.size() && open(ah[i]) < .4)
            ++i;
        near(double(i) * double(Mouth::STEP), .3, .045, "It opens with the sound" + name);
    }
    // Nasal formants, for a voice with closed lips. The lowest is near 250 Hz.
    constexpr std::array<double, 4> NOSE{250, 850, 2200, 3300};
    const auto mama = read(speak({{.3, 0, 0, AH}, {.25, 1, 0, AH}, {.1, .5, 0, NOSE, 1}, {.25, 1, 0, AH}, {.1, .5, 0, NOSE, 1}, {.25, 1, 0, AH}, {.3, 0, 0, AH}}), 48000);
    double first = 0, second = 0;
    for (std::size_t i = 0; i < mama.size(); ++i) {
        const double t = double(i) * double(Mouth::STEP), closed = double(mama[i].shapes[PP]);
        first = std::max(first, t > .53 && t < .69 ? closed : 0), second = std::max(second, t > .88 && t < 1.04 ? closed : 0);
    }
    check(first > .5 && second > .5, "The lips close in amama: " + std::to_string(first) + ", " + std::to_string(second));
}
void tight() {
    // The sound starts with a voice, as in tightly cut files, without a silence that would give the background level.
    for (const double pitch : {100., 160., 230.}) {
        const auto m = read(speak({{.2, 1, 0, AH}, {.2, 0, 0, AH}, {.2, 1, 0, AH}, {.2, 0, 0, AH}}, 48000, pitch), 48000);
        double opened = 0;
        for (unsigned s = 0; s < 10; ++s)
            opened += m[s].shapes[sil] < .5f;
        check(opened > 7, "The first word opens the mouth at " + std::to_string(int(pitch)) + " Hz: " + std::to_string(opened) + " of 10");
    }
}
void pauses() {
    // Alternates 0.2 s of silence and 0.2 s of "ah". The mouth has to close and open each time.
    std::vector<float> sound;
    const auto one = speak({{.2, 1, 0, AH}});
    for (unsigned i = 0; i < 10; ++i) {
        sound.insert(sound.end(), 9600, 0.f);
        sound.insert(sound.end(), one.begin(), one.end());
    }
    const auto m = read(sound, 48000);
    double right = 0;
    for (unsigned i = 0; i < 10; ++i) {
        double shut = 0, opened = 0;
        for (unsigned s = 0; s < 10; ++s) {
            shut += m[i * 20 + s].shapes[sil] > .5f, opened += m[i * 20 + 10 + s].shapes[sil] < .5f;
            right += (m[i * 20 + s].shapes[sil] > .5f) + (m[i * 20 + 10 + s].shapes[sil] < .5f);
        }
        check(shut > 5 && opened > 5, "It is shut in most of a pause and open in most of an ah: " + std::to_string(shut) + ", " + std::to_string(opened));
    }
    check(right > 170, "It follows short pauses: " + std::to_string(right / 2) + "%");
}
void agreement() {
    // Reference values from Clang on macOS. Other compilers and WebAssembly have to match within the tolerance.
    const auto m = read(sentence(), 48000);
#include "mouth-expected.inc"
    for (const auto& e : expected)
        near(double(m[e.step].shapes[e.shape]), e.value, .002, "Same as on other platforms, step " + std::to_string(e.step) + " shape " + std::to_string(e.shape));
}
void cost() {
    auto sound = sentence();
    while (sound.size() < 48000 * 100)
        sound.insert(sound.end(), sound.begin(), sound.begin() + std::ptrdiff_t(std::min(sound.size(), 48000 * 100 - sound.size())));
    MouthReader reader(48000);
    Mouth mouth;
    const auto before = allocations;
    const auto start = std::chrono::steady_clock::now();
    float used = 0;
    for (std::span<const float> left(sound); !left.empty();) {
        left = left.subspan(reader.push(left.first(std::min<std::size_t>(left.size(), 16384))));
        while (reader.next(mouth))
            used += mouth.shapes[0];
    }
    reader.finish();
    while (reader.next(mouth))
        used += mouth.shapes[0];
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const auto taken = allocations - before; // Read before check(), because its message allocates.
    check(taken == 0, "No memory is taken while it reads: " + std::to_string(taken));
    std::printf("100 s of sound in %.3f s, %.2f%% of a core. Behind by %.0f ms. (%.0f)\n", seconds, seconds, double(reader.behind()) * 1000, double(used));
#ifdef NDEBUG
    check(seconds < 3, "It is quick: " + std::to_string(seconds) + " s");
#endif
    check(reader.behind() > .02f && reader.behind() < .15f, "It says how far it is behind");
}
} // namespace

int main(int count, char**) {
    if (count > 1) { // Writes mouth-expected.inc.
        const auto m = read(sentence(), 48000);
        std::puts("    // Made by mouth-tests write.\n    constexpr struct {\n        unsigned step, shape;\n        double value;\n    } expected[]{");
        for (unsigned step = 15; step < m.size(); step += 6)
            for (unsigned s = 0; s < Mouth::SHAPES; ++s)
                if (m[step].shapes[s] > .05f)
                    std::printf("        {%u, %u, %.4f},\n", step, s, double(m[step].shapes[s]));
        std::puts("    };");
        return 0;
    }
    silence(), noises(), pieces(), volumes(), rates(), broken(), voices(), tight(), pauses(), agreement(), cost();
    if (failures)
        std::fprintf(stderr, "%d failed\n", failures);
    else
        std::puts("All good");
    return failures != 0;
}
