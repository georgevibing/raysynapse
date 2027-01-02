// Room reverb: early reflections, then a feedback delay network of 16 lines with a Hadamard matrix and a one-pole
// low-pass filter in each line.
#include "core.hpp"
#include "four.hpp"

#include <cmath>
#include <numbers>
#include <utility>

namespace raysynapse::sound::core {
namespace {
constexpr float SPEED = 343; // Of sound, in metres a second.
// Lengths of the delay lines, in sizes of the room. Their ratios avoid small common factors.
constexpr std::array<float, Echo::LINES> SPREAD{.451f, .497f, .539f, .587f, .641f, .683f, .743f, .797f, .853f, .911f, .983f, 1.049f, 1.129f, 1.213f, 1.301f, 1.399f};
// Early reflections: their delays for each speaker, in sizes of the room.
constexpr std::array<std::array<float, 4>, SPEAKERS> FIRST{{{.53f, .91f, 1.37f, 1.83f}, {.61f, 1.03f, 1.21f, 1.97f}, {.71f, .97f, 1.49f, 1.73f}, {},
                                                           {.83f, 1.13f, 1.51f, 2.03f}, {.79f, 1.19f, 1.43f, 2.11f}, {.67f, 1.07f, 1.31f, 1.89f}, {.59f, 1.09f, 1.39f, 1.93f}}};
constexpr std::array<unsigned, 4> SPREADERS{142, 107, 379, 277}; // Lengths of the all-pass diffusers, in samples.
constexpr float EARLY = .3f; // Share of the early reflections in the power of the reverb.
constexpr unsigned FADE = 16; // Blocks of the crossfade between two sets of lengths.

// Sign of a delay line in a speaker. The patterns differ, which decorrelates the speakers.
constexpr float side(unsigned channel, unsigned line) { return std::popcount((channel * 2 + 5) & line) & 1 ? -1.f : 1.f; }
} // namespace

Echo::Echo() : lines(LINES * LONGEST), first(EARLIEST) {
    for (std::size_t i = 0; i < spreaders.size(); ++i)
        spreaders[i].resize(SPREADERS[i]);
    tune();
    lengths = wanted, former = wanted;
}
void Echo::set(const Room& to) {
    room = to;
    left = std::uint32_t(std::max(to.glide, 0.f) * float(RATE));
    if (now.volume == 0) // Inaudible, so no transition is needed.
        now.seconds = to.seconds, now.treble = to.treble, now.size = to.size, changed = true;
}
void Echo::reset() {
    std::ranges::fill(lines, 0.f), std::ranges::fill(first, 0.f);
    for (auto& s : spreaders)
        std::ranges::fill(s, 0.f);
    low = {}, rumble = 0, ringing = 0;
}
// Gain and low-pass coefficient of each delay line, from the current room.
void Echo::tune() {
    const float size = std::clamp(now.size, 2.f, 37.f) * (float(RATE) / SPEED);
    const double c = std::cos(2 * std::numbers::pi * double(std::clamp(now.treble, 200.f, 20000.f)) / RATE);
    double kept = 0;
    for (unsigned k = 0; k < LINES; ++k) {
        wanted[k] = std::clamp(unsigned(size * SPREAD[k]) | 1u, BLOCK, LONGEST - BLOCK);
        const double g = std::pow(10., -3. * lengths[k] / (std::max(now.seconds, .05f) * RATE)), a = 1 - g * g, b = 1 - g * g * c;
        const double p = (b - std::sqrt(std::max(b * b - a * a, 0.))) / a; // Half the decay time at `treble`.
        loss[k] = float(g * (1 - p)), smooth[k] = float(p);
        kept += g * g / LINES;
    }
    // Constant power for every decay time.
    level = float(std::sqrt((1 - EARLY) * (1 - kept) / kept));
}

void Echo::process(const float* in, bool any, float* out, unsigned channels) {
    const float before = now.volume;
    if (left) {
        const float part = left <= BLOCK ? 1 : float(BLOCK) / float(left);
        const auto glide = [&](float& a, float b) { a = part == 1 ? b : a * std::pow(b / a, part); };
        now.volume = part == 1 ? room.volume : now.volume + (room.volume - now.volume) * part;
        glide(now.seconds, room.seconds), glide(now.treble, room.treble), glide(now.size, room.size);
        left -= std::min(left, BLOCK), changed = true;
    } else if (now.volume != room.volume || now.seconds != room.seconds || now.treble != room.treble || now.size != room.size)
        now = room, changed = true;
    if (before == 0 && now.volume == 0) {
        if (ringing)
            reset();
        return;
    }
    if (any)
        ringing = std::uint32_t((std::max(now.seconds, room.seconds) * 1.3f + .3f) * RATE / BLOCK);
    if (!ringing)
        return;
    if (!--ringing)
        return reset();
    if (std::exchange(changed, false))
        tune();
    if (!fading && std::abs(float(wanted[8]) - float(lengths[8])) > .04f * float(lengths[8]))
        former = lengths, lengths = wanted, fading = FADE, tune();

    // High-pass at about 80 Hz, against a build-up of low frequencies.
    std::array<float, BLOCK> x;
    for (unsigned i = 0; i < BLOCK; ++i)
        rumble += (in[i] - rumble) * .0104f, x[i] = in[i] - rumble;
    rumble = std::abs(rumble) < 1e-15f ? 0.f : rumble;

    // All-pass diffusion.
    for (std::size_t s = 0; s < spreaders.size(); ++s) {
        auto& ring = spreaders[s];
        auto& place = places[s];
        const float by = s < 2 ? .75f : .625f;
        for (unsigned i = 0; i < BLOCK; ++i) {
            const float late = ring[place], in2 = x[i] - by * late;
            ring[place] = std::abs(in2) < 1e-15f ? 0.f : in2;
            x[i] = late + by * in2, place = place + 1 == ring.size() ? 0 : place + 1;
        }
    }

    // Early reflections.
    for (unsigned i = 0; i < BLOCK; ++i)
        first[(at + i) & (EARLIEST - 1)] = x[i];
    const float reach = std::clamp(now.size, 2.f, 37.f) * (float(RATE) / SPEED), reachBefore = std::exchange(walls, reach);
    std::array<float, SPEAKERS> share{};
    const unsigned speakers = channels - (channels > 2);
    for (unsigned c = 0; c < channels; ++c) {
        if (c == 3)
            continue;
        float total = 0;
        for (const float t : FIRST[c])
            total += 1 / (t * t);
        share[c] = std::sqrt(EARLY / (total * float(speakers)));
        for (const float t : FIRST[c]) {
            const float a = share[c] / t * before, b = share[c] / t * now.volume;
            const auto old = unsigned(t * (reachBefore > 0 ? reachBefore : reach)), next = unsigned(t * reach);
            for (unsigned i = 0; i < BLOCK; ++i) {
                const float rise = float(i + 1) / BLOCK;
                const float from = first[(at + i - old) & (EARLIEST - 1)], to = first[(at + i - next) & (EARLIEST - 1)];
                out[c * BLOCK + i] += from * a * (1 - rise) + to * b * rise;
            }
        }
    }

    // Read the delay lines and apply their losses.
    alignas(16) std::array<std::array<float, BLOCK>, LINES> y;
    for (unsigned k = 0; k < LINES; ++k) {
        const float* ring = lines.data() + k * LONGEST;
        const auto copy = [&](unsigned length, float* to) {
            const unsigned start = (at - length) & (LONGEST - 1), run = std::min(BLOCK, LONGEST - start);
            std::copy_n(ring + start, run, to), std::copy_n(ring, BLOCK - run, to + run);
        };
        copy(lengths[k], y[k].data());
        if (fading) {
            std::array<float, BLOCK> old;
            copy(former[k], old.data());
            const float a = float(FADE - fading) / FADE;
            for (unsigned i = 0; i < BLOCK; ++i) {
                const float on = a + float(i + 1) / (BLOCK * FADE);
                y[k][i] = old[i] + (y[k][i] - old[i]) * on;
            }
        }
    }
    fading -= fading > 0;
    for (unsigned k = 0; k < LINES; k += 4) {
        float a = low[k], b = low[k + 1], c = low[k + 2], d = low[k + 3];
        for (unsigned i = 0; i < BLOCK; ++i) {
            y[k][i] = a = y[k][i] * loss[k] + a * smooth[k], y[k + 1][i] = b = y[k + 1][i] * loss[k + 1] + b * smooth[k + 1];
            y[k + 2][i] = c = y[k + 2][i] * loss[k + 2] + c * smooth[k + 2], y[k + 3][i] = d = y[k + 3][i] * loss[k + 3] + d * smooth[k + 3];
        }
        low[k] = a, low[k + 1] = b, low[k + 2] = c, low[k + 3] = d;
        for (unsigned j = k; j < k + 4; ++j)
            low[j] = std::abs(low[j]) < 1e-15f ? 0.f : low[j];
    }
    const float loud = level / std::sqrt(float(speakers));
    for (unsigned c = 0; c < channels; ++c)
        if (c != 3)
            for (unsigned k = 0; k < LINES; ++k) {
                const Four from = side(c, k) * loud * before, rise = side(c, k) * loud * (now.volume - before) * (1.f / BLOCK);
                for (unsigned i = 0; i < BLOCK; i += 4) {
                    const float n[4]{float(i + 1), float(i + 2), float(i + 3), float(i + 4)};
                    (Four::load(out + c * BLOCK + i) + Four::load(y[k].data() + i) * (from + rise * Four::load(n))).store(out + c * BLOCK + i);
                }
            }

    // Lossless feedback through a Hadamard matrix.
    for (unsigned step = 1; step < LINES; step *= 2)
        for (unsigned k = 0; k < LINES; ++k)
            if (!(k & step))
                for (unsigned i = 0; i < BLOCK; i += 4) {
                    const Four a = Four::load(y[k].data() + i), b = Four::load(y[k | step].data() + i);
                    (a + b).store(y[k].data() + i), (a + b * -1.f).store(y[k | step].data() + i);
                }
    const unsigned start = at & (LONGEST - 1); // A multiple of BLOCK.
    for (unsigned k = 0; k < LINES; ++k) {
        float* ring = lines.data() + k * LONGEST + start;
        const Four sign = std::popcount(k * 7) & 1 ? -.25f : .25f;
        for (unsigned i = 0; i < BLOCK; i += 4)
            (Four::load(y[k].data() + i) * .25f + Four::load(x.data() + i) * sign).store(ring + i);
    }
    at += BLOCK;
}
} // namespace raysynapse::sound::core
