#include "decode.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

namespace raysynapse::sound {
namespace {
constexpr std::uint32_t RATE = 48000;

template <class T>
T little(const std::byte* at) {
    T value;
    std::memcpy(&value, at, sizeof(T)); // WAV is little-endian, as are all supported platforms.
    return value;
}

class Wav final : public Reader {
    std::span<const std::byte> data;
    std::uint32_t source = 0, width = 0; // Channels in the file and bytes in a sample.
    bool real = false;                   // Floating point.
    std::uint64_t at = 0;

    float sample(std::uint64_t index) const {
        const auto* p = data.data() + index * width;
        if (real)
            return width == 8 ? float(little<double>(p)) : little<float>(p);
        switch (width) {
        case 1:
            return (float(std::uint8_t(*p)) - 128) / 128;
        case 2:
            return float(little<std::int16_t>(p)) / 32768;
        case 3:
            return float(std::int32_t(std::uint32_t(p[0]) << 8 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 24)) / 2147483648.f;
        default:
            return float(little<std::int32_t>(p)) / 2147483648.f;
        }
    }

  public:
    static std::unique_ptr<Reader> open(std::span<const std::byte> file, std::string& why) {
        auto out = std::make_unique<Wav>();
        std::uint32_t rate = 0;
        bool format = false, found = false;
        for (std::size_t p = 12; p + 8 <= file.size();) {
            const auto size = std::size_t(little<std::uint32_t>(file.data() + p + 4)), left = file.size() - p - 8;
            const auto body = file.subspan(p + 8, std::min(size, left));
            const auto is = [&](const char* name) { return !std::memcmp(file.data() + p, name, 4); };
            if (is("fmt ") && body.size() >= 16) {
                auto kind = little<std::uint16_t>(body.data());
                out->source = little<std::uint16_t>(body.data() + 2);
                rate = little<std::uint32_t>(body.data() + 4);
                out->width = std::uint32_t(little<std::uint16_t>(body.data() + 14) + 7u) / 8;
                if (kind == 0xFFFE && body.size() >= 26) // WAVE_FORMAT_EXTENSIBLE: the format follows in the extension.
                    kind = little<std::uint16_t>(body.data() + 24);
                out->real = kind == 3;
                if ((kind != 1 && kind != 3) || (out->real ? out->width != 4 && out->width != 8 : out->width < 1 || out->width > 4)) {
                    why = "The WAV file is compressed (format " + std::to_string(kind) + "). Export it as PCM with 16 or 24 bits";
                    return nullptr;
                }
                format = true;
            } else if (is("data")) {
                out->data = body; // An interrupted recording has a wrong size. Use the bytes that are present.
                found = true;
            } else if (is("smpl") && body.size() >= 60 && little<std::uint32_t>(body.data() + 28)) {
                out->info_.loopStart = little<std::uint32_t>(body.data() + 44);
                // The file stores the last sample of the loop, inclusive.
                out->info_.loopEnd = std::uint64_t(little<std::uint32_t>(body.data() + 48)) + 1;
            }
            if (size >= left)
                break;
            p += 8 + size + (size & 1);
        }
        if (!format || !found || !out->source || !rate) {
            why = "The WAV file contains no samples";
            return nullptr;
        }
        out->info_.rate = rate;
        out->info_.channels = std::min(out->source, 2u);
        out->info_.frames = out->data.size() / (std::size_t(out->source) * out->width);
        out->info_.format = "WAV";
        return out;
    }
    std::uint32_t read(float* to, std::uint32_t frames) override {
        const auto count = std::uint32_t(std::min<std::uint64_t>(frames, info_.frames - std::min(at, info_.frames)));
        for (std::uint32_t i = 0; i < count; ++i, ++at) {
            const auto first = at * source;
            if (source <= 2) {
                for (std::uint32_t c = 0; c < source; ++c)
                    *to++ = sample(first + c);
                continue;
            }
            // Left, right, centre, low effects, then pairs behind and beside. The low effects are left out.
            float left = sample(first), right = sample(first + 1);
            const float centre = sample(first + 2) * .7071f;
            left += centre, right += centre;
            for (std::uint32_t c = source > 5 ? 4 : 3; c < source; ++c)
                ((c & 1) == (source > 5 ? 0u : 1u) ? left : right) += sample(first + c) * .7071f;
            *to++ = left;
            *to++ = right;
        }
        return count;
    }
    bool seek(std::uint64_t frame) override {
        at = std::min(frame, info_.frames);
        return frame <= info_.frames;
    }
};

double bessel(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 32; ++k)
        term *= x * x / (4. * k * k), sum += term;
    return sum;
}

// Resampling to 48 kHz. The file is treated as periodic and its new length is a whole number of samples, so a seamless
// loop stays seamless. All voices of the file share this.
struct Shape {
    static constexpr int PHASES = 1024;
    std::uint32_t channels = 1, rate = RATE;
    std::uint64_t frames = 0, made = 0; // Of the file, and at 48 kHz.
    double step = 1;
    int half = 0, taps = 0;
    std::vector<float> kernel;
    std::vector<float> front, back; // The first and the last samples of the file, for the wrap-around.

    void fit(std::uint64_t count) {
        frames = count;
        made = rate == RATE ? count : std::max<std::uint64_t>(1, (count * RATE + rate / 2) / rate);
        step = double(count) / double(made);
        front.clear(), back.clear();
        if (rate == RATE)
            return;
        const double cut = std::min(1., 1 / step) * .96;
        half = int(std::ceil(24 / std::min(1., 1 / step))), taps = 2 * half;
        kernel.assign(std::size_t(PHASES + 1) * std::size_t(taps), 0);
        const double beta = 9, scale = bessel(beta);
        for (int p = 0; p <= PHASES; ++p) {
            double total = 0;
            auto* k = kernel.data() + std::size_t(p) * std::size_t(taps);
            for (int t = 0; t < taps; ++t) {
                const double d = t - (half - 1) - double(p) / PHASES, edge = d / half, x = 3.141592653589793 * d * cut;
                const double v = std::abs(edge) >= 1 ? 0 : (std::abs(x) < 1e-9 ? 1 : std::sin(x) / x) * bessel(beta * std::sqrt(1 - edge * edge)) / scale;
                k[t] = float(v), total += v;
            }
            for (int t = 0; t < taps; ++t)
                k[t] = float(k[t] / total);
        }
    }
    [[nodiscard]] std::size_t seam() const { return std::size_t(std::min<std::uint64_t>(frames, std::uint64_t(taps))); }
};

// A sequential read of a file. Continuing at the last position needs no seek.
class Tape {
    std::unique_ptr<Reader> reader;
    const Shape& shape;
    std::uint64_t next = 0;    // Frame of the file that the reader is at.
    std::vector<float> window; // Of the file, for the conversion.
    std::int64_t first = 0;    // Frame of the file at its start. Negative before the wrap-around.

    void fetch(std::uint64_t at, std::uint32_t count, float* out) {
        if (next != at)
            reader->seek(at), next = at;
        const auto got = reader->read(out, count);
        next += got;
        if (got < count) {
            std::fill(out + std::size_t(got) * shape.channels, out + std::size_t(count) * shape.channels, 0.f);
            if (!broken)
                broken = true, found = at + got;
        }
    }

  public:
    bool broken = false; // The file ended early.
    std::uint64_t found = 0;

    Tape(std::unique_ptr<Reader> r, const Shape& s) : reader(std::move(r)), shape(s) {}
    void read(std::uint64_t at, std::uint32_t count, float* out) { // Within the file, at 48 kHz.
        if (shape.rate == RATE)
            return fetch(at, count, out);
        const std::size_t channels = shape.channels;
        const auto frames = std::int64_t(shape.frames);
        const auto from = std::int64_t(double(at) * shape.step) - (shape.half - 1);
        const auto to = std::int64_t(double(at + count - 1) * shape.step) - (shape.half - 1) + shape.taps;
        if (const auto kept = std::int64_t(window.size() / channels); from >= first && from <= first + kept)
            window.erase(window.begin(), window.begin() + (from - first) * std::ptrdiff_t(channels));
        else
            window.clear();
        first = from;
        const auto seam = std::int64_t(shape.seam());
        for (auto f = first + std::int64_t(window.size() / channels); f < to;) {
            const auto old = window.size();
            if (f >= 0 && f < frames) {
                const auto run = std::uint32_t(std::min(to, frames) - f);
                window.resize(old + run * channels);
                fetch(std::uint64_t(f), run, window.data() + old);
                f += run;
                continue;
            }
            const auto inside = (f % frames + frames) % frames;
            const auto& edge = f < 0 ? shape.back : shape.front;
            const auto place = f < 0 ? inside - (frames - seam) : inside;
            for (std::size_t c = 0; c < channels; ++c)
                window.push_back(edge.empty() ? 0.f : edge[std::size_t(place) * channels + c]);
            ++f;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const double place = double(at + i) * shape.step;
            const auto whole = std::int64_t(place);
            const double phase = (place - double(whole)) * Shape::PHASES;
            const int p = std::min(int(phase), Shape::PHASES - 1), taps = shape.taps;
            const auto blend = float(phase - p);
            const auto* k = shape.kernel.data() + std::size_t(p) * std::size_t(taps);
            const auto* in = window.data() + std::size_t(whole - (shape.half - 1) - first) * channels;
            for (std::size_t c = 0; c < channels; ++c) {
                std::array<float, 4> total{};
                for (int t = 0; t < taps; ++t)
                    total[std::size_t(t & 3)] += in[std::size_t(t) * channels + c] * (k[t] + (k[t + taps] - k[t]) * blend);
                out[i * channels + c] = total[0] + total[1] + total[2] + total[3];
            }
        }
    }
};

// Integrated loudness by ITU-R BS.1770-5 at 48 kHz: K-weighting, blocks of 0.4 s every 0.1 s, a gate at -70 LUFS and
// one 10 LU below the average.
class Scale {
    static constexpr std::uint64_t HOP = RATE / 10;
    std::array<std::array<double, 4>, 2> memory{};
    std::vector<double> steps;
    std::uint64_t frames = 0;

  public:
    void add(const float* in, std::uint32_t channels, std::uint32_t count) {
        steps.resize(std::size_t((frames + count + HOP - 1) / HOP));
        for (std::uint32_t c = 0; c < channels; ++c) {
            auto [a1, a2, b1, b2] = memory[c];
            for (std::uint32_t i = 0; i < count; ++i) {
                const double x = double(in[std::size_t(i) * channels + c]);
                const double shelf = 1.53512485958697 * x + a1;
                a1 = -2.69169618940638 * x + 1.69065929318241 * shelf + a2;
                a2 = 1.19839281085285 * x - .73248077421585 * shelf;
                const double y = shelf + b1;
                b1 = -2 * shelf + 1.99004745483398 * y + b2;
                b2 = shelf - .99007225036621 * y;
                steps[std::size_t((frames + i) / HOP)] += y * y;
            }
            memory[c] = {a1, a2, b1, b2};
        }
        frames += count;
    }
    // A mono file is panned to two speakers at 0.707 each, which has the loudness of one channel at full level.
    [[nodiscard]] float loudness() const {
        std::vector<double> blocks;
        if (steps.size() < 4) {
            double sum = 0;
            for (const double s : steps)
                sum += s;
            blocks.push_back(sum / double(std::max<std::uint64_t>(frames, 1)));
        } else
            for (std::size_t i = 0; i + 4 <= steps.size(); ++i) {
                const auto length = std::min<std::uint64_t>(4 * HOP, frames - i * HOP);
                blocks.push_back((steps[i] + steps[i + 1] + steps[i + 2] + steps[i + 3]) / double(length));
            }
        const auto average = [&](double gate) {
            double sum = 0;
            std::size_t count = 0;
            for (const double b : blocks)
                if (b > gate)
                    sum += b, ++count;
            return count ? sum / double(count) : 0.;
        };
        const auto power = [](double lufs) { return std::pow(10., (lufs + .691) / 10); };
        const double gated = average(std::max(power(-70), average(power(-70)) * .1));
        return gated > 0 ? float(std::max(-70., -.691 + 10 * std::log10(gated))) : -70.f;
    }
};

std::int16_t rounded(float x) {
    return std::int16_t(std::lrintf(std::clamp((std::isfinite(x) ? x : 0) * 32768.f, -32768.f, 32767.f)));
}
constexpr std::uint32_t HEAD = 16384;  // Frames of a streamed file that stay in memory, for an immediate start.
constexpr std::uint32_t SLICE = 16384; // Frames decoded in one step.
} // namespace

std::unique_ptr<Reader> Reader::open(std::span<const std::byte> file, std::string& why) {
    why.clear();
    const auto starts = [&](const char* magic, std::size_t at = 0) {
        const auto n = std::strlen(magic);
        return file.size() >= at + n && !std::memcmp(file.data() + at, magic, n);
    };
    std::unique_ptr<Reader> out;
    if (file.empty())
        why = "The file is empty";
    else if (starts("RIFF") && starts("WAVE", 8))
        out = Wav::open(file, why);
    else if (starts("OggS"))
        out = codecs::vorbis(file, why);
    else if (starts("ID3") || (file.size() > 2 && file[0] == std::byte(0xFF) && (file[1] & std::byte(0xE0)) == std::byte(0xE0)))
        out = codecs::mp3(file, why);
    else if (starts("fLaC") || starts("FORM") || starts("ftyp", 4))
        why = "This format is not supported. Export the sound as WAV, Ogg Vorbis or MP3";
    else
        why = "This is not a sound file. Use WAV, Ogg Vorbis or MP3";
    if (!out)
        return nullptr;
    auto& i = out->info_;
    if (!i.frames || i.rate < 2000 || i.rate > 384000) {
        why = i.frames ? "The file has " + std::to_string(i.rate) + " samples a second. Use 44100 or 48000" : "The file contains no samples";
        return nullptr;
    }
    if (i.loopEnd > i.frames || i.loopStart >= i.loopEnd)
        i.loopStart = i.loopEnd = 0;
    return out;
}

struct Track::Impl {
    std::vector<std::byte> file;
    std::string ignored; // Unused: the first pass opened the same bytes.
    float longest;
    std::uint64_t most;
    Reader::Info info;
    Shape shape;
    std::unique_ptr<Tape> tape; // Of the measuring pass.
    Scale scale;
    std::uint64_t at = 0;
    bool opened = false, done = false;
    std::vector<float> floats;
    std::vector<std::unique_ptr<Tape>> copies;

    std::unique_ptr<Tape> open() {
        auto reader = Reader::open(file, ignored);
        return reader ? std::make_unique<Tape>(std::move(reader), shape) : nullptr;
    }
    // From the start, for a file that holds `frames` frames. Returns the error, or an empty string.
    std::string begin(Pcm& to, std::uint64_t frames) {
        shape.fit(frames);
        tape = open(), scale = {}, at = 0;
        if (const auto seam = shape.seam()) {
            shape.front.assign(seam * shape.channels, 0);
            if (auto ahead = Reader::open(file, ignored))
                ahead->read(shape.front.data(), std::uint32_t(seam));
        }
        const auto moved = [&](std::uint64_t f) { return std::uint32_t(std::min(f, frames) * shape.made / frames); };
        to = {};
        to.rate = info.rate, to.channels = info.channels, to.format = info.format, to.frames = std::uint32_t(shape.made);
        if (info.loopEnd)
            to.loopStart = moved(info.loopStart), to.loopEnd = moved(info.loopEnd);
        const auto turn = to.loopEnd ? to.loopEnd - to.loopStart : to.frames;
        if (double(shape.made) > double(longest) * RATE && turn > HEAD)
            to.head = HEAD;
        const auto samples = std::uint64_t(to.head ? to.head : to.frames) * to.channels;
        if (const auto bytes = samples * sizeof(std::int16_t); bytes > most) {
            const auto megabytes = [](std::uint64_t n) { return std::to_string((n + 524288) >> 20) + " MB"; };
            return "Its samples need " + megabytes(bytes) + ", which exceeds the " + megabytes(most) + " of Config::memory. Raise it, or lower Config::stream so that the file is read while it plays";
        }
        to.samples.reserve(std::size_t(samples));
        return {};
    }
};
Track::Track(std::vector<std::byte> file, float whole, std::uint64_t most) : impl(std::make_unique<Impl>()) {
    impl->file = std::move(file), impl->longest = whole, impl->most = most;
}
Track::~Track() = default;
std::uint64_t Track::bytes() const {
    return pcm.samples.size() * 2 + (pcm.head ? impl->file.size() : 0);
}
bool Track::step() {
    auto& m = *impl;
    if (m.done)
        return false;
    const auto end = [&](std::string why) {
        problem = std::move(why), m.done = true, m.tape = nullptr;
        if (!problem.empty() || !pcm.head)
            m.file = {};
        if (!problem.empty())
            pcm = {};
        return false;
    };
    if (!std::exchange(m.opened, true)) {
        if (const auto reader = Reader::open(m.file, problem))
            m.info = reader->info();
        else
            return end(problem);
        m.shape.channels = m.info.channels, m.shape.rate = m.info.rate;
        // Positions are 32-bit frames and count on across loops.
        constexpr std::uint64_t LONGEST = UINT32_MAX / 4 / RATE;
        if (m.info.frames > LONGEST * m.info.rate)
            return end("The file is " + std::to_string(m.info.frames / m.info.rate) + " seconds long. The mixer plays files of up to " + std::to_string(LONGEST) + " seconds. Split it");
        auto why = m.begin(pcm, m.info.frames);
        return why.empty() || end(std::move(why));
    }
    const auto count = std::uint32_t(std::min<std::uint64_t>(SLICE, m.shape.made - m.at));
    const std::size_t channels = m.shape.channels;
    m.floats.resize(std::size_t(count) * channels);
    if (!m.tape) // Opened in the last step.
        return end("The file is damaged, or there is not enough memory to read it");
    m.tape->read(m.at, count, m.floats.data());
    if (m.tape->broken) { // Shorter than its header states. Use the frames that are present.
        if (!m.tape->found)
            return end("The file is damaged. No part of it can be read");
        auto why = m.begin(pcm, m.tape->found);
        return why.empty() || end(std::move(why));
    }
    for (auto& x : m.floats)
        x = std::isfinite(x) ? x : 0, pcm.peak = std::max(pcm.peak, std::abs(x));
    m.scale.add(m.floats.data(), m.shape.channels, count);
    if (!pcm.head || m.at < pcm.head)
        for (const float x : m.floats)
            pcm.samples.push_back(rounded(x));
    m.at += count;
    if (m.at < m.shape.made)
        return true;
    pcm.loudness = m.scale.loudness();
    if (const auto seam = m.shape.seam()) { // The end is known now, so the first samples can be filtered.
        m.shape.back.assign(seam * channels, 0);
        if (auto last = Reader::open(m.file, m.ignored); last && last->seek(m.shape.frames - seam))
            last->read(m.shape.back.data(), std::uint32_t(seam));
        const auto few = std::uint32_t(std::min<std::uint64_t>(m.shape.made, std::uint64_t(double(m.shape.half) / m.shape.step) + 1));
        m.floats.resize(std::size_t(few) * channels);
        if (auto again = m.open())
            again->read(0, few, m.floats.data());
        for (std::size_t i = 0; i < m.floats.size(); ++i)
            pcm.samples[i] = rounded(m.floats[i]);
    }
    return end({});
}
void Track::piece(unsigned copy, std::uint64_t at, bool loop, std::int16_t* out, std::uint32_t frames) {
    auto& m = *impl;
    const std::size_t channels = pcm.channels;
    if (m.copies.size() <= copy)
        m.copies.resize(copy + 1);
    if (!m.copies[copy])
        m.copies[copy] = m.open();
    const std::uint64_t start = pcm.loopStart, end = loop && pcm.loopEnd ? pcm.loopEnd : pcm.frames;
    std::uint32_t done = 0;
    while (done < frames && m.copies[copy]) {
        auto f = at + done;
        if (f >= end) {
            if (!loop)
                break;
            f = start + (f - start) % (end - start);
        }
        const auto run = std::uint32_t(std::min<std::uint64_t>(frames - done, end - f));
        m.floats.resize(std::size_t(run) * channels);
        m.copies[copy]->read(f, run, m.floats.data());
        for (std::size_t i = 0; i < m.floats.size(); ++i)
            out[done * channels + i] = rounded(m.floats[i]);
        done += run;
    }
    std::fill(out + done * channels, out + frames * channels, std::int16_t(0));
}
void Track::leave(unsigned copy) {
    if (copy < impl->copies.size())
        impl->copies[copy] = nullptr;
}

std::string decode(std::span<const std::byte> file, Pcm& out, std::uint64_t most) {
    Track track({file.begin(), file.end()}, 1e9f, most);
    while (track.step()) {
    }
    out = std::move(track.pcm);
    return track.problem;
}
} // namespace raysynapse::sound
