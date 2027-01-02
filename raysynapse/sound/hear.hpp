#pragma once
// Finds the mouth shapes of a file that was read, a part at a time. Runs on the threads of decode.hpp.

#include "core.hpp"
#include "decode.hpp"
#include "mouth.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

namespace raysynapse::sound {
// Filled by speak.cpp, which is linked only into a program that calls Mixer::mouth. Other programs do not carry the
// speech model.
struct Speaking {
    bool wanted = false;
    std::span<const unsigned char> module{}; // For the worker of a browser: web/mouth.cpp.
};
extern Speaking speaking;

// The samples of a file as one channel, a quarter of a second at a time.
class Mono {
    std::vector<std::int16_t> piece;
    std::uint32_t at = 0;

  public:
    static constexpr std::uint32_t PART = core::RATE / 4;

    // False: these are the last samples.
    bool step(Track& track, std::vector<float>& mono) {
        const auto& pcm = track.pcm;
        const auto count = std::min(PART, pcm.frames - at);
        const std::size_t channels = pcm.channels;
        const std::int16_t* from = pcm.samples.data() + std::size_t(at) * channels;
        if (pcm.head) { // A streamed file.
            piece.resize(std::size_t(count) * channels);
            track.piece(Track::SPEECH, at, false, piece.data(), count);
            from = piece.data();
        }
        mono.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            float sum = 0;
            for (std::size_t c = 0; c < channels; ++c)
                sum += float(from[i * channels + c]);
            mono[i] = sum / (32768.f * float(channels));
        }
        at += count;
        if (at < pcm.frames)
            return true;
        if (pcm.head)
            track.leave(Track::SPEECH);
        return false;
    }
};

// Appends the steps that are final after these samples, a byte for each shape.
class Lips {
    MouthReader reader{core::RATE};

  public:
    void read(std::span<const float> mono, bool last, std::vector<std::uint8_t>& shapes) {
        reader.push(mono);
        if (last)
            reader.finish();
        for (Mouth now; reader.next(now);)
            for (const float shape : now.shapes)
                shapes.push_back(std::uint8_t(std::lround(std::clamp(shape, 0.f, 1.f) * 255)));
    }
};

class Hearing {
    Mono mono;
    Lips lips;
    std::vector<float> samples;

  public:
    // Processes the next quarter of a second. False at the end.
    bool step(Track& track, std::vector<std::uint8_t>& shapes) {
        const bool more = mono.step(track, samples);
        lips.read(samples, !more, shapes);
        return more;
    }
};
} // namespace raysynapse::sound
