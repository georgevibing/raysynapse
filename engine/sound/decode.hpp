#pragma once
// Reads .wav, .ogg (Vorbis) and .mp3 files from memory. Runs beside the game, never on the audio thread:
// in a thread on Windows and in a worker in the browser. Nothing here throws. A broken file gives a reason.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::sound {
// A file that is open for reading. Samples come out as floats, interleaved, one or two channels, at the file's
// own rate. The bytes are borrowed and must outlive the reader.
class Reader {
  public:
    struct Info {
        std::uint32_t rate = 0, channels = 0; // channels after folding surround files down to stereo.
        std::uint64_t frames = 0;
        std::uint64_t loopStart = 0, loopEnd = 0; // From the file. Both zero: the whole file.
        const char* format = "";
    };
    virtual ~Reader() = default;
    virtual std::uint32_t read(float* out, std::uint32_t frames) = 0; // Fewer than asked for only at the end.
    virtual bool seek(std::uint64_t frame) = 0;
    [[nodiscard]] const Info& info() const { return info_; }

    // Null and a sentence when the bytes are not a sound that can be read.
    static std::unique_ptr<Reader> open(std::span<const std::byte> file, std::string& why);

  protected:
    Info info_;
};

// A whole file, ready for the mixer: 48 kHz, 16 bits, interleaved.
struct Pcm {
    std::vector<std::int16_t> samples;
    std::uint32_t frames = 0, channels = 0, loopStart = 0, loopEnd = 0;
    std::uint32_t rate = 0; // Of the file.
    float loudness = -70;   // LUFS, by ITU-R BS.1770-5 with gating. A sound under 0.4 s counts as one block.
    float peak = 0;         // Largest sample, 1 is full scale.
    const char* format = "";
};
// Returns an empty string, or what is wrong with the file. Files longer than `limit` seconds are refused.
std::string decode(std::span<const std::byte> file, Pcm& out, float limit = 600);

namespace codecs { // codecs.cpp holds the two decoders. Null when the bytes are not that format.
std::unique_ptr<Reader> vorbis(std::span<const std::byte> file, std::string& why);
std::unique_ptr<Reader> mp3(std::span<const std::byte> file, std::string& why);
} // namespace codecs
} // namespace engine::sound
