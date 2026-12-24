#pragma once
// The mixer that runs on the audio thread. The same code mixes on Windows and in the browser, where it is a
// small module of its own. It takes all of its memory when it is made. After that no call allocates, locks,
// waits or reads a file. Games use Mixer in sound.hpp. This header is for the outputs and for tests.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

namespace engine::sound::core {
inline constexpr unsigned RATE = 48000; // Of every mix. Files are converted when they load.
inline constexpr unsigned BLOCK = 128;  // Samples mixed at once, 2.7 ms.
inline constexpr unsigned CHANNELS = 2;

struct Limits {
    std::uint32_t voices = 256; // Sounds that can play at once.
    std::uint32_t sounds = 1024;
    std::uint32_t groups = 32;
    bool operator==(const Limits&) const = default;
};

// Commands are plain words, so that a browser can send a frame's worth as one buffer. Each starts with
// a word that holds the operation and the number of words that follow.
enum class Op : std::uint16_t { beat, reset, attach, drop, start, stop, volume, pitch, hold, group, holdGroup };

struct Beat { // The game is alive. Without one for a second the mix fades out and stands still.
    std::uint32_t patient = 0; // Not zero: keep playing without beats.
};
struct Reset { // Every voice is gone, without an event. Samples stay. The game sends what plays now again.
    std::uint32_t reserved = 0;
};
struct Attach { // Samples are ready. They stay where they are until the Dropped event.
    std::uint32_t sound = 0, version = 0, frames = 0, channels = 0, loopStart = 0, loopEnd = 0;
    std::uint32_t address[2]{}; // Of interleaved 16-bit samples. Low word first.
};
struct Drop {
    std::uint32_t sound = 0, version = 0;
};
struct Start {
    std::uint32_t voice = 0, version = 0, sound = 0, soundVersion = 0, group = 0;
    std::uint32_t loop = 0, held = 0;
    float volume = 1, pitch = 1, pan = 0;
    float fade = 0, delay = 0, from = 0; // Seconds.
};
struct Stop {
    std::uint32_t voice = 0, version = 0;
    float fade = 0;
};
struct Glide { // Volume and pitch of a voice.
    std::uint32_t voice = 0, version = 0;
    float value = 1, seconds = 0;
};
struct Hold {
    std::uint32_t voice = 0, version = 0, on = 0;
};
struct Group {
    std::uint32_t group = 0, parent = 0;
    float volume = 1, seconds = 0;
};
struct HoldGroup {
    std::uint32_t group = 0, on = 0;
};

template <class T>
void put(std::vector<std::uint32_t>& out, Op op, const T& payload) {
    static_assert(std::is_trivially_copyable_v<T> && sizeof(T) % 4 == 0);
    const auto at = out.size();
    out.resize(at + 1 + sizeof(T) / 4);
    out[at] = std::uint32_t(op) << 16 | std::uint32_t(sizeof(T) / 4);
    std::memcpy(out.data() + at + 1, &payload, sizeof(T));
}

// What the audio thread tells the game.
enum class What : std::uint16_t {
    finished, // Played to its end.
    stopped,  // Faded out after stop().
    late,     // Its samples came too long after it was asked for.
    dropped   // Nothing reads these samples any more. voice is the sound.
};
struct Event {
    std::uint32_t voice = 0, version = 0;
    What what = What::finished;
    std::uint16_t reserved = 0;
};
struct Snapshot {
    std::uint32_t clock[2]{}; // Samples mixed since the start. Low word first.
    std::uint32_t playing = 0, heard = 0; // Voices with a sound, and how many of them were mixed.
    float peak = 0;                       // Largest sample since the last snapshot, after the limiter.
    float reduction = 1;                  // Smallest gain of the limiter since the last snapshot.
    std::uint32_t resting = 0;            // The game stopped calling, so the mix stands still.
    std::uint32_t faults = 0;             // Blocks that were not finite and were left out.
};

// One writer and one reader, no lock. Holds N - 1 items.
template <class T, std::uint32_t N>
class Ring {
    static_assert(std::has_single_bit(N));
    std::vector<T> items = std::vector<T>(N);
    std::atomic<std::uint32_t> head{0}; // Next to read.
    [[maybe_unused]] char apart[60]{};  // Each thread writes a cache line of its own.
    std::atomic<std::uint32_t> tail{0}; // Next to write.

  public:
    [[nodiscard]] std::uint32_t room() const {
        return N - 1 - (tail.load(std::memory_order_relaxed) - head.load(std::memory_order_acquire));
    }
    [[nodiscard]] std::uint32_t size() const {
        return tail.load(std::memory_order_acquire) - head.load(std::memory_order_relaxed);
    }
    // All or nothing.
    bool push(std::span<const T> values) {
        if (values.size() > room())
            return false;
        auto at = tail.load(std::memory_order_relaxed);
        for (const auto& value : values)
            items[at++ & (N - 1)] = value;
        tail.store(at, std::memory_order_release);
        return true;
    }
    std::uint32_t pull(std::span<T> out) {
        auto at = head.load(std::memory_order_relaxed);
        const auto count = std::min(std::uint32_t(out.size()), tail.load(std::memory_order_acquire) - at);
        for (std::uint32_t i = 0; i < count; ++i)
            out[i] = items[at++ & (N - 1)];
        head.store(at, std::memory_order_release);
        return count;
    }
};

// Holds every peak at or below the ceiling. It looks 2 ms ahead, turns down before the peak arrives and
// comes back slowly. Below the ceiling it changes nothing, so a quiet mix passes bit for bit.
class Limiter {
  public:
    static constexpr unsigned AHEAD = 96;
    static constexpr float CEILING = .891251f; // -1 dBFS.
    // samples holds CHANNELS runs of BLOCK. Returns the smallest gain it used.
    float process(float* samples);
    void reset();

  private:
    std::array<std::array<float, AHEAD>, CHANNELS> delayed{};
    std::array<float, AHEAD> needed{}; // Gain each delayed sample needs.
    std::array<float, AHEAD> held{};   // Smallest gain needed within the look-ahead, for the average.
    unsigned at = 0;
    float released = 1;
    double sum = AHEAD;
};

class Core {
  public:
    explicit Core(const Limits& limits = {});
    // Whole commands, in order. Values were checked by the game's side. An unknown voice is skipped.
    void take(std::span<const std::uint32_t> words);
    // The next BLOCK samples: CHANNELS runs of BLOCK floats, valid until the next call.
    const float* mix();
    // Copies what happened since the last call and forgets it.
    std::uint32_t events(std::span<Event> out);
    [[nodiscard]] Snapshot snapshot();
    [[nodiscard]] const Limits& limits() const { return limits_; }

  private:
    struct Ramp {
        float value = 1, target = 1;
        std::uint32_t left = 0; // Samples until the target.
        void set(float to, float seconds);
        float step(); // Move one block and return the new value.
    };
    struct Samples {
        const std::int16_t* data = nullptr;
        std::uint32_t version = 0, frames = 0, channels = 0, loopStart = 0, loopEnd = 0;
        std::uint32_t users = 0;
        bool leaving = false;
    };
    struct Voice {
        std::uint32_t version = 0, sound = 0, soundVersion = 0, group = 0;
        std::uint64_t at = 0; // Position in frames, 32.32 fixed point.
        std::uint32_t delay = 0, waited = 0;
        Ramp volume, pitch, fade, gate;
        float pan = 0;
        std::array<float, 4> gains{}; // Left and right of each source channel, at the end of the last block.
        float rate = 1;               // Pitch at the end of the last block.
        bool active = false, loop = false, held = false, leaving = false, fresh = true, looped = false, attached = false;
    };
    struct Bus {
        std::uint32_t parent = 0;
        Ramp volume;
        bool held = false;
    };

    void apply(Op op, const std::uint32_t* words, std::uint32_t count);
    void finish(Voice& voice, std::uint32_t index, What what);
    void drop(std::uint32_t sound);
    void read(Voice& voice, const Samples& samples, unsigned from, unsigned count, float rate);
    bool mixVoice(Voice& voice, std::uint32_t index);
    Voice* find(std::uint32_t index, std::uint32_t version);

    Limits limits_;
    std::vector<Voice> voices;
    std::vector<Samples> sounds;
    std::vector<Bus> buses;
    std::vector<float> beds;    // One stereo block for each group.
    std::vector<float> kernels; // Resampling filters.
    std::vector<Event> pending;
    std::uint32_t pendingCount = 0;
    std::array<std::array<float, BLOCK>, 2> source{}; // The voice being mixed.
    std::array<float, CHANNELS * BLOCK> out{};
    Limiter limiter;
    Ramp breath; // Falls to zero when the game stops calling.
    std::uint64_t clock = 0;
    std::uint32_t silence = 0; // Samples since the last beat.
    bool beaten = false, patient = false;
    Snapshot seen;
};

// Hands out the mix at another rate, for a browser whose speakers do not run at 48 kHz.
class Outlet {
  public:
    explicit Outlet(double rate);
    // Two runs of `frames` samples, left and right.
    void pull(Core& core, float* left, float* right, unsigned frames);

  private:
    static constexpr unsigned WIDTH = 32, STEPS = 256, KEEP = 2 * BLOCK;
    static_assert(WIDTH <= BLOCK);
    bool same;
    double step, at = 0; // Where the next sample is read, in samples of the mix from the start of `kept`.
    unsigned filled = 0, taken = BLOCK;
    const float* block = nullptr;
    std::array<std::array<float, KEEP>, CHANNELS> kept{};
    std::vector<float> kernels;
};
} // namespace engine::sound::core
