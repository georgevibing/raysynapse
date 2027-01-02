#pragma once
// The mixer that runs on the audio thread, on Windows and in the browser, where it is a separate WebAssembly module.
// All memory is allocated in the constructor. Only Op::grow needs more later, and the game's thread can prepare it. No
// other call allocates, locks, waits or reads a file. Games use Mixer in sound.hpp. This header is for the outputs and
// for tests.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

namespace raysynapse::sound::core {
inline constexpr unsigned RATE = 48000; // Of every mix. Files are converted when they load.
inline constexpr unsigned BLOCK = 128;  // Samples mixed at once, 2.7 ms.
// Speakers of a mix: 2 for stereo, 6 for 5.1 or 8 for 7.1. In this order: front left, front right, centre, low
// effects, back left, back right, side left, side right. Nothing is placed in the low effects.
inline constexpr unsigned SPEAKERS = 8;
inline constexpr unsigned PIECES = 4, PIECE = 8192; // Pieces buffered for each streamed voice, and frames in a piece.
inline constexpr unsigned FASTEST = 16;     // Most frames of a file for each sample of the mix: pitch times Doppler.
inline constexpr std::uint32_t FADING = 32; // Spare voices for the fade-out of replaced ones.
inline constexpr float CEILING = .891251f;  // Of the limiter: -1 dBFS.
inline constexpr float WIDE = 14.5507468f;         // log2(24000): an open low-pass filter, in octaves above 1 Hz.
inline constexpr unsigned speakerCount(unsigned channels) { return channels >= 8 ? 8 : channels >= 6 ? 6 : 2; }

struct Limits {
    std::uint32_t voices = 512;  // Sounds that can play at once. FADING more can fade out.
    std::uint32_t sounds = 1024; // Files.
    std::uint32_t streams = 16;  // Voices that can read a streamed file at once.
    bool operator==(const Limits&) const = default;
};

// Commands are 32-bit words, so that a browser can send those of a frame as one buffer. The first word of each holds
// the operation in its high and the number of words that follow in its low 16 bits.
enum class Op : std::uint16_t { beat, reset, attach, drop, start, stop, volume, pitch, hold, group, holdGroup, ears, place, treble, tone, level, duck, part, blend, measure, room, pool, change, cap, watch, grow, ceiling };

struct Beat { // Heartbeat of the game. A second after the last one the mix fades out and pauses.
    std::uint32_t patient = 0; // Not zero: keep playing without beats.
};
struct Reset { // Removes every voice, without an event. Samples stay. The game sends its active voices again.
    std::uint32_t reserved = 0;
};
struct Attach { // Samples are ready. Their memory must stay valid until the Dropped event.
    std::uint32_t sound = 0, version = 0, frames = 0, channels = 0, loopStart = 0, loopEnd = 0;
    std::uint32_t address[2]{}; // Of interleaved 16-bit samples. Low word first.
    float loudness = -70, peak = 0;
    std::uint32_t head = 0; // Not zero: only so many frames are in memory. The rest is requested with wants().
};
struct Pool { // Memory of the streamed pieces: poolSize() samples. Sent before the first streamed file is attached.
    std::uint32_t address[2]{};
};
inline constexpr std::size_t poolSize(std::uint32_t streams) { return std::size_t(streams) * PIECES * PIECE * 2; }
// Above it the pool in bytes does not fit in the 32-bit size of a WebAssembly module.
inline constexpr std::uint32_t MOST_STREAMS = std::uint32_t(UINT32_MAX / (PIECES * PIECE * 2 * sizeof(std::int16_t)));
struct Drop {
    std::uint32_t sound = 0, version = 0;
};
struct Start {
    std::uint32_t voice = 0, version = 0, sound = 0, soundVersion = 0, group = 0;
    std::uint32_t loop = 0, held = 0;
    float volume = 1, pitch = 1, pan = 0;
    float fade = 0, delay = 0, from = 0; // Seconds.
    float treble = WIDE; // Low-pass cutoff, in octaves above 1 Hz.
    std::uint32_t priority = 1; // 0 to 3. A higher one is mixed first, however quiet it is.
    std::uint32_t tune = 0;     // Not zero: a layer of this piece of music. It waits for its Change.
    std::uint32_t when = 0;     // Start of other sounds in the music: 0 at once, 1 on a beat, 2 on a bar, 3 at the end.
};
struct Change { // Transition from the current music to another piece, or to none.
    std::uint32_t tune = 0; // 0: none.
    std::uint32_t when = 0; // As in Start.
    float fade = 0;         // Crossfade time, in seconds.
    std::uint32_t along = 0; // Not zero: keep the playback position.
    float tempo = 0;        // Of the new one: beats a minute, 0 when unknown.
    std::uint32_t beats = 4; // Beats per bar.
    float first = 0;        // Seconds into the file at which the first beat comes.
};
struct Stop {
    std::uint32_t voice = 0, version = 0;
    float fade = 0;
};
struct Glide { // Volume, pitch or treble of a voice.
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
struct Tone {
    std::uint32_t group = 0;
    float treble = WIDE, seconds = 0;
};
struct Level { // Normalizes sounds that start in this group to this loudness.
    std::uint32_t group = 0;
    float loudness = 0; // LUFS. 0: as recorded.
};
struct Duck { // Turns `group` down while `under` is heard.
    std::uint32_t duck = 0, group = 0, under = 0;
    float volume = 1, above = 0, attack = 0, hold = 0, release = 0; // A volume of 1 removes the rule.
    float from = 0; // Hertz. Not zero: only tones above it go down.
};
struct Cap { // The peaks of this group stay below this level, before the volumes of the groups above it.
    std::uint32_t group = 0;
    float level = 1; // 1 ends it.
};
struct Part { // What a saved mix does to a group.
    std::uint32_t mix = 0, group = 0;
    float volume = 1, treble = WIDE;
};
struct Blend {
    std::uint32_t mix = 0;
    float amount = 0, seconds = 0;
};
struct Room { // Reverb at the listener.
    float seconds = 1, volume = 0; // Reverberation time: until it is 60 dB quieter.
    float treble = 5000;           // Hertz at which the decay rate doubles.
    float size = 6;                // Metres from wall to wall.
    float glide = 0;               // Transition time, in seconds.
};
struct Watch { // Report where this voice is in its file, with Report::watched, until it ends.
    std::uint32_t voice = 0, version = 0;
};
struct Grow { // Tables for more groups, ducking rules, saved mixes and lanes. They never shrink.
    std::uint32_t groups = 32, rules = 16, mixes = 16;
    std::uint32_t lanes = 8; // Groups with a mix bus of their own: held ones, and those with a duck of high frequencies.
    std::uint32_t address[2]{}; // Of Core::Tables of this size, low word first. Zero: the mixer allocates them.
    bool operator==(const Grow&) const = default;
};
struct Ceiling { // Of the limiter. Sent before the first sound: turning the limiter on or off drops its 2 ms of delayed samples.
    float level = CEILING; // 0: no limiter.
};
struct Measure { // Restarts the loudness measurement.
    std::uint32_t reserved = 0;
};

struct Ears {
    std::uint32_t headphones = 0; // Not zero: binaural rendering of voices with a position.
    std::uint32_t most = 64;      // Most voices that are mixed at once. The others only advance.
};
struct Place { // Direction and attenuation of a voice, relative to the listener.
    std::uint32_t voice = 0, version = 0;
    // Direction (right, up, front) of the left and the right channel of the file. Its length is 1 for a single
    // direction and 0 for a diffuse sound.
    float way[2][3]{};
    float volume = 1, treble = 24000, pitch = 1; // Tones above `treble` hertz are cut.
    float echo = 0;                              // Reverb send level.
    float seconds = 0;                           // Smoothing time, in seconds.
};

template <class T>
void put(std::vector<std::uint32_t>& out, Op op, const T& payload) {
    static_assert(std::is_trivially_copyable_v<T> && sizeof(T) % 4 == 0);
    const auto at = out.size();
    out.resize(at + 1 + sizeof(T) / 4);
    out[at] = std::uint32_t(op) << 16 | std::uint32_t(sizeof(T) / 4);
    std::memcpy(out.data() + at + 1, &payload, sizeof(T));
}

// Request for the next piece of a streamed file, for one voice. The caller writes it to the pool at place() and reports
// it with have(). sound.js depends on the order of the words.
struct Want {
    std::uint32_t sound = 0, version = 0;
    // Position counted across loops: it keeps increasing when the file repeats, and after 2^31 frames moves back by whole
    // repetitions.
    std::uint32_t frame = 0, loop = 0;
    std::uint32_t stream = 0, slot = 0, ticket = 0;
    [[nodiscard]] std::size_t place() const { return (std::size_t(stream) * PIECES + slot) * PIECE * 2; }
};

// Events from the audio thread to the game.
enum class What : std::uint16_t {
    finished, // Played to its end.
    stopped,  // Faded out after stop().
    late,     // Its samples arrived too late to start it.
    dropped,  // The samples are not in use any more. voice is the sound.
    grown     // The tables at the address in voice and version were taken over. They hold the old memory and can be freed.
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
    std::uint32_t resting = 0;            // Not zero: the beats stopped, so the mix is paused.
    std::uint32_t faults = 0;             // Blocks that were not finite and were left out.
    float loudness = -70, recent = -70;   // LUFS of everything since the start or Op::measure, and of the last 3 s.
    float duck = 1;                       // Smallest gain of a duck now.
    float cap = 1;                        // Smallest gain of a held group since the last snapshot.
    std::uint32_t tune = 0, place = 0;    // The music that plays, and the frame of its file.
    std::uint32_t stalls = 0;             // Times a piece of a long file came too late.
    std::uint32_t crowded = 0;            // Streamed voices that are silent because all streams are in use.
    std::uint32_t voices = 0, watching = 0; // Length of Report::mixed in bits, and of Report::watched.
};
struct Watched {
    std::uint32_t voice = UINT32_MAX, version = 0, frame = 0; // The frame of its file that is mixed next.
};
// A snapshot with its lists, on the game's side.
struct Report : Snapshot {
    std::vector<std::uint32_t> mixed; // One bit for each voice that was mixed in the last block.
    std::vector<Watched> watched;     // In the order of the voices.

    // Takes the words of Core::report() after the first one. Returns how many belong to it.
    std::size_t read(std::span<const std::uint32_t> words) {
        std::memcpy(static_cast<void*>(static_cast<Snapshot*>(this)), words.data(), sizeof(Snapshot));
        words = words.subspan(sizeof(Snapshot) / 4);
        mixed.assign(words.begin(), words.begin() + (voices + 31) / 32);
        watched.resize(watching);
        if (watching)
            std::memcpy(static_cast<void*>(watched.data()), words.data() + mixed.size(), watching * sizeof(Watched));
        return sizeof(Snapshot) / 4 + mixed.size() + watching * sizeof(Watched) / 4;
    }
};
// Most words of a report with so many Limits::voices.
inline constexpr std::size_t reportWords(std::uint32_t voices) {
    const auto all = std::size_t(voices) + FADING;
    return 1 + sizeof(Snapshot) / 4 + (all + 31) / 32 + all * sizeof(Watched) / 4;
}

// Lock-free ring buffer for one writer and one reader.
template <class T>
class Ring {
    std::vector<T> items;
    std::atomic<std::uint32_t> head{0}; // Next to read.
    [[maybe_unused]] char apart[60]{};  // Against false sharing: each index has a cache line of its own.
    std::atomic<std::uint32_t> tail{0}; // Next to write.

    [[nodiscard]] std::uint32_t last() const { return std::uint32_t(items.size()) - 1; }

  public:
    explicit Ring(std::size_t least) : items(std::bit_ceil(least + 1)) {} // Holds at least so many items.
    [[nodiscard]] std::uint32_t room() const {
        return last() - (tail.load(std::memory_order_relaxed) - head.load(std::memory_order_acquire));
    }
    [[nodiscard]] std::uint32_t size() const {
        return tail.load(std::memory_order_acquire) - head.load(std::memory_order_relaxed);
    }
    // Writes all values or none.
    bool push(std::span<const T> values) {
        if (values.size() > room())
            return false;
        auto at = tail.load(std::memory_order_relaxed);
        for (const auto& value : values)
            items[at++ & last()] = value;
        tail.store(at, std::memory_order_release);
        return true;
    }
    std::uint32_t pull(std::span<T> out) {
        auto at = head.load(std::memory_order_relaxed);
        const auto count = std::min(std::uint32_t(out.size()), tail.load(std::memory_order_acquire) - at);
        for (std::uint32_t i = 0; i < count; ++i)
            out[i] = items[at++ & last()];
        head.store(at, std::memory_order_release);
        return count;
    }
};

// Gain smoothing with look-ahead: turns the gain that each sample needs into the applied one. It falls before a peak
// arrives and recovers slowly.
class Ease {
  public:
    static constexpr unsigned AHEAD = 96;
    Ease() { reset(); }
    [[nodiscard]] bool idle() const; // The gain is 1 throughout.
    void pass(unsigned samples) { at = (at + samples) % AHEAD, age = 0; } // While it is idle.
    void begin(); // Of a block. Recomputes the running sum, which removes accumulated rounding errors.
    float next(float need); // Takes the need of one sample and returns the gain of the one that came AHEAD - 1 before it.
    void reset();

  private:
    std::array<float, AHEAD> needed{}; // Gain each delayed sample needs.
    std::array<float, AHEAD> held{};   // Smallest gain needed within the look-ahead, for the average.
    unsigned at = 0, age = 0; // age: samples since the lowest of `needed` came.
    float lowest = 1, released = 1;
    double sum = AHEAD;
};

// Look-ahead peak limiter: holds every peak at or below the ceiling, with a latency of 2 ms. A mix below the ceiling
// passes bit-exact.
class Limiter {
  public:
    static constexpr unsigned AHEAD = Ease::AHEAD;
    // samples holds `channels` runs of BLOCK. Returns the smallest gain it used.
    float process(float* samples, unsigned channels = 2, float ceiling = CEILING);
    void reset();

  private:
    std::array<std::array<float, AHEAD>, SPEAKERS> delayed{};
    unsigned at = 0;
    Ease ease;
};

// Limiter of one group, with a variable ceiling and detection of inter-sample peaks.
class Press {
  public:
    // Half the length of the interpolation filter for inter-sample peaks.
    static constexpr unsigned REACH = 4;
    static constexpr unsigned LATE = Ease::AHEAD - 1 + REACH; // Latency, in samples.
    // Interpolation filters at a quarter, half and three quarters of a sample.
    using Curves = std::array<std::array<float, 2 * REACH>, 3>;
    // samples holds a run of BLOCK for each speaker, and one more after SPEAKERS that only receives the gain. The
    // ceiling moves from `before` to `after`. A negative ceiling turns the limiter off.
    float process(float* samples, unsigned channels, float before, float after, const Curves& curves);
    [[nodiscard]] bool idle() const { return ease.idle(); }
    void reset();

  private:
    std::array<std::array<float, LATE>, SPEAKERS + 1> past{};
    Ease ease;
};

// Loudness by ITU-R BS.1770-5: K-weighting, blocks of 0.4 s every 0.1 s, a gate at -70 LUFS and one 10 LU below the
// average.
class Meter {
  public:
    Meter() : blocks(1000) {}
    void add(const float* samples, unsigned channels); // Runs of BLOCK samples, in the order of the speakers.
    void reset();
    float whole = -70, recent = -70; // LUFS since the reset and of the last 3 s.

  private:
    struct Blocks { // Histogram bin of 0.4 s blocks, 0.1 LU wide.
        double energy = 0;
        std::uint32_t count = 0;
    };
    std::array<std::array<double, 4>, SPEAKERS> memory{};
    std::array<double, 30> steps{}; // Energy in steps of 0.1 s.
    std::vector<Blocks> blocks;
    double sum = 0;
    std::uint32_t filled = 0, at = 0, count = 0;
};

// Reverb of a room, shared by all sounds. Idle without input.
class Echo {
  public:
    static constexpr unsigned LINES = 16, LONGEST = 8192, EARLIEST = 16384;
    Echo();
    void set(const Room& room);
    // Adds the reverb of BLOCK samples to runs of BLOCK samples for each speaker. any: `in` is not silent.
    void process(const float* in, bool any, float* out, unsigned channels);
    void reset();

  private:
    void tune();
    std::vector<float> lines, first;
    std::array<std::vector<float>, 4> spreaders;
    std::array<unsigned, 4> places{};
    std::array<unsigned, LINES> lengths{}, former{}, wanted{};
    std::array<float, LINES> loss{}, smooth{}, low{};
    Room now, room;
    float level = 0, rumble = 0, walls = 0;
    std::uint32_t left = 0, ringing = 0, fading = 0;
    unsigned at = 0;
    bool changed = true;
};

class Core {
  public:
    struct Tables; // Memory for Op::grow.
    explicit Core(const Limits& limits = {});
    // Whole commands, in order. The game's side has validated the values. An unknown voice is skipped.
    void take(std::span<const std::uint32_t> words);
    // The next BLOCK samples: channels() runs of BLOCK floats. They stay valid until the next call, also while take() runs.
    const float* mix();
    // Speakers from the next block on: 2, 6 or 8. Playing voices glide to the new layout.
    void speakers(unsigned channels) { channels_ = speakerCount(channels); }
    [[nodiscard]] unsigned channels() const { return channels_; }
    // Moves the events since the last call to `out`.
    std::uint32_t events(std::span<Event> out);
    [[nodiscard]] Snapshot snapshot(); // Without the lists.
    // A snapshot and its lists as words, valid until the next call. The first word is their number. See Report::read().
    [[nodiscard]] std::span<const std::uint32_t> report();
    // Pieces of streamed files to read, after each mix(). Call have() when one is in the pool.
    std::uint32_t wants(std::span<Want> out);
    void have(const Want& piece);
    [[nodiscard]] const Limits& limits() const { return limits_; }
    // Bytes that grow with the limits, with the pool of the streamed pieces and the buffer of a report.
    [[nodiscard]] static std::uint64_t memory(const Limits& l) {
        return (std::uint64_t(l.voices) + FADING) * (sizeof(Voice) + sizeof(Rank) + sizeof(Event) + 2 * sizeof(Watched) + 1) +
               std::uint64_t(l.sounds) * (sizeof(Samples) + sizeof(Event)) +
               std::uint64_t(l.streams) * (sizeof(Stream) + PIECES * (2 * sizeof(Want) + PIECE * 2 * sizeof(std::int16_t)));
    }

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
        std::uint32_t users = 0, head = 0;
        float loudness = -70, peak = 0, weight = 0; // weight: how loud it is as a factor.
        bool leaving = false;
    };
    // Gains of a channel of a file for each speaker. In binaural mode the 16 are weights of filters, eight for each
    // ear, and `late` is the delay to each ear in samples.
    struct Aim {
        std::array<float, 16> gain{};
        std::array<float, 2> late{};
    };
    static constexpr std::uint32_t NONE = UINT32_MAX;
    static constexpr unsigned PAST = 48; // Samples of history for each voice, for the delay between the ears.
    struct Voice {
        std::uint32_t version = 0, sound = 0, soundVersion = 0, group = 0;
        std::uint64_t at = 0; // Position in frames, 32.32 fixed point.
        std::uint32_t phase = 0; // Piece k of a streamed file starts at frame k * PIECE - phase. See rewind().
        std::uint32_t delay = 0, waited = 0;
        Ramp volume, pitch, fade, gate, treble{WIDE, WIDE};
        float pan = 0, trim = 1; // trim: gain to the loudness of its group.
        std::array<float, 10> spot{}, spotTo{}; // Of Place: way, volume, treble, pitch and echo.
        std::uint32_t spotLeft = 0;            // Samples until spotTo is reached.
        std::array<Aim, 2> aims;               // Of each channel, at the end of the last block.
        // Computed for the next block.
        unsigned from = 0;             // Samples to wait.
        float next = 0, before = 0;    // Total gain at the end and at the start of the block.
        float echo = 0, echoBefore = 0;
        float rateNext = 1, octaves = WIDE;
        Ramp real{1, 1};               // Falls to zero when the voice is no longer mixed.
        std::uint32_t priority = 1;
        std::uint32_t tune = 0, when = 0; // when: start condition that is pending.
        std::uint32_t stream = NONE;
        std::array<std::array<float, PAST>, 2> past{};
        std::array<std::array<float, 2>, 2> cut{}; // State of the low-pass filter of each channel.
        float rate = 1;                            // Pitch at the end of the last block.
        bool active = false, loop = false, held = false, leaving = false, starting = true, looped = false, attached = false;
        bool fresh = true, ready = false, chosen = false; // fresh: it was not mixed in the last block.
        bool here = true; // The samples for this block are in memory.
        bool watched = false; // Its position is reported.
        bool placed = false, around = false, cutting = false, drained = false; // around: the aims are binaural.
    };
    struct Bus {
        std::uint32_t parent = 0;
        Ramp volume, treble{WIDE, WIDE};
        float level = 0; // LUFS.
        bool held = false;
        // Including its parent groups, at the end of this block.
        float total = 1, cut = WIDE;
        float cap = 1;          // Peak ceiling. 1 is off.
        std::uint32_t lane = 0; // Lane that its voices are mixed into.
        bool still = false, watched = false;
        float duck = 1, energy = 0; // energy: of its voices in the last block.
    };
    struct Ducker {
        Duck rule{.above = 1e9f}; // A threshold that is never reached: no rule.
        float down = 0; // Envelope, from 0 to 1.
        std::uint32_t wait = 0;
        float gain = 1; // For this block.
        // High shelf of a rule with `from`. Its poles are fixed and only its zeros move, so a change of gain does not
        // click.
        float bend = 0;  // tan(pi * hertz / RATE)
        float zeros = 1; // Fourth root of the gain at the end of the last block. 1: the filter passes everything as it is.
        std::array<std::array<float, 4>, 12> memory{}; // Two integrators for each of two sections, for three times four runs.
        [[nodiscard]] bool splits() const { return zeros != 1 || (rule.from > 0 && (rule.above < 1e8f || down > 0)); }
    };
    // A mix bus. The first one is the main mix. The others are groups that are held or whose high frequencies are
    // ducked, and are added to the one above them afterwards.
    struct Lane {
        std::array<float, (SPEAKERS + 1) * BLOCK> out{};  // A run for each speaker, and the reverb send.
        std::vector<std::array<float, 64 + BLOCK>> head; // Input of each binaural filter, after its history.
        unsigned ringing = 0;                            // Blocks until those filters are silent.
        bool echoing = false;
        std::uint32_t group = 0, awake = 0; // awake: blocks until nothing is left in its filters.
        bool used = false, joined = false;  // joined: something plays in it that was heard before it began.
        Press press;
        Ramp cap{-1, -1};             // The level that was asked for.
        float before = -1, after = -1; // That level with the volumes of the groups above, at the start and end of the block.
        float wet = 0;                // Share of the limited signal: 0 is dry.
        bool filled = false;          // `press` holds the last samples of the lane.
    };
    struct Share {
        float volume = 1, treble = WIDE;
    };

    struct Stream {
        std::uint32_t voice = UINT32_MAX;
        bool wanted = false; // Its voice can be heard.
        std::array<std::uint32_t, PIECES> piece{}, ticket{};
        std::array<bool, PIECES> asked{}, here{};
    };

    void apply(Op op, const std::uint32_t* words, std::uint32_t count);
    void grow(Tables& next); // Moves the state into larger tables, which then hold the old memory.
    void balance(); // Volumes and tones of all groups for this block.
    void conduct(); // Finds the beat in this block, and starts and stops what waits for it.
    [[nodiscard]] const Voice* leader() const; // A voice of the music that plays.
    [[nodiscard]] double placeOf(const Voice& voice) const; // Frame of its file.
    void free(Voice& voice); // Its stream.
    void rewind(Voice& voice); // Moves a streamed loop back by whole repetitions.
    bool supply(Voice& voice, std::uint32_t index, bool wanted); // True: the next blocks of a streamed file are in memory.
    void finish(Voice& voice, std::uint32_t index, What what);
    void drop(std::uint32_t sound);
    void read(Voice& voice, const Samples& samples, unsigned from, unsigned count, float rate);
    bool attach(Voice& voice);
    bool prepare(Voice& voice, std::uint32_t index); // False: it is not audible in this block.
    void choose(); // Prepares all voices and finds the ones to mix.
    void mixVoice(Voice& voice, std::uint32_t index);
    void skip(Voice& voice, std::uint32_t index); // Advances it without mixing.
    [[nodiscard]] Aim aim(const Voice& voice, unsigned channels, unsigned channel, float level) const;
    void soften(Voice& voice, unsigned channels, float treble);
    void paint(Lane& lane, unsigned channel, const Aim& from, const Aim& to, bool around);
    void listen(Lane& lane); // Applies the binaural filters.
    void assign(std::uint32_t group); // The lane of a group, after the one of the group above it.
    void soften(Ducker& rule, Lane& lane, float gain); // Lowers its high frequencies.
    void press(Lane& lane);
    void join(Lane& lane); // Adds it to the one above.
    Voice* find(std::uint32_t index, std::uint32_t version);

    Limits limits_;
    std::vector<Voice> voices;
    struct Rank {
        float value = 0;
        std::uint32_t voice = 0;
    };
    std::vector<Rank> ranks; // Voices that can be heard now.
    std::uint32_t ranked = 0, most = 64;
    std::vector<Samples> sounds;
    std::vector<Bus> buses;
    std::vector<Stream> streams;
    const std::int16_t* pool = nullptr;
    std::vector<Want> wanted;
    std::uint32_t wantedCount = 0, tickets = 0;
    std::vector<std::int16_t> window; // The part of a long file that the voice needs now.
    Change tune, coming;
    bool turning = false, cues = false; // turning: `coming` is pending. cues: other voices wait for the music.
    std::vector<Ducker> ducks;
    std::vector<Ramp> blends;
    std::vector<Share> shares; // Of each saved mix, for each group.
    std::vector<float> kernels; // Resampling filters.
    std::vector<Event> pending;
    std::uint32_t pendingCount = 0;
    std::array<std::array<float, PAST + BLOCK>, 2> source{}; // The voice being mixed, after its past.
    std::vector<Lane> lanes;
    Press::Curves curves{};
    Echo echo;
    unsigned channels_ = 2;
    bool headphones = false;
    Aim everywhere;                                       // The mean of all directions, for the left ear.
    Limiter limiter;
    float ceiling = CEILING;
    Meter meter;
    Ramp breath; // Fades to zero when the beats stop.
    std::uint64_t clock = 0;
    std::uint32_t silence = 0; // Samples since the last beat.
    bool beaten = false, patient = false;
    Snapshot seen;
    std::array<float, SPEAKERS * BLOCK> block{}; // The samples that mix() returned. Op::grow moves the lanes.
    std::vector<std::uint32_t> mixed, told; // Of Report, and the words of the last report.
};
// What grows with the number of groups, rules and mixes.
struct Core::Tables {
    explicit Tables(const Grow& size);
    std::vector<Bus> buses;
    std::vector<Ducker> ducks;
    std::vector<Ramp> blends;
    std::vector<Share> shares;
    std::vector<Lane> lanes;
};

// Resamples the mix for an output that does not run at 48 kHz.
class Outlet {
  public:
    explicit Outlet(double rate);
    // A run of `frames` samples for each speaker, one after the other.
    void pull(Core& core, float* out, unsigned frames);

  private:
    static constexpr unsigned WIDTH = 32, STEPS = 256, KEEP = 2 * BLOCK;
    static_assert(WIDTH <= BLOCK);
    bool same;
    double step, at = 0; // Where the next sample is read, in samples of the mix from the start of `kept`.
    unsigned filled = 0, taken = BLOCK;
    const float* block = nullptr;
    std::array<std::array<float, KEEP>, SPEAKERS> kept{};
    std::vector<float> kernels;
};
} // namespace raysynapse::sound::core
