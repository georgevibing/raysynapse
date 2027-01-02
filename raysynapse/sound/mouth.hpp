#pragma once
// Estimates mouth shapes from the sound of a voice, 50 times a second. It classifies speech sounds and not words, so it
// is not tied to a language. Runs on the thread or worker that decodes files, see decode.hpp. Only the constructor
// allocates memory. The other functions do not throw.

#include <array>
#include <cstddef>
#include <memory>
#include <span>

namespace raysynapse::sound {
// Weights of the 15 standard lip-sync visemes, each 0 to 1, with a sum of 1. The comment below gives their order.
struct Mouth { // sil PP FF TH DD kk CH SS nn RR aa E ih oh ou
    static constexpr unsigned SHAPES = 15;
    static constexpr float STEP = .02f; // Seconds between two results.
    std::array<float, SHAPES> shapes{1};
};

// Streaming reader: push() takes samples in pieces of any size, next() returns the shapes. Neither the size of the
// pieces nor the volume affects the result.
class MouthReader {
  public:
    explicit MouthReader(unsigned rate); // Sample rate of the mono input in Hz, clamped to 8000 to 192000.
    ~MouthReader();
    MouthReader(MouthReader&&) noexcept;
    MouthReader& operator=(MouthReader&&) noexcept;

    // Reads samples from the front and returns how many it took. It stops early when results for 5 seconds wait for
    // next(): read those, then push the rest. After finish() it takes none.
    std::size_t push(std::span<const float> samples);
    bool next(Mouth& out); // Takes the oldest result, or returns false. The first is for time 0, the next for STEP.
    void finish();         // Ends the input. next() then returns the remaining results up to the last sample.
    [[nodiscard]] float behind() const; // Look-ahead in seconds: the sound needed after a moment for its result.

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace raysynapse::sound
