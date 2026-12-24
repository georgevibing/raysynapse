#include "core.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::sound::core {
namespace {
// Eight samples around the wanted moment, for 256 moments between two samples. Playing faster than recorded
// folds high tones back as noise, so faster rates use filters that cut lower.
constexpr unsigned TAPS = 8, PHASES = 256;
constexpr std::array<float, 5> CUTS{1.f, .8f, .6f, .42f, .27f};
constexpr float PI = 3.14159265358979f;
constexpr std::uint32_t PATIENCE = RATE;     // Without a beat for this long the mix rests.
constexpr std::uint32_t LATE = RATE / 2;     // A short sound that loads longer than this is not played.
constexpr std::uint32_t TAIL = 96;           // The end of a file that does not end in silence is rounded off.
constexpr float SETTLE = .005f, BREATH = .04f;

unsigned filterOf(float rate) {
    unsigned i = 0;
    while (i + 1 < CUTS.size() && rate * CUTS[i] > 1.06f)
        ++i;
    return i;
}
double bessel(double x) { // I0, for the window.
    double sum = 1, term = 1;
    for (int k = 1; k < 24; ++k)
        term *= x * x / (4. * k * k), sum += term;
    return sum;
}
// A fade by sound power, so that two sounds that cross keep their loudness.
float power(float x) {
    return x <= 0 ? 0.f : x >= 1 ? 1.f : std::sin(x * PI * .5f);
}
} // namespace

float Limiter::process(float* samples) {
    static const float back = 1 - std::exp(-1.f / (.12f * RATE)); // Comes back in 0.12 s.
    float least = 1;
    sum = 0;
    for (const float v : held)
        sum += v;
    for (unsigned i = 0; i < BLOCK; ++i) {
        float peak = 0;
        for (unsigned c = 0; c < CHANNELS; ++c)
            peak = std::max(peak, std::abs(samples[c * BLOCK + i]));
        needed[at] = peak > CEILING ? CEILING / peak : 1.f;
        float gain = 1;
        for (const float v : needed)
            gain = std::min(gain, v);
        released += (1 - released) * back;
        if (released > .999999f)
            released = 1;
        released = std::min(released, gain);
        sum += double(released) - double(held[at]);
        held[at] = released;
        // Every value in the average already allows for the sample that leaves now.
        const auto applied = float(sum / AHEAD);
        least = std::min(least, applied);
        const unsigned oldest = (at + 1) % AHEAD;
        for (unsigned c = 0; c < CHANNELS; ++c) {
            delayed[c][at] = samples[c * BLOCK + i];
            samples[c * BLOCK + i] = std::clamp(delayed[c][oldest] * applied, -CEILING, CEILING);
        }
        at = oldest;
    }
    return least;
}
void Limiter::reset() {
    for (auto& channel : delayed)
        channel.fill(0);
    needed.fill(1);
    held.fill(1);
    released = 1;
}

void Core::Ramp::set(float to, float seconds) {
    target = to;
    left = std::uint32_t(std::clamp(seconds, 0.f, 3600.f) * float(RATE));
}
float Core::Ramp::step() {
    if (left <= BLOCK)
        value = target, left = 0;
    else
        value += (target - value) * (float(BLOCK) / float(left)), left -= BLOCK;
    return value;
}

Core::Core(const Limits& limits)
    : limits_(limits), voices(limits.voices), sounds(limits.sounds), buses(std::max(limits.groups, 1u)),
      beds(std::size_t(CHANNELS) * BLOCK * buses.size()), kernels(CUTS.size() * (PHASES + 1) * TAPS),
      pending(limits.voices + limits.sounds) {
    limiter.reset();
    const double beta = 5, scale = bessel(beta);
    for (std::size_t f = 0; f < CUTS.size(); ++f)
        for (unsigned p = 0; p <= PHASES; ++p) {
            float* kernel = kernels.data() + (f * (PHASES + 1) + p) * TAPS;
            std::array<double, TAPS> value{};
            double total = 0;
            for (unsigned t = 0; t < TAPS; ++t) {
                const double d = double(t) - (TAPS / 2 - 1) - double(p) / PHASES;
                const double x = 3.141592653589793 * d * CUTS[f], edge = d / (TAPS / 2);
                value[t] = std::abs(edge) >= 1 ? 0
                           : (std::abs(x) < 1e-9 ? 1 : std::sin(x) / x) * bessel(beta * std::sqrt(1 - edge * edge)) / scale;
                total += value[t];
            }
            for (unsigned t = 0; t < TAPS; ++t)
                kernel[t] = float(value[t] / total);
        }
}

Core::Voice* Core::find(std::uint32_t index, std::uint32_t version) {
    return index < voices.size() && voices[index].active && voices[index].version == version ? &voices[index] : nullptr;
}

void Core::take(std::span<const std::uint32_t> words) {
    while (!words.empty()) {
        const auto count = words[0] & 0xFFFF;
        if (count + 1 > words.size())
            return;
        apply(Op(words[0] >> 16), words.data() + 1, count);
        words = words.subspan(count + 1);
    }
}

void Core::apply(Op op, const std::uint32_t* words, std::uint32_t count) {
    const auto read = [&]<class T>(T value) {
        std::memcpy(static_cast<void*>(&value), words, std::min(sizeof(T), std::size_t(count) * 4));
        return value;
    };
    switch (op) {
    case Op::beat:
        patient = read(Beat{}).patient != 0;
        beaten = true;
        silence = 0;
        break;
    case Op::reset:
        for (auto& v : voices)
            v.active = false;
        for (std::uint32_t s = 0; s < sounds.size(); ++s) {
            sounds[s].users = 0;
            drop(s);
        }
        break;
    case Op::attach: {
        const auto a = read(Attach{});
        if (a.sound >= sounds.size())
            break;
        auto& s = sounds[a.sound];
        s.data = reinterpret_cast<const std::int16_t*>(std::uintptr_t(std::uint64_t(a.address[1]) << 32 | a.address[0]));
        s.version = a.version, s.frames = a.frames, s.channels = std::clamp(a.channels, 1u, 2u);
        s.loopEnd = a.loopEnd > 0 && a.loopEnd <= a.frames ? a.loopEnd : a.frames;
        s.loopStart = a.loopStart < s.loopEnd ? a.loopStart : 0;
        s.users = 0, s.leaving = false;
        break;
    }
    case Op::drop: {
        const auto d = read(Drop{});
        if (d.sound < sounds.size() && sounds[d.sound].version == d.version) {
            sounds[d.sound].leaving = true;
            for (auto& v : voices)
                if (v.active && v.sound == d.sound && v.soundVersion == d.version && !v.leaving)
                    v.leaving = true, v.fade.set(0, SETTLE);
            drop(d.sound);
        }
        break;
    }
    case Op::start: {
        const auto s = read(Start{});
        if (s.voice >= voices.size() || s.sound >= sounds.size() || voices[s.voice].active)
            break;
        auto& v = voices[s.voice] = Voice{};
        v.active = true, v.version = s.version, v.sound = s.sound, v.soundVersion = s.soundVersion;
        v.group = s.group < buses.size() ? s.group : 0;
        v.loop = s.loop != 0, v.held = s.held != 0;
        v.volume.set(s.volume, 0), v.volume.step();
        v.pitch.set(s.pitch, 0), v.rate = v.pitch.step();
        v.pan = s.pan;
        v.delay = std::uint32_t(double(s.delay) * RATE + .5);
        v.at = std::uint64_t(double(s.from) * RATE + .5) << 32;
        if (s.fade > 0)
            v.fade.value = 0, v.fade.set(1, s.fade);
        if (v.held)
            v.gate.value = v.gate.target = 0;
        break;
    }
    case Op::stop: {
        const auto s = read(Stop{});
        if (auto* v = find(s.voice, s.version))
            v->leaving = true, v->fade.set(0, std::max(s.fade, 0.f));
        break;
    }
    case Op::volume: {
        const auto g = read(Glide{});
        if (auto* v = find(g.voice, g.version))
            v->volume.set(g.value, g.seconds);
        break;
    }
    case Op::pitch: {
        const auto g = read(Glide{});
        if (auto* v = find(g.voice, g.version))
            v->pitch.set(g.value, g.seconds);
        break;
    }
    case Op::hold: {
        const auto h = read(Hold{});
        if (auto* v = find(h.voice, h.version))
            v->held = h.on != 0;
        break;
    }
    case Op::group: {
        const auto g = read(Group{});
        if (g.group >= buses.size())
            break;
        auto& bus = buses[g.group];
        // Children come after their parents, so one pass from the last to the first mixes the tree.
        bus.parent = g.parent < g.group ? g.parent : 0;
        bus.volume.set(g.volume, g.seconds);
        break;
    }
    case Op::holdGroup: {
        const auto h = read(HoldGroup{});
        if (h.group < buses.size())
            buses[h.group].held = h.on != 0;
        break;
    }
    }
}

void Core::finish(Voice& voice, std::uint32_t index, What what) {
    voice.active = false;
    if (pendingCount < pending.size())
        pending[pendingCount++] = {index, voice.version, what, 0};
    if (voice.attached) {
        --sounds[voice.sound].users;
        drop(voice.sound);
    }
}
void Core::drop(std::uint32_t sound) {
    auto& s = sounds[sound];
    if (!s.leaving || s.users)
        return;
    if (pendingCount < pending.size())
        pending[pendingCount++] = {sound, s.version, What::dropped, 0};
    s = Samples{};
}

// Fill source[0], and source[1] of a stereo file, from the voice's position on.
void Core::read(Voice& voice, const Samples& samples, unsigned from, unsigned count, float rate) {
    const unsigned channels = samples.channels;
    const std::int64_t start = samples.loopStart, end = voice.loop ? samples.loopEnd : samples.frames, length = end - start;
    constexpr std::uint64_t one = 1ull << 32;
    const auto wrap = [&] {
        if (voice.loop && std::int64_t(voice.at >> 32) >= end) {
            const auto over = (voice.at >> 32) - std::uint64_t(end);
            voice.at = (std::uint64_t(start) + over % std::uint64_t(length)) << 32 | (voice.at & (one - 1));
            voice.looped = true;
        }
    };
    unsigned i = from;
    const unsigned last = from + count;
    for (unsigned c = 0; c < channels; ++c)
        std::fill(source[c].begin(), source[c].begin() + from, 0.f); // Another voice was here.
    if (voice.rate == 1 && rate == 1 && !(voice.at & (one - 1))) { // As recorded.
        while (i < last) {
            wrap();
            const auto at = std::int64_t(voice.at >> 32);
            const auto run = unsigned(std::min<std::int64_t>(last - i, std::max<std::int64_t>(end - at, 0)));
            if (!run)
                break;
            const auto* in = samples.data + at * channels;
            for (unsigned c = 0; c < channels; ++c)
                for (unsigned k = 0; k < run; ++k)
                    source[c][i + k] = float(in[k * channels + c]) * (1.f / 32768);
            i += run;
            voice.at += std::uint64_t(run) << 32;
        }
    } else {
        const float* kernel = kernels.data() + std::size_t(filterOf(std::max(voice.rate, rate))) * (PHASES + 1) * TAPS;
        auto step = std::uint64_t(double(voice.rate) * double(one));
        const auto turn = std::int64_t((double(rate) - double(voice.rate)) * double(one) / count);
        for (; i < last; ++i) {
            wrap();
            const auto at = std::int64_t(voice.at >> 32);
            if (at >= end)
                break;
            const auto fraction = std::uint32_t(voice.at);
            const float* a = kernel + std::size_t(fraction >> 24) * TAPS;
            const float blend = float(fraction & 0xFFFFFF) * (1.f / 16777216);
            const auto first = at - (std::int64_t(TAPS) / 2 - 1);
            std::array<std::int16_t, TAPS * 2> edge;
            const std::int16_t* in;
            if (first >= (voice.looped ? start : 0) && first + std::int64_t(TAPS) <= end)
                in = samples.data + first * channels;
            else { // Near a seam or an end.
                for (unsigned t = 0; t < TAPS; ++t) {
                    auto f = first + t;
                    if (voice.loop && f >= end)
                        f = start + (f - end) % length;
                    else if (voice.looped && f < start)
                        f = end - 1 - (start - 1 - f) % length;
                    for (unsigned c = 0; c < channels; ++c)
                        edge[t * channels + c] = f < 0 || f >= end ? std::int16_t(0) : samples.data[f * channels + c];
                }
                in = edge.data();
            }
            for (unsigned c = 0; c < channels; ++c) {
                std::array<float, 4> total{};
                for (unsigned t = 0; t < TAPS; t += 4)
                    for (unsigned k = 0; k < 4; ++k)
                        total[k] += float(in[(t + k) * channels + c]) * (a[t + k] + (a[t + k + TAPS] - a[t + k]) * blend);
                source[c][i] = (total[0] + total[1] + total[2] + total[3]) * (1.f / 32768);
            }
            step += std::uint64_t(turn);
            voice.at += step;
        }
    }
    for (unsigned c = 0; c < channels; ++c)
        std::fill(source[c].begin() + i, source[c].begin() + last, 0.f);
    if (voice.loop)
        return wrap();
    // A file cut in the middle of a wave would click. Its last 2 ms go to silence.
    const auto now = std::int64_t(voice.at >> 32);
    const auto tail = std::min<std::int64_t>(TAIL, end / 4);
    if (now + tail <= end || rate <= 0)
        return;
    for (unsigned k = from; k < i; ++k) {
        const float ahead = float(end - now) + float(i - k) * rate;
        if (ahead < float(tail))
            for (unsigned c = 0; c < channels; ++c)
                source[c][k] *= std::max(0.f, ahead / float(tail));
    }
}

bool Core::mixVoice(Voice& v, std::uint32_t index) {
    auto& samples = sounds[v.sound];
    if (!v.attached) {
        if (samples.version != v.soundVersion || !samples.data || samples.leaving) {
            v.waited += BLOCK;
            if (v.leaving)
                finish(v, index, What::stopped);
            else if (!v.loop && v.waited > LATE)
                finish(v, index, What::late);
            return false;
        }
        v.attached = true;
        ++samples.users;
        const auto at = v.at >> 32;
        if (at >= samples.frames) {
            if (!v.loop) {
                finish(v, index, What::finished);
                return false;
            }
            const auto length = samples.loopEnd - samples.loopStart;
            v.at = (samples.loopStart + (at - samples.loopStart) % length) << 32;
            v.looped = true;
        }
    }
    bool hold = v.held;
    for (auto g = v.group;; g = buses[g].parent) {
        hold |= buses[g].held;
        if (!g)
            break;
    }
    if (hold != (v.gate.target == 0))
        v.gate.set(hold ? 0.f : 1.f, SETTLE);
    if (hold && v.gate.value == 0) { // Paused. A stop needs no fade then.
        if (v.leaving)
            finish(v, index, What::stopped);
        return false;
    }
    unsigned from = 0;
    if (v.delay) {
        if (v.leaving) {
            finish(v, index, What::stopped);
            return false;
        }
        if (v.delay >= BLOCK) {
            v.delay -= BLOCK;
            return false;
        }
        from = std::exchange(v.delay, 0u);
    }
    const float turn = (v.pan + 1) * PI * .25f;
    const auto place = [&](float level) {
        std::array<float, 4> g{};
        if (samples.channels == 1)
            g = {std::cos(turn), std::sin(turn), 0, 0};
        else if (v.pan <= 0) // Move one side of a stereo file into the other.
            g = {1, 0, std::sin(v.pan * PI * -.5f), std::cos(v.pan * PI * .5f)};
        else
            g = {std::cos(v.pan * PI * .5f), std::sin(v.pan * PI * .5f), 0, 1};
        for (auto& x : g)
            x *= level;
        return g;
    };
    if (v.fresh)
        v.gains = place(v.volume.value * power(v.fade.value) * v.gate.value);
    v.fresh = false;
    const float rate = v.pitch.step();
    read(v, samples, from, BLOCK - from, rate);
    v.rate = rate;
    const auto next = place(v.volume.step() * power(v.fade.step()) * v.gate.step());
    float* bed = beds.data() + std::size_t(v.group) * CHANNELS * BLOCK;
    for (unsigned c = 0; c < samples.channels; ++c)
        for (unsigned side = 0; side < CHANNELS; ++side) {
            const float a = v.gains[c * 2 + side], slope = (next[c * 2 + side] - a) * (1.f / BLOCK);
            if (a == 0 && slope == 0)
                continue;
            float* to = bed + side * BLOCK;
            const float* x = source[c].data();
            for (unsigned i = 0; i < BLOCK; ++i)
                to[i] += x[i] * (a + slope * float(i + 1));
        }
    v.gains = next;
    if (v.leaving && v.fade.value == 0)
        finish(v, index, What::stopped);
    else if (!v.loop && (v.at >> 32) >= samples.frames)
        finish(v, index, What::finished);
    return true;
}

const float* Core::mix() {
    if (beaten && !patient)
        silence += silence < PATIENCE ? BLOCK : 0;
    const bool resting = beaten && !patient && silence >= PATIENCE;
    if (resting != (breath.target == 0))
        breath.set(resting ? 0.f : 1.f, BREATH);
    std::fill(beds.begin(), beds.end(), 0.f);
    seen.playing = seen.heard = 0;
    if (breath.value > 0 || breath.target > 0)
        for (std::uint32_t i = 0; i < voices.size(); ++i)
            if (voices[i].active) {
                ++seen.playing;
                seen.heard += mixVoice(voices[i], i);
            }
    const float before = breath.value, after = breath.step();
    for (auto g = std::uint32_t(buses.size()); g-- > 0;) {
        auto& bus = buses[g];
        const float a = bus.volume.value * (g ? 1 : before), b = bus.volume.step() * (g ? 1 : after);
        const float* in = beds.data() + std::size_t(g) * CHANNELS * BLOCK;
        float* to = g ? beds.data() + std::size_t(bus.parent) * CHANNELS * BLOCK : out.data();
        for (unsigned c = 0; c < CHANNELS; ++c)
            for (unsigned i = 0; i < BLOCK; ++i) {
                const float x = in[c * BLOCK + i] * (a + (b - a) * (float(i + 1) * (1.f / BLOCK)));
                to[c * BLOCK + i] = g ? to[c * BLOCK + i] + x : x;
            }
    }
    float probe = 0; // Zero times anything finite is zero.
    for (const float x : out)
        probe += x * 0.f;
    if (probe != 0) {
        out.fill(0);
        limiter.reset();
        ++seen.faults;
    }
    seen.reduction = std::min(seen.reduction, limiter.process(out.data()));
    for (const float x : out)
        seen.peak = std::max(seen.peak, std::abs(x));
    seen.resting = breath.value == 0;
    clock += BLOCK;
    return out.data();
}

std::uint32_t Core::events(std::span<Event> to) {
    const auto count = std::min(std::uint32_t(to.size()), pendingCount);
    std::copy_n(pending.begin(), count, to.begin());
    std::copy(pending.begin() + count, pending.begin() + pendingCount, pending.begin());
    pendingCount -= count;
    return count;
}
Snapshot Core::snapshot() {
    auto now = seen;
    now.clock[0] = std::uint32_t(clock);
    now.clock[1] = std::uint32_t(clock >> 32);
    seen.peak = 0;
    seen.reduction = 1;
    return now;
}

Outlet::Outlet(double rate) : same(rate == RATE), step(RATE / rate), kernels(same ? 0 : std::size_t(STEPS + 1) * WIDTH) {
    if (same)
        return;
    // Half of the filter is silence before the first sample.
    filled = WIDTH / 2;
    const double cut = std::min(1., 1 / step) * .94, beta = 8, scale = bessel(beta);
    for (unsigned p = 0; p <= STEPS; ++p) {
        float* kernel = kernels.data() + std::size_t(p) * WIDTH;
        double total = 0;
        std::array<double, WIDTH> value{};
        for (unsigned t = 0; t < WIDTH; ++t) {
            const double d = double(t) - (WIDTH / 2 - 1) - double(p) / STEPS, x = 3.141592653589793 * d * cut, edge = d / (WIDTH / 2);
            value[t] = std::abs(edge) >= 1 ? 0 : (std::abs(x) < 1e-9 ? 1 : std::sin(x) / x) * bessel(beta * std::sqrt(1 - edge * edge)) / scale;
            total += value[t];
        }
        for (unsigned t = 0; t < WIDTH; ++t)
            kernel[t] = float(value[t] / total);
    }
}
void Outlet::pull(Core& core, float* left, float* right, unsigned frames) {
    if (same) {
        for (unsigned i = 0; i < frames; ++i, ++taken) {
            if (taken == BLOCK)
                block = core.mix(), taken = 0;
            left[i] = block[taken], right[i] = block[BLOCK + taken];
        }
        return;
    }
    for (unsigned i = 0; i < frames; ++i, at += step) {
        while (unsigned(at) + WIDTH > filled) {
            const auto old = std::min(unsigned(at), filled); // Not read again.
            for (auto& channel : kept)
                std::copy(channel.begin() + old, channel.begin() + filled, channel.begin());
            filled -= old, at -= old;
            const float* fresh = core.mix();
            for (unsigned c = 0; c < CHANNELS; ++c)
                std::copy_n(fresh + c * BLOCK, BLOCK, kept[c].begin() + filled);
            filled += BLOCK;
        }
        const auto first = unsigned(at);
        const double phase = (at - first) * STEPS;
        const auto p = std::min(unsigned(phase), STEPS - 1);
        const auto blend = float(phase - p);
        const float* k = kernels.data() + std::size_t(p) * WIDTH;
        for (unsigned c = 0; c < CHANNELS; ++c) {
            const float* in = kept[c].data() + first;
            std::array<float, 4> total{};
            for (unsigned t = 0; t < WIDTH; ++t)
                total[t & 3] += in[t] * (k[t] + (k[t + WIDTH] - k[t]) * blend);
            (c ? right : left)[i] = total[0] + total[1] + total[2] + total[3];
        }
    }
}
} // namespace engine::sound::core
