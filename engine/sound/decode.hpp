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

// A file that is ready for the mixer: 48 kHz, 16 bits, interleaved.
struct Pcm {
    std::vector<std::int16_t> samples; // All of them, or the first `head` frames of a long file.
    std::uint32_t frames = 0, channels = 0, loopStart = 0, loopEnd = 0;
    std::uint32_t head = 0; // 0: the whole file is here. The rest of a long one comes from Track::piece().
    std::uint32_t rate = 0; // Of the file.
    float loudness = -70;   // LUFS, by ITU-R BS.1770-5 with gating. A sound under 0.4 s counts as one block.
    float peak = 0;         // Largest sample, 1 is full scale.
    const char* format = "";
};

// A file on its way to the mixer. step() does a small part of the work, so that one thread can load a level and
// keep music going at the same time. A file longer than `whole` seconds stays compressed. It is read once from
// start to end, to know how loud it is, and then again in pieces while it plays.
class Track {
  public:
    // Files longer than `limit` seconds are refused if they would have to be kept whole.
    explicit Track(std::vector<std::byte> file, float whole = 1e9f, float limit = 600);
    ~Track();
    bool step(); // False when nothing is left to do. Then problem is empty, or says what is wrong with the file.
    std::string problem;
    Pcm pcm;
    [[nodiscard]] std::uint64_t bytes() const; // In memory.

    // The next `frames` frames for a copy that plays, from `at` of what it plays on. A copy that loops goes on at
    // the loop's start, and one that does not is silent after the end. Each copy has a place in the file.
    void piece(unsigned copy, std::uint64_t at, bool loop, std::int16_t* out, std::uint32_t frames);
    void leave(unsigned copy);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
// The whole file at once. Returns an empty string, or what is wrong with it.
std::string decode(std::span<const std::byte> file, Pcm& out, float limit = 600);

namespace codecs { // codecs.cpp holds the two decoders. Null when the bytes are not that format.
std::unique_ptr<Reader> vorbis(std::span<const std::byte> file, std::string& why);
std::unique_ptr<Reader> mp3(std::span<const std::byte> file, std::string& why);
} // namespace codecs
} // namespace engine::sound
