#pragma once
// Reads .wav, .ogg (Vorbis) and .mp3 files from memory. Never runs on the audio thread: on Windows it has a thread of
// its own and in the browser a worker. Nothing here throws. An invalid file returns a reason.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace raysynapse::sound {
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

    // Null and a message when the bytes are not a readable sound.
    static std::unique_ptr<Reader> open(std::span<const std::byte> file, std::string& why);

  protected:
    Info info_;
};

// A file that is ready for the mixer: 48 kHz, 16 bits, interleaved.
struct Pcm {
    std::vector<std::int16_t> samples; // All of them, or the first `head` frames of a streamed file.
    std::uint32_t frames = 0, channels = 0, loopStart = 0, loopEnd = 0;
    std::uint32_t head = 0; // 0: the whole file is in memory. Track::piece() reads the rest of a streamed one.
    std::uint32_t rate = 0; // Of the file.
    float loudness = -70;   // LUFS, by ITU-R BS.1770-5 with gating. A sound under 0.4 s counts as one block.
    float peak = 0;         // Largest sample, 1 is full scale.
    const char* format = "";
};

// Decodes a file for the mixer. step() does a small part of the work, so that one thread can load files and feed
// streams at the same time. A file longer than `whole` seconds stays compressed. It is read once to measure its
// loudness, and then again in pieces while it plays.
class Track {
  public:
    // Read positions for piece() and leave(): one for the search for mouth shapes, and one for each stream from STREAM on.
    static constexpr unsigned SPEECH = 0, STREAM = 1;
    // A file whose samples need more than `most` bytes in memory is refused before it is decoded.
    explicit Track(std::vector<std::byte> file, float whole = 1e9f, std::uint64_t most = UINT64_MAX);
    ~Track();
    bool step(); // False when it is finished. Then problem is empty, or holds the error.
    std::string problem;
    Pcm pcm;
    [[nodiscard]] std::uint64_t bytes() const; // In memory.

    // The next `frames` frames for read position `copy`, from frame `at` counted across loops. A looping voice
    // continues at the loop start, and any other is silent after the end.
    void piece(unsigned copy, std::uint64_t at, bool loop, std::int16_t* out, std::uint32_t frames);
    void leave(unsigned copy);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
// Decodes the whole file at once. Returns an empty string or the error.
std::string decode(std::span<const std::byte> file, Pcm& out, std::uint64_t most = UINT64_MAX);

namespace codecs { // codecs.cpp holds the two decoders. Null when the bytes are not that format.
std::unique_ptr<Reader> vorbis(std::span<const std::byte> file, std::string& why);
std::unique_ptr<Reader> mp3(std::span<const std::byte> file, std::string& why);
} // namespace codecs
} // namespace raysynapse::sound
