#include "decode.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace engine::sound {
namespace {
constexpr std::uint32_t RATE = 48000;

template <class T>
T little(const std::byte* at) {
    T value;
    std::memcpy(&value, at, sizeof(T)); // Every platform here is little endian, as WAV is.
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
                if (kind == 0xFFFE && body.size() >= 26) // The real kind follows in the extension.
                    kind = little<std::uint16_t>(body.data() + 24);
                out->real = kind == 3;
                if ((kind != 1 && kind != 3) || (out->real ? out->width != 4 && out->width != 8 : out->width < 1 || out->width > 4)) {
                    why = "The WAV file is compressed (format " + std::to_string(kind) + "). Export it as PCM with 16 or 24 bits";
                    return nullptr;
                }
                format = true;
            } else if (is("data")) {
                out->data = body; // A recorder that was stopped hard writes a wrong size. Take what is there.
                found = true;
            } else if (is("smpl") && body.size() >= 60 && little<std::uint32_t>(body.data() + 28)) {
                out->info_.loopStart = little<std::uint32_t>(body.data() + 44);
                out->info_.loopEnd = std::uint64_t(little<std::uint32_t>(body.data() + 48)) + 1; // The file names the last sample.
            }
            if (size >= left)
                break;
            p += 8 + size + (size & 1);
        }
        if (!format || !found || !out->source || !rate) {
            why = "The WAV file has no sound in it";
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
            // Left, right, centre, bass, then pairs behind and beside. The bass channel is left out.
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

// Convert to 48 kHz. The file is treated as a circle and its new length is a whole number of samples, so a
// file that loops without a gap before still does.
std::vector<float> convert(const std::vector<float>& in, std::uint32_t channels, std::uint64_t frames, std::uint32_t rate,
                           std::uint64_t& made) {
    made = std::max<std::uint64_t>(1, (frames * RATE + rate / 2) / rate);
    const double step = double(frames) / double(made);
    constexpr int phases = 1024;
    const double cut = std::min(1., 1 / step) * .96;
    const int half = int(std::ceil(24 / std::min(1., 1 / step)));
    const int taps = 2 * half;
    std::vector<float> kernel(std::size_t(phases + 1) * std::size_t(taps));
    const double beta = 9, scale = bessel(beta);
    for (int p = 0; p <= phases; ++p) {
        double total = 0;
        auto* k = kernel.data() + std::size_t(p) * std::size_t(taps);
        for (int t = 0; t < taps; ++t) {
            const double d = t - (half - 1) - double(p) / phases, edge = d / half, x = 3.141592653589793 * d * cut;
            const double v = std::abs(edge) >= 1 ? 0 : (std::abs(x) < 1e-9 ? 1 : std::sin(x) / x) * bessel(beta * std::sqrt(1 - edge * edge)) / scale;
            k[t] = float(v), total += v;
        }
        for (int t = 0; t < taps; ++t)
            k[t] = float(k[t] / total);
    }
    const auto count = std::int64_t(frames);
    std::vector<float> out(std::size_t(made) * channels);
    for (std::uint64_t i = 0; i < made; ++i) {
        const double at = double(i) * step;
        const auto whole = std::int64_t(at);
        const double phase = (at - double(whole)) * phases;
        const int p = std::min(int(phase), phases - 1);
        const auto blend = float(phase - p);
        const auto* k = kernel.data() + std::size_t(p) * std::size_t(taps);
        const auto first = whole - (half - 1);
        for (std::uint32_t c = 0; c < channels; ++c) {
            std::array<float, 4> total{};
            const auto add = [&](int t, std::int64_t frame) {
                total[std::size_t(t & 3)] += in[std::size_t(frame) * channels + c] * (k[t] + (k[t + taps] - k[t]) * blend);
            };
            if (first >= 0 && first + taps <= count)
                for (int t = 0; t < taps; ++t)
                    add(t, first + t);
            else
                for (int t = 0; t < taps; ++t)
                    add(t, ((first + t) % count + count) % count);
            out[std::size_t(i) * channels + c] = total[0] + total[1] + total[2] + total[3];
        }
    }
    return out;
}

// Integrated loudness by ITU-R BS.1770-5, at 48 kHz: a filter that hears as a head does, blocks of 0.4 s every
// 0.1 s, then a gate at -70 LUFS and one 10 LU below the average.
float measure(const std::vector<float>& in, std::uint32_t channels, std::uint64_t frames) {
    constexpr std::uint64_t hop = RATE / 10;
    std::vector<double> steps(std::size_t((frames + hop - 1) / hop));
    for (std::uint32_t c = 0; c < channels; ++c) {
        double a1 = 0, a2 = 0, b1 = 0, b2 = 0;
        for (std::uint64_t i = 0; i < frames; ++i) {
            const double x = double(in[std::size_t(i) * channels + c]);
            const double shelf = 1.53512485958697 * x + a1;
            a1 = -2.69169618940638 * x + 1.69065929318241 * shelf + a2;
            a2 = 1.19839281085285 * x - .73248077421585 * shelf;
            const double y = shelf + b1;
            b1 = -2 * shelf + 1.99004745483398 * y + b2;
            b2 = shelf - .99007225036621 * y;
            steps[std::size_t(i / hop)] += y * y;
        }
    }
    // A mono file plays from two speakers at 0.707 each, which is as loud as one channel at full level.
    std::vector<double> blocks;
    if (steps.size() < 4) {
        double sum = 0;
        for (const double s : steps)
            sum += s;
        blocks.push_back(sum / double(std::max<std::uint64_t>(frames, 1)));
    } else
        for (std::size_t i = 0; i + 4 <= steps.size(); ++i) {
            const auto length = std::min<std::uint64_t>(4 * hop, frames - i * hop);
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
        why = i.frames ? "The file has " + std::to_string(i.rate) + " samples a second. Use 44100 or 48000" : "The file holds no sound";
        return nullptr;
    }
    if (i.loopEnd > i.frames || i.loopStart >= i.loopEnd)
        i.loopStart = i.loopEnd = 0;
    return out;
}

std::string decode(std::span<const std::byte> file, Pcm& out, float limit) {
    std::string why;
    const auto reader = Reader::open(file, why);
    if (!reader)
        return why;
    const auto& info = reader->info();
    if (double(info.frames) > double(limit) * info.rate)
        return "The file is " + std::to_string(info.frames / info.rate) + " seconds long, over the limit of " + std::to_string(int(limit));
    std::vector<float> samples(std::size_t(info.frames) * info.channels);
    std::uint64_t frames = 0;
    while (frames < info.frames) {
        const auto got = reader->read(samples.data() + std::size_t(frames) * info.channels, std::uint32_t(std::min<std::uint64_t>(info.frames - frames, 1u << 20)));
        if (!got)
            break;
        frames += got;
    }
    if (!frames)
        return "The file is damaged. Nothing in it can be read";
    samples.resize(std::size_t(frames) * info.channels);
    out = {};
    out.rate = info.rate, out.channels = info.channels, out.format = info.format;
    std::uint64_t made = frames;
    if (info.rate != RATE)
        samples = convert(samples, info.channels, frames, info.rate, made);
    if (made > UINT32_MAX / 4)
        return "The file is too long to keep in memory";
    out.frames = std::uint32_t(made);
    if (info.loopEnd) {
        const auto moved = [&](std::uint64_t f) { return std::uint32_t(std::min(f, frames) * made / frames); };
        out.loopStart = moved(info.loopStart), out.loopEnd = moved(info.loopEnd);
    }
    out.samples.resize(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const float x = std::isfinite(samples[i]) ? samples[i] : 0;
        out.peak = std::max(out.peak, std::abs(x));
        out.samples[i] = std::int16_t(std::lrintf(std::clamp(x * 32768.f, -32768.f, 32767.f)));
    }
    out.loudness = measure(samples, info.channels, made);
    return {};
}
} // namespace engine::sound
