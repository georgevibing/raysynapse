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
// Speakers of a mix: 2 for stereo, 6 for 5.1 or 8 for 7.1. In this order: front left, front right, centre, low
// effects, back left, back right, side left, side right. Nothing is placed in the low effects.
inline constexpr unsigned SPEAKERS = 8;
inline constexpr unsigned DUCKS = 16, MIXES = 16; // Rules of one group under another, and saved mixes.
inline constexpr unsigned LANES = 8; // Groups that are mixed by themselves first: held ones, and those with a duck of high tones.
// Long files are read while they play. So many at once, each so many pieces ahead of so many frames.
inline constexpr unsigned STREAMS = 16, PIECES = 4, PIECE = 8192;
inline constexpr float WIDE = 14.5507468f;         // Octaves above 1 Hz: 24 kHz, so nothing is cut.
inline constexpr unsigned speakerCount(unsigned channels) { return channels >= 8 ? 8 : channels >= 6 ? 6 : 2; }

struct Limits {
    std::uint32_t voices = 544; // Sounds that can play at once.
    std::uint32_t sounds = 1024;
    std::uint32_t groups = 32;
    bool operator==(const Limits&) const = default;
};

// Commands are plain words, so that a browser can send a frame's worth as one buffer. Each starts with
// a word that holds the operation and the number of words that follow.
enum class Op : std::uint16_t { beat, reset, attach, drop, start, stop, volume, pitch, hold, group, holdGroup, ears, place, treble, tone, level, duck, part, blend, measure, room, pool, change, cap };

struct Beat { // The game is alive. Without one for a second the mix fades out and stands still.
    std::uint32_t patient = 0; // Not zero: keep playing without beats.
};
struct Reset { // Every voice is gone, without an event. Samples stay. The game sends what plays now again.
    std::uint32_t reserved = 0;
};
struct Attach { // Samples are ready. They stay where they are until the Dropped event.
    std::uint32_t sound = 0, version = 0, frames = 0, channels = 0, loopStart = 0, loopEnd = 0;
    std::uint32_t address[2]{}; // Of interleaved 16-bit samples. Low word first.
    float loudness = -70, peak = 0;
    std::uint32_t head = 0; // Not zero: only so many frames are here. The rest is asked for with wants().
};
struct Pool { // Memory for the pieces of long files: POOL samples of 16 bits. Before the first of them is attached.
    std::uint32_t address[2]{};
};
inline constexpr std::size_t POOL = std::size_t(STREAMS) * PIECES * PIECE * 2;
struct Drop {
    std::uint32_t sound = 0, version = 0;
};
struct Start {
    std::uint32_t voice = 0, version = 0, sound = 0, soundVersion = 0, group = 0;
    std::uint32_t loop = 0, held = 0;
    float volume = 1, pitch = 1, pan = 0;
    float fade = 0, delay = 0, from = 0; // Seconds.
    float treble = WIDE; // Octaves above 1 Hz. Higher tones are cut.
    std::uint32_t priority = 1; // 0 to 3. A higher one is mixed first, however quiet it is.
    std::uint32_t tune = 0;     // Not zero: a layer of this piece of music. It waits for its Change.
    std::uint32_t when = 0;     // What another sound waits for in the music: 0 nothing, 1 a beat, 2 a bar, 3 the end.
};
struct Change { // Go from the music that plays to another one, or to none.
    std::uint32_t tune = 0; // 0: none.
    std::uint32_t when = 0; // As in Start.
    float fade = 0;         // Seconds in which the old one goes and the new one comes.
    std::uint32_t along = 0; // Not zero: the new one goes on at the same place.
    float tempo = 0;        // Of the new one: beats a minute, 0 when nobody knows.
    std::uint32_t beats = 4; // In a bar.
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
struct Level { // Sounds that start in this group are turned to this loudness.
    std::uint32_t group = 0;
    float loudness = 0; // LUFS. 0: as recorded.
};
struct Duck { // Turns `group` down while `under` is heard.
    std::uint32_t duck = 0, group = 0, under = 0;
    float volume = 1, above = 0, attack = 0, hold = 0, release = 0; // 1 ends it.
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
struct Room { // The echo of the place where the listener is.
    float seconds = 1, volume = 0; // Until it is 60 dB quieter.
    float treble = 5000;           // Hertz at which it dies twice as fast.
    float size = 6;                // Metres from wall to wall.
    float glide = 0;               // Seconds to get there.
};
struct Measure { // Forget the loudness so far.
    std::uint32_t reserved = 0;
};

struct Ears {
    std::uint32_t headphones = 0; // Not zero: a placed voice reaches both ears as it would in the world.
    std::uint32_t most = 64;      // Voices that are mixed at once. The others go on without a sound.
};
struct Place { // Where a voice comes from, as the listener hears it.
    std::uint32_t voice = 0, version = 0;
    // To the right, up and to the front, for the left and the right channel of the file. The length goes from
    // 1 for one direction to 0 for all around.
    float way[2][3]{};
    float volume = 1, treble = 24000, pitch = 1; // Tones above `treble` hertz are cut.
    float echo = 0;                              // Volume of what goes into the echo of the room.
    float seconds = 0;                           // To glide there.
};

template <class T>
void put(std::vector<std::uint32_t>& out, Op op, const T& payload) {
    static_assert(std::is_trivially_copyable_v<T> && sizeof(T) % 4 == 0);
    const auto at = out.size();
    out.resize(at + 1 + sizeof(T) / 4);
    out[at] = std::uint32_t(op) << 16 | std::uint32_t(sizeof(T) / 4);
    std::memcpy(out.data() + at + 1, &payload, sizeof(T));
}

// The next piece of a long file, for one voice. It belongs into the pool at place() and is reported with have().
// sound.js knows the order of the words.
struct Want {
    std::uint32_t sound = 0, version = 0;
    std::uint32_t frame = 0, loop = 0; // Of what the voice plays on: it goes on growing when the file loops.
    std::uint32_t stream = 0, slot = 0, ticket = 0;
    [[nodiscard]] std::size_t place() const { return (std::size_t(stream) * PIECES + slot) * PIECE * 2; }
};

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
    float loudness = -70, recent = -70;   // LUFS of everything since the start or Op::measure, and of the last 3 s.
    float duck = 1;                       // Smallest gain of a duck now.
    float cap = 1;                        // Smallest gain of a held group since the last snapshot.
    std::uint32_t tune = 0, place = 0;    // The music that plays, and the frame of its file.
    std::uint32_t stalls = 0;             // Times a piece of a long file came too late.
    std::uint32_t crowded = 0;            // Long files that stay silent now because STREAMS others play.
    std::uint32_t mixed[128]{};           // One bit for each voice that was mixed in the last block.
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

// From the gain that each sample needs to the one it gets. It goes down before a peak arrives and comes back slowly.
class Ease {
  public:
    static constexpr unsigned AHEAD = 96;
    Ease() { reset(); }
    [[nodiscard]] bool idle() const; // Everything passes as it is.
    void pass(unsigned samples) { at = (at + samples) % AHEAD, age = 0; } // While it is idle.
    void begin(); // Of a block. Takes back what rounding added up.
    float next(float need); // Takes the need of one sample and returns the gain of the one that came AHEAD - 1 before it.
    void reset();

  private:
    std::array<float, AHEAD> needed{}; // Gain each delayed sample needs.
    std::array<float, AHEAD> held{};   // Smallest gain needed within the look-ahead, for the average.
    unsigned at = 0, age = 0; // age: samples since the lowest of `needed` came.
    float lowest = 1, released = 1;
    double sum = AHEAD;
};

// Holds every peak at or below the ceiling. It looks 2 ms ahead, turns down before the peak arrives and
// comes back slowly. Below the ceiling it changes nothing, so a quiet mix passes bit for bit.
class Limiter {
  public:
    static constexpr unsigned AHEAD = Ease::AHEAD;
    static constexpr float CEILING = .891251f; // -1 dBFS.
    // samples holds `channels` runs of BLOCK. Returns the smallest gain it used.
    float process(float* samples, unsigned channels = 2);
    void reset();

  private:
    std::array<std::array<float, AHEAD>, SPEAKERS> delayed{};
    unsigned at = 0;
    Ease ease;
};

// The same for one group, with a ceiling that can move, and with the peaks between two samples.
class Press {
  public:
    static constexpr unsigned REACH = 4;                       // Samples after a peak that say how high it is.
    static constexpr unsigned LATE = Ease::AHEAD - 1 + REACH; // Samples that everything comes out later.
    using Curves = std::array<std::array<float, 2 * REACH>, 3>; // Between two samples: at a quarter, half and three quarters.
    // samples holds a run of BLOCK for each speaker, and one more after SPEAKERS that only gets the same gain. The
    // ceiling goes from `before` to `after`. Below 0 there is none.
    float process(float* samples, unsigned channels, float before, float after, const Curves& curves);
    [[nodiscard]] bool idle() const { return ease.idle(); }
    void reset();

  private:
    std::array<std::array<float, LATE>, SPEAKERS + 1> past{};
    Ease ease;
};

// Loudness of a mix as ITU-R BS.1770-5 measures it: a filter that hears as a head does, blocks of 0.4 s every
// 0.1 s, a gate at -70 LUFS and one 10 LU below the average.
class Meter {
  public:
    Meter() : blocks(1000) {}
    void add(const float* samples, unsigned channels); // Runs of BLOCK samples, in the order of the speakers.
    void reset();
    float whole = -70, recent = -70; // LUFS since the reset and of the last 3 s.

  private:
    struct Blocks { // Of 0.4 s that are equally loud, to 0.1 LU.
        double energy = 0;
        std::uint32_t count = 0;
    };
    std::array<std::array<double, 4>, SPEAKERS> memory{};
    std::array<double, 30> steps{}; // Of 0.1 s.
    std::vector<Blocks> blocks;
    double sum = 0;
    std::uint32_t filled = 0, at = 0, count = 0;
};

// The echo of a room, for all sounds together. Costs nothing while nothing echoes.
class Echo {
  public:
    static constexpr unsigned LINES = 16, LONGEST = 8192, EARLIEST = 16384;
    Echo();
    void set(const Room& room);
    // Adds the echo of BLOCK samples to runs of BLOCK samples for each speaker. any: there is something in them.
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
    explicit Core(const Limits& limits = {});
    // Whole commands, in order. Values were checked by the game's side. An unknown voice is skipped.
    void take(std::span<const std::uint32_t> words);
    // The next BLOCK samples: channels() runs of BLOCK floats, valid until the next call.
    const float* mix();
    // Speakers from the next block on: 2, 6 or 8. What plays glides there.
    void speakers(unsigned channels) { channels_ = speakerCount(channels); }
    [[nodiscard]] unsigned channels() const { return channels_; }
    // Copies what happened since the last call and forgets it.
    std::uint32_t events(std::span<Event> out);
    [[nodiscard]] Snapshot snapshot();
    // Pieces of long files to read, after each mix(). Say have() when one is in the pool.
    std::uint32_t wants(std::span<Want> out);
    void have(const Want& piece);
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
        std::uint32_t users = 0, head = 0;
        float loudness = -70, peak = 0, weight = 0; // weight: how loud it is as a factor.
        bool leaving = false;
    };
    // How loud a channel of a file is in each speaker. For headphones the 16 are filters, eight for each ear,
    // and the sound reaches the ears late by so many samples.
    struct Aim {
        std::array<float, 16> gain{};
        std::array<float, 2> late{};
    };
    static constexpr unsigned PAST = 48; // Samples a voice remembers, for the way around the head.
    struct Voice {
        std::uint32_t version = 0, sound = 0, soundVersion = 0, group = 0;
        std::uint64_t at = 0; // Position in frames, 32.32 fixed point.
        std::uint32_t delay = 0, waited = 0;
        Ramp volume, pitch, fade, gate, treble{WIDE, WIDE};
        float pan = 0, trim = 1; // trim: to the loudness its group asks for.
        std::array<float, 10> spot{}, spotTo{}; // Of Place: way, volume, treble, pitch and echo.
        std::uint32_t spotLeft = 0;            // Samples until it is there.
        std::array<Aim, 2> aims;               // Of each channel, at the end of the last block.
        // Worked out for the block that comes next.
        unsigned from = 0;             // Samples to wait.
        float next = 0, before = 0;    // Volume of all kinds at its end and at its start.
        float echo = 0, echoBefore = 0;
        float rateNext = 1, octaves = WIDE;
        Ramp real{1, 1};               // Falls to zero when the voice goes on without a sound.
        std::uint32_t priority = 1;
        std::uint32_t tune = 0, when = 0; // when: it waits.
        std::uint32_t stream = STREAMS;
        std::array<std::array<float, PAST>, 2> past{};
        std::array<std::array<float, 2>, 2> cut{}; // What the treble filter of each channel remembers.
        float rate = 1;                            // Pitch at the end of the last block.
        bool active = false, loop = false, held = false, leaving = false, starting = true, looped = false, attached = false;
        bool fresh = true, ready = false, chosen = false; // fresh: it was not mixed in the last block.
        bool here = true; // The samples of this block are.
        bool placed = false, around = false, cutting = false, drained = false; // around: the aims are of headphones.
    };
    struct Bus {
        std::uint32_t parent = 0;
        Ramp volume, treble{WIDE, WIDE};
        float level = 0; // LUFS.
        bool held = false;
        // With everything above it, at the end of this block.
        float total = 1, cut = WIDE;
        float cap = 1;          // Its peaks stay below, 1 is off.
        std::uint32_t lane = 0; // Where its voices are added up.
        bool still = false, watched = false;
        float duck = 1, energy = 0; // energy: what its voices played in the last block.
    };
    struct Ducker {
        Duck rule{.above = 1e9f}; // Nothing is that loud.
        float down = 0; // From 0 to 1.
        std::uint32_t wait = 0;
        float gain = 1; // For this block.
        // A filter for a rule with `from`. Its poles stay and only its zeros move, so nothing ticks when the gain does.
        float bend = 0;  // tan(pi * hertz / RATE)
        float zeros = 1; // Fourth root of the gain at the end of the last block. 1: the filter passes everything as it is.
        std::array<std::array<float, 4>, 12> memory{}; // Two integrators for each of two sections, for three times four runs.
        [[nodiscard]] bool splits() const { return zeros != 1 || (rule.from > 0 && (rule.above < 1e8f || down > 0)); }
    };
    // Sounds that are added up by themselves. The first one is the whole mix. The others are groups that are held or
    // lose their high tones, and go into the one above them afterwards.
    struct Lane {
        std::array<float, (SPEAKERS + 1) * BLOCK> out{};  // A run for each speaker, and what goes into the echo.
        std::vector<std::array<float, 64 + BLOCK>> head; // What each filter of the ears hears, after its past.
        unsigned ringing = 0;                            // Blocks until those filters are silent.
        bool echoing = false;
        std::uint32_t group = 0, awake = 0; // awake: blocks until nothing is left in its filters.
        bool used = false, joined = false;  // joined: something plays in it that was heard before it began.
        Press press;
        Ramp cap{-1, -1};             // The level that was asked for.
        float before = -1, after = -1; // That level with the volumes of the groups above, at the start and end of the block.
        float wet = 0;                // 0 passes everything as it is, 1 holds it.
        bool filled = false;          // `press` knows what was played just now.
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
    void balance(); // Volumes and tones of all groups for this block.
    void conduct(); // Finds the beat in this block, and starts and stops what waits for it.
    [[nodiscard]] const Voice* leader() const; // A voice of the music that plays.
    [[nodiscard]] double placeOf(const Voice& voice) const; // Frame of its file.
    void free(Voice& voice); // Its stream.
    bool supply(Voice& voice, std::uint32_t index, bool wanted); // True: the next blocks of a long file are here.
    void finish(Voice& voice, std::uint32_t index, What what);
    void drop(std::uint32_t sound);
    void read(Voice& voice, const Samples& samples, unsigned from, unsigned count, float rate);
    bool attach(Voice& voice);
    bool prepare(Voice& voice, std::uint32_t index); // False: there is nothing to hear of it in this block.
    void choose(); // Prepares all voices and finds the ones to mix.
    void mixVoice(Voice& voice, std::uint32_t index);
    void skip(Voice& voice, std::uint32_t index); // Goes on without a sound.
    [[nodiscard]] Aim aim(const Voice& voice, unsigned channels, unsigned channel, float level) const;
    void soften(Voice& voice, unsigned channels, float treble);
    void paint(Lane& lane, unsigned channel, const Aim& from, const Aim& to, bool around);
    void listen(Lane& lane); // From the filters to the ears.
    void assign(std::uint32_t group); // The lane of a group, after the one of the group above it.
    void soften(Ducker& rule, Lane& lane, float gain); // Turns its high tones down.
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
    std::array<Stream, STREAMS> streams;
    const std::int16_t* pool = nullptr;
    std::vector<Want> wanted;
    std::uint32_t wantedCount = 0, tickets = 0;
    std::vector<std::int16_t> window; // The part of a long file that the voice needs now.
    Change tune, coming;
    bool turning = false, cues = false; // coming waits, and so do other voices.
    std::array<Ducker, DUCKS> ducks{};
    std::array<Ramp, MIXES> blends;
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
    Meter meter;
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
} // namespace engine::sound::core
