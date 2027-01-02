#include "core.hpp"
#include "four.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace raysynapse::sound::core {
namespace {
namespace ears { // Head-related transfer functions: weights of shared filters for each direction.
#include "headphones.inc"
} // namespace ears
// Resampling filters: Kaiser-windowed sinc with 8 taps and 256 phases. Rates above 1 use filters with a lower cutoff,
// which prevents aliasing.
constexpr unsigned TAPS = 8, PHASES = 256;
constexpr std::array<float, 5> CUTS{1.f, .8f, .6f, .42f, .27f};
constexpr float PI = 3.14159265358979f;
constexpr std::uint32_t PATIENCE = RATE;     // Samples without a beat until the mix pauses.
constexpr std::uint32_t LATE = RATE / 2;     // Samples that a one-shot sound waits for its file before it is dropped.
constexpr std::uint32_t TAIL = 96;           // Samples of the fade at the end of a file.
constexpr float SETTLE = .005f, BREATH = .04f;
constexpr float QUIET = .001f; // -60 dBFS. A voice with a lower peak is not mixed.
constexpr float OPEN = 20000; // Hertz. The low-pass filter is off from here on.
constexpr unsigned AWAKE = RATE / BLOCK; // Blocks in a second.
constexpr unsigned AHEAD = 4; // Look-ahead of the fractional delay to an ear, in samples.
static_assert(ears::TAPS == 64 && ears::FILTERS == 8 && BLOCK >= 64);

// From 0 to 1 over a block.
constexpr auto RISE = [] {
    std::array<float, BLOCK> x{};
    for (unsigned i = 0; i < BLOCK; ++i)
        x[i] = float(i + 1) / BLOCK;
    return x;
}();
// Adds x, while its volume goes from a to b.
void add(float* to, const float* x, float a, float b) {
    if (a == b) {
        if (a != 0)
            for (unsigned i = 0; i < BLOCK; i += 4)
                (Four::load(to + i) + Four::load(x + i) * a).store(to + i);
        return;
    }
    const Four from = a, rise = b - a;
    for (unsigned i = 0; i < BLOCK; i += 4)
        (Four::load(to + i) + Four::load(x + i) * (from + rise * Four::load(RISE.data() + i))).store(to + i);
}

unsigned filterOf(float rate) {
    unsigned i = 0;
    while (i + 1 < CUTS.size() && rate * CUTS[i] > 1.06f)
        ++i;
    return i;
}
double bessel(double x) { // Modified Bessel function I0, for the Kaiser window.
    double sum = 1, term = 1;
    for (int k = 1; k < 24; ++k)
        term *= x * x / (4. * k * k), sum += term;
    return sum;
}
// Equal-power fade.
float power(float x) {
    return x <= 0 ? 0.f : x >= 1 ? 1.f : std::sin(x * PI * .5f);
}
} // namespace

bool Ease::idle() const {
    const auto open = [](const auto& gains) { return std::ranges::all_of(gains, [](float g) { return g == 1; }); };
    return released == 1 && open(needed) && open(held);
}
void Ease::begin() {
    sum = 0;
    for (const float v : held)
        sum += v;
}
float Ease::next(float need) {
    static const float back = 1 - std::exp(-1.f / (.12f * RATE)); // Release time constant of 0.12 s.
    needed[at] = need;
    if (need <= lowest)
        lowest = need, age = 0;
    else if (++age == AHEAD) { // The minimum has left the window.
        lowest = need, age = 0;
        for (unsigned k = 1; k < AHEAD; ++k)
            if (const float v = needed[(at + AHEAD - k) % AHEAD]; v < lowest)
                lowest = v, age = k;
    }
    released += (1 - released) * back;
    if (released > .999999f)
        released = 1;
    released = std::min(released, lowest);
    sum += double(released) - double(held[at]);
    held[at] = released;
    at = (at + 1) % AHEAD;
    return float(sum / AHEAD); // Every averaged value is at or below the gain that the outgoing sample needs.
}
void Ease::reset() {
    needed.fill(1);
    held.fill(1);
    released = lowest = 1, age = 0;
}

float Limiter::process(float* samples, unsigned channels, float ceiling) {
    float loudest = 0;
    for (unsigned i = 0; i < channels * BLOCK; ++i)
        loudest = std::max(loudest, std::abs(samples[i]));
    const bool idle = loudest <= ceiling && ease.idle();
    float least = 1;
    if (idle)
        ease.pass(BLOCK);
    else
        ease.begin();
    for (unsigned i = 0; i < BLOCK; ++i) {
        const unsigned oldest = (at + 1) % AHEAD;
        if (idle)
            for (unsigned c = 0; c < channels; ++c) {
                delayed[c][at] = samples[c * BLOCK + i];
                samples[c * BLOCK + i] = delayed[c][oldest];
            }
        else {
            float peak = 0;
            for (unsigned c = 0; c < channels; ++c)
                peak = std::max(peak, std::abs(samples[c * BLOCK + i]));
            const float applied = ease.next(peak > ceiling ? ceiling / peak : 1.f);
            least = std::min(least, applied);
            for (unsigned c = 0; c < channels; ++c) {
                delayed[c][at] = samples[c * BLOCK + i];
                samples[c * BLOCK + i] = std::clamp(delayed[c][oldest] * applied, -ceiling, ceiling);
            }
        }
        at = oldest;
    }
    return least;
}
void Limiter::reset() {
    for (auto& channel : delayed)
        channel.fill(0);
    ease.reset();
}

float Press::process(float* samples, unsigned channels, float before, float after, const Curves& curves) {
    std::array<float, LATE + BLOCK> x;
    // Highest interpolated value after each sample, from the sample before the first one on.
    std::array<float, BLOCK + 1> between{};
    std::array<float, BLOCK> peak{};
    constexpr unsigned FIRST = LATE - REACH; // First sample in x whose inter-sample peak is known.
    const float lowest = std::min(before, after);
    const bool open = lowest < 0;
    for (unsigned c = 0; c <= SPEAKERS; ++c) {
        if (c >= channels && c < SPEAKERS)
            continue;
        float* run = samples + c * BLOCK;
        std::copy(past[c].begin(), past[c].end(), x.begin());
        std::copy(run, run + BLOCK, x.begin() + LATE);
        std::copy(x.end() - LATE, x.end(), past[c].begin());
        std::copy(x.begin(), x.begin() + BLOCK, run);
        if (c == SPEAKERS || open)
            continue;
        float loudest = 0;
        for (unsigned i = FIRST - REACH; i < x.size(); ++i)
            loudest = std::max(loudest, std::abs(x[i]));
        for (unsigned i = 0; i < BLOCK; ++i)
            peak[i] = std::max(peak[i], std::abs(x[FIRST + i]));
        if (loudest <= lowest * .4f) // The absolute sum of each interpolation filter is below 2.5.
            continue;
        for (const auto& curve : curves) {
            const auto add = [&](unsigned i) {
                float sum = 0;
                for (unsigned t = 0; t < 2 * REACH; ++t)
                    sum += x[FIRST - REACH + i + t] * curve[t];
                between[i] = std::max(between[i], std::abs(sum));
            };
            for (unsigned i = 0; i <= BLOCK; ++i)
                add(i);
        }
    }
    float highest = 0;
    for (unsigned i = 0; i < BLOCK; ++i)
        peak[i] = std::max({peak[i], between[i], between[i + 1]}), highest = std::max(highest, peak[i]);
    if ((open || highest <= lowest) && ease.idle()) {
        ease.pass(BLOCK);
        return 1;
    }
    float least = 1;
    ease.begin();
    for (unsigned i = 0; i < BLOCK; ++i) {
        const float ceiling = before + (after - before) * RISE[i];
        const float gain = ease.next(!open && peak[i] > ceiling ? ceiling / peak[i] : 1.f);
        least = std::min(least, gain);
        for (unsigned c = 0; c < channels; ++c)
            samples[c * BLOCK + i] *= gain;
        samples[SPEAKERS * BLOCK + i] *= gain;
    }
    return least;
}
void Press::reset() {
    for (auto& run : past)
        run.fill(0);
    ease.reset();
}

void Meter::reset() {
    memory = {}, steps = {}, sum = 0, filled = at = count = 0, whole = recent = -70;
    std::ranges::fill(blocks, Blocks{});
}
void Meter::add(const float* samples, unsigned channels) {
    constexpr unsigned STEP = RATE / 10;
    // Channel weights of BS.1770-5: 1.5 dB more for the side channels. The low effects are excluded.
    static constexpr float six[]{1, 1, 1, 0, 1.41f, 1.41f}, eight[]{1, 1, 1, 0, 1, 1, 1.41f, 1.41f};
    const float* weigh = channels == 8 ? eight : six;
    const auto lufs = [](double power) { return power > 1e-7 ? float(std::max(-70., -.691 + 10 * std::log10(power))) : -70.f; };
    for (unsigned from = 0; from < BLOCK;) {
        const unsigned to = std::min(BLOCK, from + STEP - filled);
        for (unsigned c = 0; c < channels; ++c) {
            if (weigh[c] == 0)
                continue;
            auto [a1, a2, b1, b2] = memory[c];
            double power = 0;
            for (unsigned i = from; i < to; ++i) {
                const double x = double(samples[c * BLOCK + i]);
                const double shelf = 1.53512485958697 * x + a1;
                a1 = -2.69169618940638 * x + 1.69065929318241 * shelf + a2;
                a2 = 1.19839281085285 * x - .73248077421585 * shelf;
                const double y = shelf + b1;
                b1 = -2 * shelf + 1.99004745483398 * y + b2;
                b2 = shelf - .99007225036621 * y;
                power += y * y;
            }
            memory[c] = {a1, a2, b1, b2};
            for (auto& m : memory[c])
                m = std::abs(m) < 1e-15 ? 0 : m;
            sum += power * double(weigh[c]);
        }
        filled += to - from, from = to;
        if (filled < STEP)
            continue;
        steps[at] = sum / STEP, at = (at + 1) % steps.size(), ++count;
        sum = 0, filled = 0;
        const auto last = [&](unsigned n) {
            double total = 0;
            for (unsigned k = 1; k <= n; ++k)
                total += steps[(at + steps.size() - k) % steps.size()];
            return total / n;
        };
        recent = lufs(last(std::min(count, unsigned(steps.size()))));
        if (count < 4)
            continue;
        const double power = last(4);
        if (const float now = lufs(power); now > -70) {
            auto& b = blocks[std::size_t(std::clamp((now + 70) * 10, 0.f, float(blocks.size() - 1)))];
            b.energy += power, ++b.count;
        }
        const auto average = [&](double gate) {
            double total = 0;
            std::uint64_t n = 0;
            for (const auto& b : blocks)
                if (b.count && b.energy > gate * b.count)
                    total += b.energy, n += b.count;
            return n ? total / double(n) : 0.;
        };
        whole = lufs(average(average(0) * .1));
    }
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

Core::Tables::Tables(const Grow& size)
    : buses(std::max(size.groups, 1u)), ducks(size.rules), blends(size.mixes, Ramp{0, 0}),
      shares(std::size_t(size.mixes) * buses.size()), lanes(std::size_t(size.lanes) + 1) {
    for (auto& lane : lanes)
        lane.head.resize(2 * ears::FILTERS);
    lanes[0].used = true;
}
void Core::grow(Tables& next) {
    if (next.buses.size() < buses.size() || next.ducks.size() < ducks.size() || next.blends.size() < blends.size() || next.lanes.size() < lanes.size())
        return;
    std::ranges::copy(buses, next.buses.begin());
    std::ranges::copy(ducks, next.ducks.begin());
    std::ranges::copy(blends, next.blends.begin());
    for (std::size_t m = 0; m < blends.size(); ++m) // A row for each mix.
        std::copy_n(shares.data() + m * buses.size(), buses.size(), next.shares.data() + m * next.buses.size());
    std::ranges::swap_ranges(lanes, next.lanes); // A swap moves their memory and allocates nothing.
    buses.swap(next.buses), ducks.swap(next.ducks), blends.swap(next.blends), shares.swap(next.shares), lanes.swap(next.lanes);
}

Core::Core(const Limits& limits)
    : limits_(limits), voices(std::size_t(limits.voices) + FADING), sounds(limits.sounds), streams(limits.streams),
      kernels(CUTS.size() * PHASES * TAPS * 2), pending(voices.size() + limits.sounds + 16) { // 16 for Op::grow.
    Tables first(Grow{});
    grow(first);
    ranks.resize(voices.size()), mixed.resize((voices.size() + 31) / 32), told.resize(reportWords(limits.voices));
    wanted.resize(2 * streams.size() * PIECES), window.resize(2 * (FASTEST * BLOCK + 4 * TAPS));
    limiter.reset();
    double all = 0;
    std::array<double, ears::FILTERS + 1> mean{};
    for (unsigned h = 0; h < ears::HEIGHTS; ++h) {
        const double share = std::max(std::sin(3.141592653589793 * h / (ears::HEIGHTS - 1)), .01); // Solid angle of this row.
        for (unsigned t = 0; t < ears::TURNS; ++t, all += share)
            for (unsigned k = 0; k <= ears::FILTERS; ++k)
                mean[k] += share * ears::directions[h * ears::TURNS + t][k];
    }
    for (unsigned k = 0; k < ears::FILTERS; ++k)
        everywhere.gain[k] = float(mean[k] / all / 32767);
    everywhere.late[0] = float(mean[ears::FILTERS] / all / 256);
    const double beta = 5, scale = bessel(beta);
    std::array<float, TAPS> last{};
    for (std::size_t f = 0; f < CUTS.size(); ++f)
        for (unsigned p = PHASES + 1; p-- > 0;) {
            std::array<double, TAPS> value{};
            double total = 0;
            for (unsigned t = 0; t < TAPS; ++t) {
                const double d = double(t) - (TAPS / 2 - 1) - double(p) / PHASES;
                const double x = 3.141592653589793 * d * CUTS[f], edge = d / (TAPS / 2);
                value[t] = std::abs(edge) >= 1 ? 0
                           : (std::abs(x) < 1e-9 ? 1 : std::sin(x) / x) * bessel(beta * std::sqrt(1 - edge * edge)) / scale;
                total += value[t];
            }
            // Taps of each filter, then the difference to the next phase.
            for (unsigned t = 0; t < TAPS; ++t) {
                const auto now = float(value[t] / total);
                if (p < PHASES) {
                    float* kernel = kernels.data() + (f * PHASES + p) * TAPS * 2;
                    kernel[t] = now, kernel[TAPS + t] = last[t] - now;
                }
                last[t] = now;
            }
        }
    static_assert(TAPS == 2 * Press::REACH);
    for (unsigned q = 0; q < curves.size(); ++q)
        std::copy_n(kernels.data() + std::size_t(q + 1) * PHASES / 4 * TAPS * 2, TAPS, curves[q].begin());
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
        std::ranges::fill(streams, Stream{}), wantedCount = 0, tune = {}, turning = cues = false;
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
        s.users = 0, s.leaving = false, s.head = pool ? std::min(a.head, a.frames) : 0, s.loudness = a.loudness, s.peak = a.peak, s.weight = std::pow(10.f, std::max(a.loudness, -60.f) / 20);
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
        v.pitch.set(s.pitch, 0), v.rate = std::min(v.pitch.step(), float(FASTEST));
        v.pan = s.pan;
        v.treble = {s.treble, s.treble}, v.priority = std::min(s.priority, 3u);
        v.tune = s.tune, v.when = s.tune ? 1 : std::min(s.when, 3u), cues |= v.when != 0;
        v.delay = std::uint32_t(double(s.delay) * RATE + .5);
        v.at = std::uint64_t(std::min(double(s.from) * RATE + .5, double(UINT32_MAX))) << 32;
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
        // Parents come before their children, so one pass finds the volume of the whole tree.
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
    case Op::treble: {
        const auto g = read(Glide{});
        if (auto* v = find(g.voice, g.version))
            v->treble.set(g.value, g.seconds);
        break;
    }
    case Op::tone: {
        const auto t = read(Tone{});
        if (t.group < buses.size())
            buses[t.group].treble.set(t.treble, t.seconds);
        break;
    }
    case Op::level: {
        const auto l = read(Level{});
        if (l.group < buses.size())
            buses[l.group].level = l.loudness;
        break;
    }
    case Op::duck: {
        const auto d = read(Duck{});
        if (d.duck < ducks.size() && d.group < buses.size() && d.under < buses.size()) {
            if (auto& now = ducks[d.duck]; d.volume != 1) {
                if (now.rule.group != d.group)
                    now.zeros = 1;
                now.rule = d;
                if (d.from > 0) // The corner frequency lies above `from`, which keeps a tone at `from`.
                    now.bend = float(std::tan(3.141592653589793 * std::min(double(d.from) * 1.3, .45 * RATE) / RATE));
            } else // A removed rule ends with its normal release.
                now.rule.above = 1e9f, now.wait = 0;
        }
        break;
    }
    case Op::cap: {
        const auto c = read(Cap{});
        if (c.group < buses.size())
            buses[c.group].cap = c.level;
        break;
    }
    case Op::part: {
        const auto p = read(Part{});
        if (p.mix < blends.size() && p.group < buses.size())
            shares[p.mix * buses.size() + p.group] = {p.volume, p.treble};
        break;
    }
    case Op::blend: {
        const auto b = read(Blend{});
        if (b.mix < blends.size())
            blends[b.mix].set(b.amount, b.seconds);
        break;
    }
    case Op::pool: {
        const auto p = read(Pool{});
        pool = reinterpret_cast<const std::int16_t*>(std::uintptr_t(std::uint64_t(p.address[1]) << 32 | p.address[0]));
        break;
    }
    case Op::change:
        coming = read(Change{}), turning = true;
        // Voices that waited for a replaced change end without playing.
        for (std::uint32_t i = 0; i < voices.size(); ++i)
            if (auto& v = voices[i]; v.active && v.tune && v.tune != coming.tune && v.when)
                finish(v, i, What::stopped);
        break;
    case Op::room:
        echo.set(read(Room{}));
        break;
    case Op::measure:
        meter.reset();
        break;
    case Op::watch: {
        const auto w = read(Watch{});
        if (auto* v = find(w.voice, w.version))
            v->watched = true;
        break;
    }
    case Op::grow: {
        const auto g = read(Grow{});
        if (const auto at = std::uint64_t(g.address[1]) << 32 | g.address[0]) {
            grow(*reinterpret_cast<Tables*>(std::uintptr_t(at)));
            if (pendingCount < pending.size())
                pending[pendingCount++] = {g.address[0], g.address[1], What::grown, 0};
        } else if (g.groups > buses.size() || g.rules > ducks.size() || g.mixes > blends.size() || g.lanes >= lanes.size()) {
            Tables larger(g);
            grow(larger);
        }
        break;
    }
    case Op::ceiling: {
        const float level = read(Ceiling{}).level;
        if ((level > 0) != (ceiling > 0))
            limiter.reset(); // Its delayed samples are from before the change.
        ceiling = level;
        break;
    }
    case Op::ears:
        headphones = read(Ears{}).headphones != 0, most = read(Ears{}).most;
        break;
    case Op::place: {
        const auto p = read(Place{});
        auto* v = find(p.voice, p.version);
        if (!v)
            break;
        v->spotTo = {p.way[0][0], p.way[0][1], p.way[0][2], p.way[1][0], p.way[1][1], p.way[1][2], p.volume, p.treble, p.pitch, p.echo};
        v->spotLeft = std::uint32_t(std::clamp(p.seconds, 0.f, 10.f) * float(RATE));
        if (!v->placed || !v->spotLeft)
            v->spot = v->spotTo, v->spotLeft = 0;
        v->placed = true;
        break;
    }
    }
}

void Core::free(Voice& voice) {
    if (voice.stream != NONE)
        streams[voice.stream] = {};
    voice.stream = NONE;
}
void Core::finish(Voice& voice, std::uint32_t index, What what) {
    voice.active = false;
    free(voice);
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

// A streamed loop counts its frames across repetitions, in 32 bits. Halfway it moves back by whole repetitions, to a
// frame behind the intro and the frames that stay in memory. The pieces that it has keep their samples and their slots,
// and only their numbers and the phase change, so nothing is read again.
void Core::rewind(Voice& v) {
    const auto& s = sounds[v.sound];
    const std::uint64_t at = v.at >> 32, length = s.loopEnd - s.loopStart, turn = std::uint64_t(PIECE) * PIECES;
    const auto least = std::uint64_t(std::max(s.loopStart, s.head)) + 2 * PIECE;
    if (at < least)
        return;
    const auto back = (at - least) / length * length, phase = v.phase + back;
    v.at -= back << 32, v.phase = std::uint32_t(phase % turn);
    if (v.stream != NONE)
        for (auto& piece : streams[v.stream].piece)
            piece -= std::uint32_t(phase / turn * PIECES);
}

// Streaming: the first frames of a file stay in memory, and the pieces after them are requested ahead of the playback
// position. Piece numbers keep increasing across loops, so a loop point needs no special case.
bool Core::supply(Voice& v, std::uint32_t index, bool audible) {
    const auto& samples = sounds[v.sound];
    if (v.loop && v.at >> 63)
        rewind(v);
    const auto at = v.at >> 32, end = v.loop ? std::uint64_t(UINT32_MAX) : std::uint64_t(samples.frames);
    const auto speed = double(std::max(v.rate, v.rateNext));
    const auto kept = (v.loop ? std::min(samples.head, samples.loopEnd) : samples.head) / PIECE;
    const auto first = std::uint32_t((at - std::min<std::uint64_t>(at, TAPS) + v.phase) / PIECE);
    const auto begins = [&](std::uint32_t k) { return std::uint64_t(k) * PIECE - v.phase; };
    if (audible && v.stream == NONE && first + PIECES > kept) {
        auto it = std::ranges::find(streams, UINT32_MAX, &Stream::voice);
        if (it == streams.end())
            it = std::ranges::find(streams, false, &Stream::wanted);
        if (it == streams.end())
            ++seen.crowded;
        else {
            if (it->voice != UINT32_MAX)
                free(voices[it->voice]);
            v.stream = std::uint32_t(it - streams.begin()), it->voice = index;
        }
    }
    auto* stream = v.stream != NONE ? &streams[v.stream] : nullptr;
    if (stream)
        stream->wanted = audible;
    if (stream && audible)
        for (auto k = first; k < first + PIECES && begins(k) < end; ++k) {
            const auto slot = k % PIECES;
            if (k < kept || (stream->asked[slot] && stream->piece[slot] == k) || wantedCount == wanted.size())
                continue;
            stream->asked[slot] = true, stream->here[slot] = false, stream->piece[slot] = k, stream->ticket[slot] = ++tickets;
            wanted[wantedCount++] = {v.sound, v.soundVersion, std::uint32_t(begins(k)), v.loop, v.stream, slot, tickets};
        }
    const auto has = [&](unsigned blocks) {
        const auto to = std::min(end, at + std::uint64_t(speed * blocks * BLOCK) + TAPS);
        for (auto k = first; begins(k) < to; ++k)
            if (k >= kept && !(stream && stream->piece[k % PIECES] == k && stream->here[k % PIECES]))
                return false;
        return true;
    };
    v.here = has(1);
    return v.here && has(3); // A fade-out takes two blocks, so an underrun has to be known that early.
}
std::uint32_t Core::wants(std::span<Want> to) {
    const auto count = std::min(std::uint32_t(to.size()), wantedCount);
    std::copy_n(wanted.begin(), count, to.begin());
    std::copy(wanted.begin() + count, wanted.begin() + wantedCount, wanted.begin());
    wantedCount -= count;
    return count;
}
void Core::have(const Want& piece) {
    if (piece.stream < streams.size() && piece.slot < PIECES)
        if (auto& s = streams[piece.stream]; s.asked[piece.slot] && s.ticket[piece.slot] == piece.ticket)
            s.here[piece.slot] = true;
}

double Core::placeOf(const Voice& v) const {
    const auto& s = sounds[v.sound];
    const double at = double(v.at) / 4294967296.;
    return v.loop && at >= s.loopEnd ? s.loopStart + std::fmod(at - s.loopStart, double(s.loopEnd - s.loopStart)) : at;
}
const Core::Voice* Core::leader() const {
    if (tune.tune)
        for (const auto& v : voices)
            if (v.active && v.tune == tune.tune && !v.when && v.attached)
                return &v;
    return nullptr;
}
void Core::conduct() {
    if (!turning && !cues)
        return;
    const auto* lead = leader();
    double line = 0;
    // Sample of this block at which it falls, or BLOCK when it is later. The end of the file, or of its loop, ends a
    // bar too.
    const auto due = [&](std::uint32_t kind) -> unsigned {
        if (!kind || !lead || (kind < 3 && tune.tempo <= 0))
            return 0;
        const auto& s = sounds[lead->sound];
        const double at = placeOf(*lead), end = lead->loop ? s.loopEnd : s.frames;
        line = end;
        if (kind < 3) {
            const double length = 60. * RATE / double(tune.tempo) * (kind == 2 ? std::max(tune.beats, 1u) : 1), first = double(tune.first) * RATE;
            line = std::min(end, first + std::ceil((at - first) / length - 1e-6) * length);
        }
        if (lead->held || buses[lead->group].still)
            return BLOCK;
        auto pitch = lead->pitch;
        const double rate = double(std::clamp(std::max(lead->rate, pitch.step() * (lead->placed ? lead->spot[8] : 1)), 1e-3f, float(FASTEST)));
        return unsigned(std::clamp(std::ceil((line - at) / rate), 0., double(BLOCK)));
    };
    if (std::exchange(cues, false))
        for (auto& v : voices)
            if (v.active && v.when && !v.tune) {
                if (const auto at = due(v.when); at < BLOCK)
                    v.when = 0, v.delay += at;
                else
                    cues = true;
            }
    if (!turning)
        return;
    bool ready = true;
    for (auto& v : voices)
        ready &= !v.active || v.tune != coming.tune || !v.tune || attach(v);
    const auto at = due(coming.when);
    if (coming.along && lead)
        for (auto& v : voices) // The start position is known here, so a streamed file can be read ahead.
            if (v.active && v.tune == coming.tune && v.when && v.attached) {
                const auto& s = sounds[v.sound];
                const auto from = std::uint64_t(coming.when ? line : placeOf(*lead)), end = std::uint64_t(v.loop ? s.loopEnd : s.frames);
                v.at = (from < end ? from : s.loopStart + (from - s.loopStart) % (end - s.loopStart)) << 32;
            }
    if (!ready || at == BLOCK)
        return;
    for (auto& v : voices) {
        if (!v.active || !v.tune)
            continue;
        if (v.tune != coming.tune)
            v.leaving = true, v.fade.set(0, std::max(coming.fade, SETTLE));
        else if (v.when)
            v.when = 0, v.delay = at;
        else if (v.leaving) // The previous piece was requested again during the crossfade.
            v.leaving = false, v.fade.set(1, coming.fade);
    }
    tune = coming, turning = false;
}

// Fill source[0], and source[1] of a stereo file, from the voice's position on.
void Core::read(Voice& voice, const Samples& samples, unsigned from, unsigned count, float rate) {
    const unsigned channels = samples.channels;
    const bool loop = voice.loop && !samples.head; // Streamed pieces are already unrolled across loops.
    const std::int64_t start = samples.head ? 0 : samples.loopStart;
    const std::int64_t end = samples.head && voice.loop ? std::int64_t(UINT32_MAX) : voice.loop ? samples.loopEnd : samples.frames, length = end - start;
    const std::int16_t* data = samples.data;
    std::int64_t origin = 0; // Frame that data starts with.
    if (samples.head) {
        const auto at = std::int64_t(voice.at >> 32), kept = std::int64_t(voice.loop ? std::min(samples.head, samples.loopEnd) : samples.head) / PIECE;
        origin = std::max<std::int64_t>(at - TAPS, 0);
        const auto room = std::int64_t(window.size() / channels);
        const auto to = std::min({end, origin + room, at + std::int64_t(double(std::max(voice.rate, rate)) * count) + 2 * TAPS});
        for (auto f = origin; f < to;) {
            const auto place = f + std::int64_t(voice.phase), k = place / PIECE, run = std::min(to, f + PIECE - place % PIECE) - f;
            const auto* in = k < kept ? samples.data + f * channels
                                      : pool + (std::size_t(voice.stream) * PIECES + std::size_t(k % PIECES)) * PIECE * 2 + (place % PIECE) * channels;
            std::copy_n(in, run * channels, window.data() + (f - origin) * channels);
            f += run;
        }
        data = window.data();
    }
    constexpr std::uint64_t one = 1ull << 32;
    const auto wrap = [&] {
        if (loop && std::int64_t(voice.at >> 32) >= end) {
            const auto over = (voice.at >> 32) - std::uint64_t(end);
            voice.at = (std::uint64_t(start) + over % std::uint64_t(length)) << 32 | (voice.at & (one - 1));
            voice.looped = true;
        }
    };
    unsigned i = from;
    const unsigned last = from + count;
    const std::array to{source[0].data() + PAST, source[1].data() + PAST};
    for (unsigned c = 0; c < channels; ++c)
        std::fill(to[c], to[c] + from, 0.f); // Clear the samples of the previous voice.
    if (voice.rate == 1 && rate == 1 && !(voice.at & (one - 1))) { // No resampling.
        while (i < last) {
            wrap();
            const auto at = std::int64_t(voice.at >> 32);
            const auto run = unsigned(std::min<std::int64_t>(last - i, std::max<std::int64_t>(end - at, 0)));
            if (!run)
                break;
            const auto* in = data + (at - origin) * channels;
            for (unsigned c = 0; c < channels; ++c)
                for (unsigned k = 0; k < run; ++k)
                    to[c][i + k] = float(in[k * channels + c]) * (1.f / 32768);
            i += run;
            voice.at += std::uint64_t(run) << 32;
        }
    } else {
        const float* kernel = kernels.data() + std::size_t(filterOf(std::max(voice.rate, rate))) * PHASES * TAPS * 2;
        auto step = std::uint64_t(double(voice.rate) * double(one));
        const auto turn = std::int64_t((double(rate) - double(voice.rate)) * double(one) / count);
        for (; i < last; ++i) {
            wrap();
            const auto at = std::int64_t(voice.at >> 32);
            if (at >= end)
                break;
            const auto fraction = std::uint32_t(voice.at);
            const float* k = kernel + std::size_t(fraction >> 24) * TAPS * 2;
            const float blend = float(fraction & 0xFFFFFF) * (1.f / 16777216);
            const auto first = at - (std::int64_t(TAPS) / 2 - 1);
            std::array<std::int16_t, TAPS * 2> edge;
            const std::int16_t* in;
            if (first >= (voice.looped ? start : 0) && first + std::int64_t(TAPS) <= end)
                in = data + (first - origin) * channels;
            else { // The filter crosses a loop point or an end of the file.
                for (unsigned t = 0; t < TAPS; ++t) {
                    auto f = first + t;
                    if (loop && f >= end)
                        f = start + (f - end) % length;
                    else if (loop && voice.looped && f < start)
                        f = end - 1 - (start - 1 - f) % length;
                    for (unsigned c = 0; c < channels; ++c)
                        edge[t * channels + c] = f < 0 || f >= end ? std::int16_t(0) : data[(f - origin) * channels + c];
                }
                in = edge.data();
            }
            static_assert(TAPS == 8);
            const Four a = Four::load(k) + Four::load(k + 8) * blend, b = Four::load(k + 4) + Four::load(k + 12) * blend;
            if (channels == 1)
                to[0][i] = (Four::samples(in) * a + Four::samples(in + 4) * b).sum() * (1.f / 32768);
            else {
                to[0][i] = (Four::left(in) * a + Four::left(in + 8) * b).sum() * (1.f / 32768);
                to[1][i] = (Four::right(in) * a + Four::right(in + 8) * b).sum() * (1.f / 32768);
            }
            step += std::uint64_t(turn);
            voice.at += step;
        }
    }
    for (unsigned c = 0; c < channels; ++c)
        std::fill(to[c] + i, to[c] + last, 0.f);
    if (voice.loop)
        return wrap();
    // Fade out the last 2 ms, so that a file that does not end at zero does not click.
    const auto now = std::int64_t(voice.at >> 32);
    const auto tail = std::min<std::int64_t>(TAIL, end / 4);
    if (now + tail <= end || rate <= 0)
        return;
    for (unsigned k = from; k < i; ++k) {
        const float ahead = float(end - now) + float(i - k) * rate;
        if (ahead < float(tail))
            for (unsigned c = 0; c < channels; ++c)
                to[c][k] *= std::max(0.f, ahead / float(tail));
    }
}

// Binds a voice to its samples. False: they are not loaded yet.
bool Core::attach(Voice& v) {
    auto& samples = sounds[v.sound];
    if (v.attached || samples.version != v.soundVersion || !samples.data || samples.leaving)
        return v.attached;
    v.attached = true;
    ++samples.users;
    for (auto g = v.group; samples.loudness > -70; g = buses[g].parent) {
        if (const float to = buses[g].level; to != 0) { // The peak of the file limits the gain.
            v.trim = std::min(std::pow(10.f, (to - samples.loudness) / 20), std::max(1.f, (ceiling > 0 ? ceiling : 1) / std::max(samples.peak, 1e-3f)));
            break;
        }
        if (!g)
            break;
    }
    if (const auto at = v.at >> 32; v.loop && at >= samples.frames)
        v.at = (samples.loopStart + (at - samples.loopStart) % (samples.loopEnd - samples.loopStart)) << 32, v.looped = true;
    return true;
}

// Advances the state of a voice to the end of the next block, except its position in the file.
bool Core::prepare(Voice& v, std::uint32_t index) {
    const auto& samples = sounds[v.sound];
    if (!v.attached) {
        if (!attach(v)) {
            v.waited += BLOCK;
            if (v.leaving)
                finish(v, index, What::stopped);
            else if (!v.loop && !v.tune && v.waited > LATE)
                finish(v, index, What::late);
            return false;
        }
        if (!v.loop && (v.at >> 32) >= samples.frames) {
            finish(v, index, What::finished);
            return false;
        }
    }
    if (v.when) { // Waits for a position in the music.
        if (v.leaving)
            finish(v, index, What::stopped);
        else if (samples.head)
            supply(v, index, true);
        return false;
    }
    const auto& bus = buses[v.group];
    const bool hold = v.held || bus.still;
    if (hold != (v.gate.target == 0))
        v.gate.set(hold ? 0.f : 1.f, SETTLE);
    if (hold && v.gate.value == 0) { // Paused. A stop needs no fade then.
        if (v.leaving)
            finish(v, index, What::stopped);
        return false;
    }
    v.from = 0;
    if (v.delay) {
        if (v.leaving) {
            finish(v, index, What::stopped);
            return false;
        }
        if (v.delay >= BLOCK) {
            v.delay -= BLOCK;
            return false;
        }
        v.from = std::exchange(v.delay, 0u);
    }
    const auto level = [&](float& direct, float& echo) {
        const float all = v.trim * v.volume.value * power(v.fade.value) * v.gate.value * bus.total;
        direct = v.placed ? all * v.spot[6] : all, echo = v.placed ? all * v.spot[9] : 0;
    };
    if (v.starting)
        level(v.before, v.echoBefore), v.starting = false;
    if (v.spotLeft > BLOCK) {
        const float part = float(BLOCK) / float(v.spotLeft);
        for (std::size_t i = 0; i < v.spot.size(); ++i)
            v.spot[i] += (v.spotTo[i] - v.spot[i]) * part;
        v.spotLeft -= BLOCK;
    } else if (v.spotLeft)
        v.spot = v.spotTo, v.spotLeft = 0;
    v.rateNext = std::min(v.pitch.step() * (v.placed ? v.spot[8] : 1), float(FASTEST));
    v.octaves = std::min(v.treble.step(), bus.cut);
    v.volume.step(), v.fade.step(), v.gate.step();
    level(v.next, v.echo);
    return true;
}

// Selects the voices to mix: by priority, then by level.
void Core::choose() {
    ranked = 0;
    for (std::uint32_t i = 0; i < voices.size(); ++i) {
        auto& v = voices[i];
        v.chosen = false;
        if (!v.active)
            continue;
        ++seen.playing;
        if (v.ready = prepare(v, i); !v.ready)
            continue;
        // Hysteresis: a voice that is mixed now stays unless another one is clearly louder.
        const auto& samples = sounds[v.sound];
        const bool now = v.real.target == 1;
        const float level = std::max({v.before, v.next, v.echo});
        bool loud = level * samples.peak >= (now ? QUIET : QUIET * 1.4f);
        if (samples.head && !supply(v, i, loud) && loud)
            loud = false, seen.stalls += now && !v.fresh;
        if (loud)
            ranks[ranked++] = {float(v.priority) * 1000 + std::min(level * samples.weight * (now ? 1.5f : 1.f), 999.f), i};
    }
    const auto count = std::min(ranked, most);
    if (count < ranked)
        std::nth_element(ranks.begin(), ranks.begin() + count, ranks.begin() + ranked,
                         [](const Rank& a, const Rank& b) { return a.value != b.value ? a.value > b.value : a.voice < b.voice; });
    for (std::uint32_t i = 0; i < count; ++i)
        voices[ranks[i].voice].chosen = true;
}

// Advances the position exactly as read() does, so that the voice resumes at the right sample.
void Core::skip(Voice& v, std::uint32_t index) {
    constexpr std::uint64_t one = 1ull << 32;
    const auto& samples = sounds[v.sound];
    const std::uint64_t count = BLOCK - v.from;
    if (v.rate == 1 && v.rateNext == 1 && !(v.at & (one - 1)))
        v.at += count << 32;
    else {
        const auto turn = std::int64_t((double(v.rateNext) - double(v.rate)) * double(one) / double(count));
        v.at += count * std::uint64_t(double(v.rate) * double(one)) + std::uint64_t(turn) * (count * (count + 1) / 2);
    }
    if (const std::uint64_t end = samples.loopEnd; v.loop && !samples.head && (v.at >> 32) >= end) {
        v.at = (samples.loopStart + ((v.at >> 32) - end) % (samples.loopEnd - samples.loopStart)) << 32 | (v.at & (one - 1));
        v.looped = true;
    }
    v.rate = v.rateNext, v.before = v.next, v.echoBefore = v.echo;
    if (v.leaving && v.fade.value == 0)
        finish(v, index, What::stopped);
    else if (!v.loop && (v.at >> 32) >= samples.frames)
        finish(v, index, What::finished);
}

void Core::mixVoice(Voice& v, std::uint32_t index) {
    const auto& samples = sounds[v.sound];
    auto& bus = buses[v.group];
    const unsigned channels = samples.channels;
    const bool around = headphones && v.placed;
    auto& lane = lanes[bus.lane];
    lane.joined |= !v.fresh, lane.awake = AWAKE;
    if (v.fresh) {
        v.around = around, v.cutting = false;
        for (unsigned c = 0; c < channels; ++c)
            v.past[c].fill(0), v.aims[c] = aim(v, channels, c, v.before * v.real.value);
    }
    v.fresh = false;
    read(v, samples, v.from, BLOCK - v.from, v.rateNext);
    v.rate = v.rateNext;
    if (v.placed || v.cutting || v.octaves < WIDE)
        soften(v, channels, std::min(v.octaves < WIDE ? std::exp2(v.octaves) : 24000.f, v.placed ? v.spot[7] : 24000.f));
    v.before = v.next;
    const float realBefore = v.real.value, real = v.real.step(), level = v.next * real;
    if (v.echo > 0 || v.echoBefore > 0) {
        const float each = channels == 2 ? .70710678f : 1.f;
        for (unsigned c = 0; c < channels; ++c)
            add(lane.out.data() + SPEAKERS * BLOCK, source[c].data() + PAST, v.echoBefore * realBefore * each, v.echo * real * each);
        lane.echoing = true;
    }
    v.echoBefore = v.echo;
    if (bus.watched)
        for (unsigned c = 0; c < channels; ++c)
            for (unsigned i = PAST; i < PAST + BLOCK; ++i)
                bus.energy += source[c][i] * source[c][i] * (level * level);
    for (unsigned c = 0; c < channels; ++c) {
        std::copy(v.past[c].begin(), v.past[c].end(), source[c].begin());
        std::copy(source[c].end() - PAST, source[c].end(), v.past[c].begin());
        const auto next = aim(v, channels, c, level);
        if (v.around == around)
            paint(lane, c, v.aims[c], next, around);
        else { // The binaural mode changed: crossfade between the two paths.
            auto silent = v.aims[c];
            silent.gain.fill(0);
            paint(lane, c, v.aims[c], silent, v.around);
            silent.late = next.late;
            paint(lane, c, silent, next, around);
        }
        v.aims[c] = next;
    }
    v.around = around;
    if (v.leaving && v.fade.value == 0)
        finish(v, index, What::stopped);
    else if (!v.loop && (v.at >> 32) >= samples.frames && (!around || std::exchange(v.drained, true)))
        finish(v, index, What::finished); // One block later in binaural mode, until the delay to the ears is empty.
}

Core::Aim Core::aim(const Voice& v, unsigned channels, unsigned channel, float level) const {
    Aim a;
    if (!v.placed) {
        const float turn = (v.pan + 1) * PI * .25f, over = std::abs(v.pan) * PI * .5f;
        if (channels == 1)
            a.gain[0] = std::cos(turn), a.gain[1] = std::sin(turn);
        else if (channel == unsigned(v.pan < 0)) // Move one side of a stereo file into the other.
            a.gain[channel] = std::cos(over), a.gain[1 - channel] = std::sin(over);
        else
            a.gain[channel] = 1;
        for (auto& g : a.gain)
            g *= level;
        return a;
    }
    float x = v.spot[channel * 3], y = v.spot[channel * 3 + 1], z = v.spot[channel * 3 + 2];
    const float length = std::sqrt(x * x + y * y + z * z), sure = std::min(length, 1.f);
    if (length > 1)
        x /= length, y /= length, z /= length;
    if (headphones) {
        const float height = length > 1e-6f ? (std::asin(std::clamp(y / sure, -1.f, 1.f)) / PI + .5f) * (ears::HEIGHTS - 1) : 0;
        const auto low = std::min(unsigned(std::max(height, 0.f)), ears::HEIGHTS - 2);
        const float up = height - float(low);
        for (unsigned ear = 0; ear < 2; ++ear) { // The right ear uses the table of the left one with the direction mirrored.
            float turn = std::atan2(ear ? x : -x, z) * (ears::TURNS / (2 * PI));
            turn += turn < 0 ? float(ears::TURNS) : 0.f;
            const auto first = std::min(unsigned(turn), ears::TURNS - 1), second = (first + 1) % ears::TURNS;
            const float on = turn - float(first);
            const auto* row = ears::directions + low * ears::TURNS;
            const auto at = [&](unsigned k) {
                const float below = float(row[first][k]) * (1 - on) + float(row[second][k]) * on;
                const float above = float(row[ears::TURNS + first][k]) * (1 - on) + float(row[ears::TURNS + second][k]) * on;
                return below * (1 - up) + above * up;
            };
            for (unsigned k = 0; k < ears::FILTERS; ++k)
                a.gain[ear * ears::FILTERS + k] = level * (at(k) * (1.f / 32767) * sure + everywhere.gain[k] * (1 - sure));
            a.late[ear] = at(ears::FILTERS) * (1.f / 256) * sure + everywhere.late[0] * (1 - sure);
        }
        return a;
    }
    if (channels_ == 2) {
        const float turn = (x + 1) * PI * .25f;
        a.gain[0] = level * std::cos(turn), a.gain[1] = level * std::sin(turn);
        return a;
    }
    // Equal-power panning between the two nearest speakers. The diffuse part goes to all of them.
    struct Speaker {
        float turn; // Azimuth in degrees, positive to the right.
        unsigned channel;
    };
    static constexpr Speaker six[]{{-110, 4}, {-30, 0}, {0, 2}, {30, 1}, {110, 5}};
    static constexpr Speaker eight[]{{-150, 4}, {-90, 6}, {-30, 0}, {0, 2}, {30, 1}, {90, 7}, {150, 5}};
    const std::span<const Speaker> ring = channels_ == 6 ? std::span<const Speaker>(six) : std::span<const Speaker>(eight);
    const float turn = std::atan2(x, z) * (180 / PI), flat = std::min(x * x + z * z, 1.f);
    std::size_t next = 0;
    while (next < ring.size() && ring[next].turn <= turn)
        ++next;
    const auto &left = ring[(next + ring.size() - 1) % ring.size()], &right = ring[next % ring.size()];
    float width = right.turn - left.turn, on = turn - left.turn;
    width += width <= 0 ? 360.f : 0.f, on += on < 0 ? 360.f : 0.f;
    const float share = std::sin(on / width * PI * .5f), rest = (1 - flat) / float(ring.size());
    for (const auto& s : ring) {
        const float part = &s == &right ? share * share : &s == &left ? 1 - share * share : 0.f;
        a.gain[s.channel] = level * std::sqrt(flat * part + rest);
    }
    return a;
}

// Low-pass filter at `treble` hertz, 12 dB per octave.
void Core::soften(Voice& v, unsigned channels, float treble) {
    const bool on = treble < OPEN;
    if (!on && !v.cutting)
        return;
    // State-variable filter with trapezoidal integrators. Its state does not depend on the coefficients, so a moving
    // cutoff does not click.
    const double g = std::tan(3.141592653589793 * double(std::clamp(treble, 60.f, OPEN)) / RATE), n = 1 / (1 + g * (g + 1.4142135623730951));
    const auto a1 = float(n), a2 = float(g * n), a3 = float(g * g * n);
    // Coefficients for four samples at once: what each input and both states add to the outputs and to the next states.
    std::array<std::array<float, 4>, 6> next{}, kept{};
    for (unsigned j = 0; j < 6; ++j) {
        float s1 = j == 4, s2 = j == 5;
        for (unsigned i = 0; i < 4; ++i) {
            const float rest = float(i == j) - s2, band = a1 * s1 + a2 * rest, low = s2 + a2 * s1 + a3 * rest;
            s1 = 2 * band - s1, s2 = 2 * low - s2;
            next[j][i] = low;
        }
        kept[j] = {s1, s2, 0, 0};
    }
    for (unsigned c = 0; c < channels; ++c) {
        float* x = source[c].data() + PAST;
        auto [s1, s2] = v.cut[c];
        if (!v.cutting) // Steady state for the first sample.
            s1 = 0, s2 = x[0];
        std::array<float, 4> memory{s1, s2, 0, 0};
        for (unsigned i = 0; i < BLOCK; i += 4) {
            const auto sum = [&](const std::array<std::array<float, 4>, 6>& of) {
                const auto part = [&](unsigned j, float by) { return Four::load(of[j].data()) * by; };
                return ((part(0, x[i]) + part(1, x[i + 1])) + (part(2, x[i + 2]) + part(3, x[i + 3]))) + (part(4, memory[0]) + part(5, memory[1]));
            };
            const Four y = sum(next), state = sum(kept);
            if (on == v.cutting)
                y.store(x + i);
            else {
                const Four in = Four::load(x + i), a = on ? in : y, b = on ? y : in;
                (a + (b + a * -1.f) * Four::load(RISE.data() + i)).store(x + i);
            }
            state.store(memory.data());
        }
        // Flush denormals, which are slow on some processors.
        for (unsigned k = 0; k < 2; ++k)
            v.cut[c][k] = std::abs(memory[k]) < 1e-15f ? 0.f : memory[k];
    }
    v.cutting = on;
}

void Core::paint(Lane& lane, unsigned channel, const Aim& from, const Aim& to, bool around) {
    const float* x = source[channel].data() + PAST;
    if (!around) {
        for (unsigned s = 0; s < channels_; ++s)
            add(lane.out.data() + s * BLOCK, x, from.gain[s], to.gain[s]);
        return;
    }
    // Fractional delay by `late` samples.
    const auto delay = [&](float late, std::array<float, BLOCK>& y) {
        const float all = std::min(late, float(PAST - TAPS - AHEAD)) + AHEAD;
        const auto whole = unsigned(std::ceil(all));
        const float phase = (float(whole) - all) * PHASES;
        const auto p = std::min(unsigned(phase), PHASES - 1);
        const float* k = kernels.data() + std::size_t(p) * TAPS * 2;
        std::array<float, TAPS> h;
        for (unsigned t = 0; t < TAPS; ++t)
            h[t] = k[t] + k[TAPS + t] * (phase - float(p));
        const float* in = x - whole - (TAPS / 2 - 1);
        for (unsigned i = 0; i < BLOCK; i += 4) {
            const auto at = [&](unsigned t) { return Four::load(in + i + t) * h[t]; };
            (((at(0) + at(1)) + (at(2) + at(3))) + ((at(4) + at(5)) + (at(6) + at(7)))).store(y.data() + i);
        }
    };
    std::array<float, BLOCK> heard, later;
    for (unsigned ear = 0; ear < 2; ++ear) {
        delay(from.late[ear], heard);
        if (from.late[ear] != to.late[ear]) {
            delay(to.late[ear], later);
            for (unsigned i = 0; i < BLOCK; i += 4) {
                const Four a = Four::load(heard.data() + i), rise = Four::load(RISE.data() + i);
                (a + (Four::load(later.data() + i) + a * -1.f) * rise).store(heard.data() + i);
            }
        }
        for (unsigned k = ear * ears::FILTERS; k < (ear + 1) * ears::FILTERS; ++k)
            add(lane.head[k].data() + ears::TAPS, heard.data(), from.gain[k], to.gain[k]);
    }
    lane.ringing = 2;
}

void Core::listen(Lane& lane) {
    if (!lane.ringing)
        return;
    --lane.ringing;
    auto& head = lane.head;
    for (unsigned ear = 0; ear < 2; ++ear)
        for (unsigned i = 0; i < BLOCK; i += 16) {
            float* to = lane.out.data() + ear * BLOCK + i;
            Four a = Four::load(to), b = Four::load(to + 4), c = Four::load(to + 8), d = Four::load(to + 12);
            for (unsigned k = 0; k < ears::FILTERS; ++k) {
                const float* x = head[ear * ears::FILTERS + k].data() + ears::TAPS + i;
                for (unsigned t = 0; t < ears::TAPS; ++t, --x) {
                    const Four h = ears::filters[k][t];
                    a = a + Four::load(x) * h, b = b + Four::load(x + 4) * h, c = c + Four::load(x + 8) * h, d = d + Four::load(x + 12) * h;
                }
            }
            a.store(to), b.store(to + 4), c.store(to + 8), d.store(to + 12);
        }
    for (unsigned k = 0; k < head.size(); ++k) {
        std::copy(head[k].end() - ears::TAPS, head[k].end(), head[k].begin());
        std::fill(head[k].begin() + ears::TAPS, head[k].end(), 0.f);
    }
}

void Core::balance() {
    // Children follow their parents, so one pass from the end sums the energy of each subtree.
    for (std::size_t g = buses.size(); g-- > 1;)
        buses[buses[g].parent].energy += buses[g].energy;
    for (auto& bus : buses)
        bus.duck = 1, bus.watched = false;
    seen.duck = 1;
    for (auto& d : ducks) {
        const auto& rule = d.rule;
        if (rule.above > 1e8f && d.down == 0)
            continue;
        const auto samples = [](float seconds) { return std::max(seconds * float(RATE), float(BLOCK)); };
        if (buses[rule.under].energy > rule.above * rule.above * float(BLOCK))
            d.wait = std::uint32_t(samples(rule.hold));
        else
            d.wait -= std::min(d.wait, BLOCK);
        d.down = std::clamp(d.down + (d.wait ? float(BLOCK) / samples(rule.attack) : -float(BLOCK) / samples(rule.release)), 0.f, 1.f);
        // Smoothstep in decibels. The strongest of several rules applies.
        const float gain = d.gain = std::pow(std::max(rule.volume, 1e-3f), d.down * d.down * (3 - 2 * d.down));
        auto& bus = buses[rule.group];
        seen.duck = std::min(seen.duck, gain);
        if (rule.from <= 0) // Rules with `from` filter the lane of the group instead.
            bus.duck = std::min(bus.duck, gain);
        buses[rule.under].watched = true;
    }
    for (auto& b : blends)
        b.step();
    for (std::size_t g = 0; g < buses.size(); ++g) { // Parents come first.
        auto& bus = buses[g];
        const auto& above = buses[bus.parent];
        bus.total = bus.volume.step() * bus.duck, bus.cut = bus.treble.step();
        for (std::size_t m = 0; m < blends.size(); ++m)
            if (const float amount = blends[m].value; amount > 0) {
                const auto& share = shares[m * buses.size() + g];
                bus.total *= 1 + (share.volume - 1) * amount;
                bus.cut = std::min(bus.cut, WIDE + (share.treble - WIDE) * amount);
            }
        bus.still = bus.held;
        if (g)
            bus.total *= above.total, bus.cut = std::min(bus.cut, above.cut), bus.still |= above.still, bus.watched |= above.watched;
        bus.energy = 0;
        assign(std::uint32_t(g));
    }
}

void Core::assign(std::uint32_t group) {
    auto& bus = buses[group];
    const std::uint32_t above = group ? buses[bus.parent].lane : 0;
    bus.lane = above;
    const bool capped = bus.cap < 1, own = capped || std::ranges::any_of(ducks, [&](const Ducker& d) { return d.rule.group == group && d.splits(); });
    auto it = std::ranges::find_if(lanes.begin() + 1, lanes.end(), [&](const Lane& l) { return l.used && l.group == group; });
    if (it == lanes.end()) {
        if (!own)
            return;
        it = std::ranges::find(lanes.begin() + 1, lanes.end(), false, &Lane::used);
        if (it == lanes.end()) // All are in use, possibly by a lane that still fades out.
            return;
        it->used = true, it->group = group, it->ringing = it->awake = 0, it->wet = 0, it->filled = it->echoing = false, it->cap = {-1, -1}, it->after = -1;
    } else if (!own && it->wet == 0 && !it->ringing) {
        it->used = false;
        return;
    }
    bus.lane = std::uint32_t(it - lanes.begin()), it->joined = false;
    if (!capped)
        it->cap = {-1, -1};
    else if (it->cap.target != bus.cap) {
        if (it->cap.value < 0)
            it->cap.value = bus.cap;
        it->cap.set(bus.cap, .05f);
    }
    it->before = it->after;
    const float level = it->cap.step();
    it->after = level < 0 ? -1.f : level * (group ? buses[bus.parent].total : 1.f);
    if (it->before < 0)
        it->before = it->after;
}

// High shelf of fourth order at the corner frequency of a rule: two sections with fixed poles. Their output is the
// input plus weighted high-pass and band-pass parts.
void Core::soften(Ducker& rule, Lane& lane, float gain) {
    const float from = rule.zeros, to = gain == 1 ? 1.f : std::sqrt(std::sqrt(gain));
    rule.zeros = to;
    if (from == 1 && to == 1)
        return;
    std::array<unsigned, 12> runs{};
    unsigned count = 0;
    for (unsigned c = 0; c < channels_; ++c)
        runs[count++] = c;
    runs[count++] = SPEAKERS;
    struct Section {
        float width, a1, a2, a3;
    };
    std::array<Section, 2> sections{};
    for (unsigned s = 0; s < 2; ++s) {
        const float k = s ? .76536686f : 1.8477591f, g = rule.bend, n = 1 / (1 + g * (g + k)); // Damping of a Butterworth filter.
        sections[s] = {k, n, g * n, g * g * n};
    }
    for (unsigned first = 0; first < count; first += 4) {
        const unsigned here = std::min(count - first, 4u);
        std::array<float, 4 * BLOCK> x{};
        for (unsigned c = 0; c < here; ++c)
            for (unsigned i = 0; i < BLOCK; ++i)
                x[i * 4 + c] = lane.out[runs[first + c] * BLOCK + i];
        auto* memory = rule.memory.data() + first;
        if (from == 1) // Steady state for the first sample.
            for (unsigned k = 0; k < 4; ++k)
                memory[k].fill(0), std::copy_n(x.data(), k & 1 ? 4 : 0, memory[k].begin());
        std::array<Four, 4> m{Four::load(memory[0].data()), Four::load(memory[1].data()), Four::load(memory[2].data()), Four::load(memory[3].data())};
        const Four minus = -1.f, two = 2.f;
        for (unsigned i = 0; i < BLOCK; ++i) {
            const float zeros = from + (to - from) * RISE[i];
            Four y = Four::load(x.data() + i * 4);
            for (unsigned s = 0; s < 2; ++s) {
                const auto& [width, a1, a2, a3] = sections[s];
                Four &s1 = m[s * 2], &s2 = m[s * 2 + 1];
                const Four rest = y + s2 * minus, band = s1 * a1 + rest * a2, low = s2 + (s1 * a2 + rest * a3);
                s1 = band * two + s1 * minus, s2 = low * two + s2 * minus;
                const Four high = y + (band * width + low) * minus;
                y = y + (high * (zeros * zeros - 1) + band * (width * (zeros - 1)));
            }
            y.store(x.data() + i * 4);
        }
        for (unsigned k = 0; k < 4; ++k) {
            m[k].store(memory[k].data());
            for (auto& v : memory[k])
                v = std::abs(v) < 1e-15f ? 0.f : v;
        }
        for (unsigned c = 0; c < here; ++c)
            for (unsigned i = 0; i < BLOCK; ++i)
                lane.out[runs[first + c] * BLOCK + i] = x[i * 4 + c];
    }
}

// Applies the peak ceiling of a lane. It starts at once in silence. Under a playing sound it fills its history for one
// block and then crossfades, because the limited signal is delayed.
void Core::press(Lane& lane) {
    const bool on = lane.after >= 0;
    if (lane.wet == 0 && !lane.filled) {
        if (!on)
            return;
        lane.press.reset();
    }
    if (on && !lane.filled && !lane.joined)
        lane.wet = 1;
    const float from = lane.wet, to = on ? (lane.filled || from == 1 ? 1.f : 0.f) : lane.press.idle() ? 0.f : from;
    std::array<float, (SPEAKERS + 1) * BLOCK> dry;
    const bool both = from != 1 || to != 1;
    if (both)
        dry = lane.out;
    seen.cap = std::min(seen.cap, lane.press.process(lane.out.data(), channels_, lane.before, lane.after, curves));
    if (both)
        for (unsigned c = 0; c <= SPEAKERS; ++c)
            for (unsigned i = 0; i < BLOCK; ++i) {
                float& x = lane.out[c * BLOCK + i];
                x = dry[c * BLOCK + i] + (x - dry[c * BLOCK + i]) * (from + (to - from) * RISE[i]);
            }
    lane.wet = to, lane.filled = on || to != 0;
}

void Core::join(Lane& lane) {
    listen(lane);
    auto& to = lanes[lane.group ? buses[buses[lane.group].parent].lane : 0];
    const bool silent = !lane.awake && lane.press.idle();
    lane.awake -= lane.awake > 0;
    for (std::size_t i = 0; i < ducks.size(); ++i) {
        auto& d = ducks[i];
        if (d.rule.group != lane.group || !d.splits())
            continue;
        // The strongest of several rules with the same edge applies.
        const auto same = [&](const Ducker& other) { return other.rule.group == lane.group && other.rule.from == d.rule.from && other.splits(); };
        const bool later = std::any_of(ducks.begin(), ducks.begin() + std::ptrdiff_t(i), same);
        float gain = d.rule.from > 0 && !later ? d.gain : 1.f;
        if (!later)
            for (std::size_t k = i + 1; k < ducks.size(); ++k)
                gain = same(ducks[k]) ? std::min(gain, ducks[k].gain) : gain;
        if (silent)
            d.zeros = gain == 1 ? 1.f : std::sqrt(std::sqrt(gain)), d.memory = {};
        else
            soften(d, lane, gain);
    }
    if (silent) {
        lane.press.reset(), lane.wet = lane.after >= 0 ? 1.f : 0.f, lane.filled = lane.after >= 0, lane.echoing = false;
        return;
    }
    press(lane);
    for (unsigned c = 0; c <= SPEAKERS; ++c)
        if (c < channels_ || (c == SPEAKERS && lane.echoing))
            add(to.out.data() + c * BLOCK, lane.out.data() + c * BLOCK, 1, 1);
    to.echoing |= lane.echoing, to.joined |= lane.joined, to.awake = AWAKE;
}

const float* Core::mix() {
    if (beaten && !patient)
        silence += silence < PATIENCE ? BLOCK : 0;
    const bool resting = beaten && !patient && silence >= PATIENCE;
    if (resting != (breath.target == 0))
        breath.set(resting ? 0.f : 1.f, BREATH);
    for (auto& lane : lanes)
        if (lane.used)
            lane.out.fill(0);
    auto& all = lanes[0];
    auto& out = all.out;
    balance();
    seen.playing = seen.heard = seen.crowded = 0;
    std::ranges::fill(mixed, 0u);
    if (breath.value > 0 || breath.target > 0) {
        conduct();
        choose();
        for (std::uint32_t i = 0; i < voices.size(); ++i) {
            auto& v = voices[i];
            if (!v.active || !v.ready)
                continue;
            if (v.chosen != (v.real.target == 1)) {
                if (v.fresh && !v.chosen) // Not mixed yet.
                    v.real = {0, 0};
                else
                    v.real.set(v.chosen ? 1.f : 0.f, SETTLE);
            }
            if (!v.here)
                v.real = {0, 0};
            if (v.chosen || v.real.value > 0)
                mixVoice(v, i), ++seen.heard, mixed[i / 32] |= 1u << (i % 32);
            else
                v.fresh = true, skip(v, i);
        }
    }
    for (auto g = std::uint32_t(buses.size()); g-- > 0;) // Children come last, and their lanes go into those of their parents.
        if (const auto own = buses[g].lane; own && lanes[own].group == g)
            join(lanes[own]);
    listen(all);
    echo.process(out.data() + SPEAKERS * BLOCK, std::exchange(all.echoing, false), out.data(), channels_);
    const float before = breath.value, after = breath.step();
    if (before != 1 || after != 1)
        for (unsigned c = 0; c < channels_; ++c)
            for (unsigned i = 0; i < BLOCK; ++i)
                out[c * BLOCK + i] *= before + (after - before) * RISE[i];
    const std::span<const float> heard(out.data(), SPEAKERS * BLOCK);
    float probe = 0; // 0 * x is 0 for a finite x and NaN otherwise.
    for (const float x : heard)
        probe += x * 0.f;
    if (probe != 0) {
        out.fill(0);
        for (auto& lane : lanes) {
            for (auto& filter : lane.head)
                filter.fill(0);
            lane.press.reset();
        }
        for (auto& d : ducks)
            d.memory = {};
        limiter.reset(), echo.reset();
        ++seen.faults;
    }
    if (ceiling > 0)
        seen.reduction = std::min(seen.reduction, limiter.process(out.data(), channels_, ceiling));
    for (const float x : heard)
        seen.peak = std::max(seen.peak, std::abs(x));
    if (breath.value > 0) // Not measured while paused.
        meter.add(out.data(), channels_);
    seen.resting = breath.value == 0;
    clock += BLOCK;
    std::copy_n(out.data(), channels_ * BLOCK, block.data());
    return block.data();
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
    now.loudness = meter.whole, now.recent = meter.recent;
    now.tune = tune.tune;
    if (const auto* lead = leader())
        now.place = std::uint32_t(placeOf(*lead));
    seen.peak = 0;
    seen.reduction = seen.cap = 1;
    return now;
}
std::span<const std::uint32_t> Core::report() {
    auto now = snapshot();
    now.voices = std::uint32_t(voices.size());
    auto* to = std::ranges::copy(mixed, told.data() + 1 + sizeof now / 4).out;
    for (std::uint32_t i = 0; i < voices.size(); ++i)
        if (const auto& v = voices[i]; v.active && v.watched && v.attached) {
            const Watched w{i, v.version, std::uint32_t(std::max(placeOf(v), 0.))};
            std::memcpy(to, &w, sizeof w), to += sizeof w / 4, ++now.watching;
        }
    std::memcpy(told.data() + 1, &now, sizeof now);
    told[0] = std::uint32_t(to - told.data());
    return {told.data(), told[0]};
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
void Outlet::pull(Core& core, float* out, unsigned frames) {
    const unsigned channels = core.channels();
    if (same) {
        for (unsigned i = 0; i < frames; ++i, ++taken) {
            if (taken == BLOCK)
                block = core.mix(), taken = 0;
            for (unsigned c = 0; c < channels; ++c)
                out[c * frames + i] = block[c * BLOCK + taken];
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
            for (unsigned c = 0; c < channels; ++c)
                std::copy_n(fresh + c * BLOCK, BLOCK, kept[c].begin() + filled);
            filled += BLOCK;
        }
        const auto first = unsigned(at);
        const double phase = (at - first) * STEPS;
        const auto p = std::min(unsigned(phase), STEPS - 1);
        const auto blend = float(phase - p);
        const float* k = kernels.data() + std::size_t(p) * WIDTH;
        for (unsigned c = 0; c < channels; ++c) {
            const float* in = kept[c].data() + first;
            std::array<float, 4> total{};
            for (unsigned t = 0; t < WIDTH; ++t)
                total[t & 3] += in[t] * (k[t] + (k[t + WIDTH] - k[t]) * blend);
            out[c * frames + i] = total[0] + total[1] + total[2] + total[3];
        }
    }
}
} // namespace raysynapse::sound::core
