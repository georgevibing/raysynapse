#pragma once
// Play sounds in a game. A Mixer reads files from one folder, plays any number of copies of them and mixes
// them for the speakers. The same calls work on Windows and in the browser.
//
//     raysynapse::sound::Mixer sounds(content / "sounds");
//     sounds.play("jump");     // content/sounds/jump.wav, .ogg or .mp3
//     sounds.play("bark", {.at = dog.position}); // From a place in the world.
//     sounds.listen(camera);   // Where the player hears from.
//     sounds.music("calm");    // Loops. Another name fades over to it.
//     sounds.duck(groups::music, groups::speech); // Lowers the music while speech plays.
//     sounds.update(seconds);  // Once a frame.
//
// Use a Mixer from one thread. No call waits for a file or for the speakers. Nothing here throws while the
// game plays: a sound that cannot play is skipped, named once on stderr and kept in problems(). Only the constructor
// throws, std::invalid_argument for a Config that is out of range.
// See docs/sound.md.

#include "../render/camera.hpp"
#include "backend.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace raysynapse::sound {
// A file that can be played. Keep it to save a name lookup, or play by name.
struct Sound {
    std::uint32_t slot = UINT32_MAX, version = 0;
    std::uint64_t owner = 0;
    bool operator==(const Sound&) const = default;
    explicit operator bool() const noexcept { return slot != UINT32_MAX; } // False when there is no such file.
};
// Handle of one playing copy of a sound. It can end at any time. Calls with an ended voice do nothing and return false.
struct Voice {
    std::uint32_t slot = UINT32_MAX, version = 0;
    std::uint64_t owner = 0;
    bool operator==(const Voice&) const = default;
    explicit operator bool() const noexcept { return slot != UINT32_MAX; } // True when playback was started.
};

// Mix bus with a volume of its own. The volume also applies to its child groups.
struct Group {
    std::uint32_t index = 0;
    bool operator==(const Group&) const = default;
};
namespace groups {
inline constexpr Group all{0}, music{1}, effects{2}, speech{3}, menus{4};
} // namespace groups

// Volumes are factors: 1 is as recorded, 0 is silent, .5 is 6 dB quieter. decibels(-6) gives .5.
[[nodiscard]] float decibels(float value);

// Distance attenuation from 1 at `close` to 0 at `reach`, both in metres. A custom function has the same signature.
namespace curves {
[[nodiscard]] float natural(float metres, float close, float reach); // Half as loud at twice the distance.
[[nodiscard]] float linear(float metres, float close, float reach);
[[nodiscard]] float flat(float metres, float close, float reach); // Full volume up to `reach`.
} // namespace curves

// Directional emission of a source. Angles are measured from the axis of the cone, in radians.
struct Cone {
    float inner = std::numbers::pi_v<float>; // Full volume up to here.
    float outer = std::numbers::pi_v<float>; // Beyond it `volume` and `treble` apply in full.
    float volume = .3f;
    float treble = 4000; // Low-pass cutoff, in hertz.
};

// How a sound at a place reaches the listener.
struct Space {
    float close = 1;  // Distance up to which the volume is full, in metres.
    float reach = 50; // Distance from which on it is silent, in metres.
    float (*curve)(float metres, float close, float reach) = curves::natural;
    float size = .5f;  // Radius of the source, in metres. Inside it the direction fades out towards the centre.
    float doppler = 0; // Doppler factor: 1 is physical, 0 is off. Pitch and Doppler together reach 16 times the speed.
    float air = 1;     // Absorption of high frequencies by air: 1 is outdoors, 0 is off.
    Cone cone{};       // Around Play::facing.
    float echo = 1;    // Reverb send level, for rooms(). 0 is none.
    bool walls = true; // Test it for occlusion with walls().
};

// Reverb of a room.
struct Room {
    float seconds = .8f; // Reverberation time: until the reverb is 60 dB quieter.
    float volume = .3f;  // Reverb level of a near sound, relative to its direct sound.
    float treble = 5000; // Hertz at which it decays twice as fast. About 2000 for soft and 8000 for hard surfaces.
    float size = 6;      // Distance between the walls, 2 to 37 metres. Sets the delay of the reflections.
};
// A box in the world with a reverb of its own.
struct Zone {
    glm::vec3 at{0}, half{4}; // Centre and half extents, in metres.
    float turn = 0;           // Around the vertical axis, in radians.
    float blend = 2;          // Width of the fade around the box, in metres.
    Room room{};
};

// Occlusion between a sound and the listener.
struct Barrier {
    float direct = 0; // Of the direct path: 0 is none, 1 is fully blocked.
    float echo = 0;   // Of the reverb: 0 in the same room, 1 in a closed room next door.
    std::optional<glm::vec3> through{}; // Apparent position, for example an open door on the path.
};
using Walls = std::function<Barrier(const glm::vec3& sound, const glm::vec3& listener)>;
struct Muffle {
    float volume = .3f, treble = 700; // Gain and low-pass cutoff, in hertz, of a fully blocked sound.
    float every = .15f;               // Seconds between two queries for the same voice.
    float glide = .1f;                // Time constant of the smoothing, in seconds.
    std::uint32_t most = 8;           // Queries per update(), in addition to one for each voice that starts.
};

// Ducking: lowers one group while another one is heard.
struct Duck {
    float volume = .35f; // Gain while the other group is heard. .35 is -9 dB. 1 removes the rule.
    float attack = .15f, hold = .4f, release = .8f; // Attack, hold and release times, in seconds.
    float above = .003f; // Level from which on the other group counts as heard. .003 is -50 dBFS.
    float from = 0; // Hertz. Only frequencies above it are lowered. 0 lowers all.
};
// Change that a saved mix makes to a group and its child groups.
struct Part {
    Group group;
    float volume = 1;     // Multiplied with the volume of the group.
    float treble = 24000; // Low-pass cutoff, in hertz.
};

// Which voices are kept and mixed when too many play. A higher priority comes first at any volume, then the louder
// voice. Automatic is high for music, speech and menus and normal for other groups.
enum class Priority : std::uint32_t { low, normal, high, vital, automatic };

// How many copies of a sound, or of all sounds in a group, may play at once.
struct Limit {
    // Which voice gives way to a new one: the quietest, which can be the new one, or the oldest. With `none` the new
    // one does not start.
    enum class Stop { quietest, oldest, none };
    std::uint32_t copies = 8;
    Stop stop = Stop::quietest;
    float apart = 0; // Minimum time between two starts, in seconds. A start that comes sooner is skipped.
};

// Position in the music at which a start or a change takes place.
enum class When : std::uint32_t { now, beat, bar, end };

struct Play {
    float volume = 1;
    float pitch = 1; // Speed, from 1/16 to 8. 2 is an octave higher and half as long.
    float pan = 0;   // -1 is left, 1 is right.
    float treble = 24000; // Low-pass cutoff, in hertz.
    bool loop = false;  // Repeat without a gap, between the loop points of the file if it has them.
    float fade = 0;     // Seconds until it is at full volume.
    float delay = 0;    // Seconds to wait.
    float from = 0;     // Seconds into the file. From its end on a loop wraps, and any other sound ends at once.
    bool paused = false; // Start with resume().
    When when = When::now; // Start on a beat of the music. Without music it starts at once.
    Group group = groups::effects;
    Priority priority = Priority::automatic;
    std::optional<glm::vec3> at{}; // Position in the world, in metres. Empty: not spatialized.
    glm::vec3 facing{0, 0, -1};    // Direction of the cone.
    Space space{};
};

// Random variation between the plays of a sound.
struct Vary {
    // Files to choose from. The last choice is not repeated, with four or more files neither of the last two. Empty:
    // the files of the name.
    std::vector<std::string> files{};
    float pitch = .06f; // Largest relative change, up or down. .06 is a semitone.
    float volume = .2f; // Largest relative reduction.
};

// Piecewise linear curve through points {value, result}, in rising order. Constant before the first and after the last.
struct Curve {
    std::vector<glm::vec2> points;
    [[nodiscard]] float at(float value, float otherwise) const; // Returns `otherwise` without points.
};
// Loops driven by one parameter of the game, such as the revs of an engine. They play together, and the curves map the
// parameter to the volume, pitch and low-pass cutoff of each one.
struct Loop {
    std::string file;
    Curve volume{}, pitch{}, treble{}; // Without points: 1, 1 and 24000 hertz.
};
using Driven = std::vector<Loop>;

// A piece of music. Its layers are files of the same length that play together, for example drums, bass and lead.
struct Layer {
    std::string file;
    float volume = 1; // 0 is silent, and costs nothing until layer() turns it up.
};
struct Music {
    std::vector<Layer> layers;
    float tempo = 0;         // Beats a minute. 0: not known, and a change does not wait for a beat.
    std::uint32_t beats = 4; // Beats per bar.
    float first = 0;         // Seconds into the file at which the first beat comes.
    bool loop = true;
};
// Transition from the music that plays to another piece.
struct Change {
    When when = When::bar;
    float fade = 1;     // Crossfade time, in seconds. 0 cuts.
    bool along = false; // Keep the playback position, for two versions of one piece.
};

// Listener of the sounds with a position.
struct Listener {
    glm::vec3 position{0}, forward{0, 0, -1}, up{0, 1, 0};
    // Origin of the distance attenuation, for example the character in a third-person game. Directions stay relative to
    // the camera. Empty: position.
    std::optional<glm::vec3> body{};
    std::uint64_t shot = 0; // Counts camera cuts. A new number moves sounds to their new direction without smoothing.
};

// Binaural rendering of the sounds with a position.
enum class Headphones {
    automatic, // From the output device on Windows. Off in browsers, which do not report the kind of device.
    on,        // Binaural, with head-related transfer functions.
    off        // Panned between the speakers.
};

struct Config {
    float volume = 1; // Of everything. The same as volume(groups::all, ...).
    std::uint32_t voices = 512; // Voices that can play at once, at least 1. Above it the least important one stops.
    std::uint32_t heard = 64;   // Most voices that are mixed at once. The others advance without a sound.
    std::uint64_t memory = 128ull << 20;   // Bytes of samples. A second in stereo takes 192 kB. A file above it is refused.
    std::uint32_t seed = 1; // Random seed of vary().
    float stream = 20; // Seconds. A longer file stays compressed in memory and is read while it plays.
    std::uint32_t streams = 16; // Copies of such files that can be heard at once, at least 1. Each takes 128 kB. In a
                                // browser voices and streams take at most 512 MB, about 4,000 streams.
    // Peak level of the mix, from 0 to 1, held by a limiter. The default is -1 dBFS. 0 turns the limiter off, for an
    // offline mix that is processed further. Speakers then clip a mix above 1.
    float ceiling = .891251f;
    // False: the mix fades out and pauses when update() has not been called for a second, for example while the page is
    // hidden. True: it plays on.
    bool keepPlaying = false;
    Headphones headphones = Headphones::automatic;
    std::shared_ptr<Backend> output{}; // Empty: the speakers. offline() mixes into a buffer.
};

struct Info {
    enum class Stage { loading, ready, failed };
    std::string_view name; // Valid until the next load or unload.
    Stage stage = Stage::loading;
    float seconds = 0;
    std::uint32_t channels = 0, rate = 0; // rate is the file's. Every sound plays at 48 kHz.
    std::string_view format;
    float loudness = -70; // LUFS of the whole file.
    std::uint64_t bytes = 0;
    bool streamed = false;    // It is read while it plays. See Config::streams.
    std::string_view problem; // Why it failed.
};

struct State {
    Status status = Status::starting;
    std::string reason, device;
    float latency = 0;       // Seconds, from the mixer to the ear.
    std::uint32_t gaps = 0;  // Buffer underruns of the output.
    std::uint32_t playing = 0, heard = 0; // Copies that play, and those of them that are mixed now.
    std::uint32_t skipped = 0;  // Calls of play() that a limit turned away, since the start.
    std::uint32_t replaced = 0; // Copies that stopped to make room, since the start.
    std::uint32_t sounds = 0, loading = 0, failed = 0; // Files.
    std::uint64_t bytes = 0; // Of samples in memory.
    float peak = 0;          // Largest sample of the last frame, 1 is full scale.
    float limited = 0;       // Decibels the limiter took off in the last frame, 0 or less.
    float ducked = 0;        // Decibels that duck() takes off now, 0 or less.
    float held = 0;          // Decibels that hold() took off a group in the last frame, 0 or less.
    float loudness = -70;    // LUFS of all that was heard since the start or measure(). Silence does not count.
    float loudnessNow = -70; // LUFS of the last 3 seconds.
    double time = 0;         // Seconds mixed.
    std::string music, musicNext; // First layer of the piece that plays, and of the one that waits for its bar.
    float musicTime = 0, beat = 0; // Seconds into its file, and beats since the first one. Both as heard now.
    std::uint32_t stalls = 0; // Underruns of streamed files. The voice is silent until the data is read.
    bool headphones = false; // Binaural rendering is active.
    float echo = 0;          // Reverberation time at the listener, in seconds. 0: no reverb.
    std::uint32_t muffled = 0; // Copies that are occluded by .1 or more.
    std::uint32_t channels = 2; // Speakers of the mix: 2, 6 for 5.1 or 8 for 7.1.
};

// One copy that plays, for a debug view.
struct Heard {
    Voice voice;
    std::string file, group;
    float level = -120;            // Decibels at which it should be heard, with its file, group, distance and walls.
    std::optional<glm::vec3> at;   // Where it is, if it has a place.
    float distance = 0;            // Metres to the listener.
    bool heard = false;            // It is in the mix now.
    std::string why;               // Why it is not. Empty when it is heard.
};

struct Problem {
    std::string sound;   // The file or name.
    std::string message; // What is wrong and what to do.
    std::uint32_t times = 1;
};

class Mixer {
  public:
    // Lists the files in the folder. They are read when they are first played or loaded.
    explicit Mixer(const std::filesystem::path& folder, Config config = {});
    explicit Mixer(Config config = {}); // Without a folder. Supply every sound with load(name, bytes).
    ~Mixer();
    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    // Read a file ahead of time, so that its first play is not late. "steps/stone" finds steps/stone.wav.
    Sound load(std::string_view file);
    // From memory. A name that is in use gets the new samples, and copies that play go on with the old ones.
    Sound load(std::string_view name, std::vector<std::byte> file);
    bool unload(Sound sound); // Its copies stop.
    // Read files of the folder again that changed since, and find new ones. Voices that play keep the old samples.
    // Checks the date of every file. Returns how many files it reads.
    std::uint32_t reload();
    [[nodiscard]] Info info(Sound sound) const;
    [[nodiscard]] bool ready() const; // Nothing is loading any more.

    Voice play(std::string_view file, const Play& play = {});
    Voice play(Sound sound, const Play& play = {});
    // Random variation between plays. play("step") already chooses between step1.wav, step2.wav and step3.wav.
    // vary("step") also varies pitch and volume, and vary("hit", {.files = {"clang", "thud"}}) defines a name for a set
    // of files.
    bool vary(std::string_view name, const Vary& how = {});
    // Start loops that follow a parameter, then set the parameter every frame. All loops share one voice.
    Voice drive(const Driven& sound, float value, const Play& play = {});
    bool drive(Voice voice, float value, float seconds = .05f);
    bool stop(Voice voice, float fade = .02f);
    void stop(Group group, float fade = .02f);
    bool pause(Voice voice);
    bool resume(Voice voice);
    void pause(Group group); // With its child groups.
    void resume(Group group);
    bool volume(Voice voice, float volume, float seconds = .02f);
    void volume(Group group, float volume, float seconds = .02f);
    bool pitch(Voice voice, float pitch, float seconds = .02f);
    // Low-pass cutoff, in hertz. 24000 turns the filter off.
    bool treble(Voice voice, float hertz, float seconds = .05f);
    void treble(Group group, float hertz, float seconds = .05f);
    // Play a piece of music with a crossfade from the current one. Calling it again with the same piece changes
    // nothing. It starts when all of its files are loaded, in groups::music.
    void music(std::string_view file, const Change& how = {});
    void music(const Music& piece, const Change& how = {});
    void stopMusic(const Change& how = {.when = When::now, .fade = 2});
    // Set the volume of a layer of the music. False: there is no such layer.
    bool layer(std::size_t index, float volume, float seconds = .5f);
    [[nodiscard]] float beat() const; // State::beat, for lights and steps that follow the music. 0 without a tempo.

    // Set the position of a voice in the world. Call it every frame for a source that moves.
    bool move(Voice voice, const glm::vec3& at);
    bool move(Voice voice, const glm::vec3& at, const glm::vec3& facing);
    [[nodiscard]] bool playing(Voice voice) const; // Also while it is paused, delayed or loading.
    [[nodiscard]] float volume(Group group) const;
    // Weights of 15 mouth shapes for the speech at the current playback position, each from 0 to 1, in the order of
    // animation::MOUTH_SHAPES. Pass them to a face every frame: face->mouth(sounds.mouth(voice)). They are derived from
    // the sound alone, in any language. What plays in groups::speech is analysed automatically. For another sound the
    // first call starts the analysis, which takes about a hundredth of its length. The first shape, silence, is 1 while
    // nothing is said.
    [[nodiscard]] std::array<float, 15> mouth(Voice voice);

    // Custom group, for example group("engines"). The same name returns the same group.
    Group group(std::string_view name, Group parent = groups::effects);

    // Lower `group` while `under` is heard: duck(groups::music, groups::speech). Call it once. The same two groups
    // again change the rule. False: it would lower `under` too.
    bool duck(Group group, Group under, const Duck& how = {});
    // Limit the peaks of a group to a level, however many sounds play in it: hold(guns, decibels(-6)). The level
    // applies before the volumes of its parent groups. 1 removes it. False: the level is not above 0 and at most 1.
    bool hold(Group group, float level);
    // Save a mix, then blend it in and out: save("under water", {{groups::effects, .6f, 700}}) and blend("under
    // water"). Several can be active at once. Volumes set with volume() stay.
    bool save(std::string_view mix, std::span<const Part> parts);
    bool save(std::string_view mix, std::initializer_list<Part> parts) { return save(mix, std::span(parts.begin(), parts.size())); }
    bool blend(std::string_view mix, float amount = 1, float seconds = .5f); // 0 takes it out again.
    // Normalize every file of a group to this loudness, in LUFS. Applies to sounds that start after the call. 0 turns
    // it off.
    void level(Group group, float lufs);
    void measure(); // Restart the measurement of State::loudness.

    // Limit the copies of one sound, limit("step", {.copies = 4}), or of a whole group.
    void limit(std::string_view file, const Limit& limit);
    void limit(Sound sound, const Limit& limit);
    void limit(Group group, const Limit& limit);
    void priority(Group group, Priority priority); // For sounds that start after the call.

    // Set the listener. Call it every frame, before update().
    void listen(const Listener& listener);
    void listen(const render::Perspective& camera, std::uint64_t shot = 0, std::optional<glm::vec3> body = {});
    void headphones(Headphones choice); // Change Config::headphones.

    // Reverb at the listener. Zones blend, and where they overlap the last one applies. The list replaces the previous
    // one. Only sounds with a position are sent to the reverb.
    void rooms(std::span<const Zone> zones, const Room& outside = {.volume = 0});
    void rooms(std::initializer_list<Zone> zones, const Room& outside = {.volume = 0}) { rooms(std::span(zones.begin(), zones.size()), outside); }
    // Occlude sounds behind walls. The caller supplies the query, which runs during play() and update(). An empty
    // function turns it off.
    void walls(Walls query, const Muffle& how = {});

    // Open the output device again. Some mobile browsers drop the sound of a page without an event. Voices play on.
    void restart();

    // Call it once a frame, with the seconds since the last call. Sends changes to the mixer and receives ended voices.
    // Device status, reason and latency come from one report at construction and one per update.
    // Read state(), voices(), why() and json() after update to see the same report until the next one.
    void update(float seconds);

    [[nodiscard]] State state() const;
    [[nodiscard]] std::span<const Problem> problems() const; // Every different one, oldest first.
    // For a debug view: every copy that plays, the loudest first, and why some of them are not heard.
    [[nodiscard]] std::vector<Heard> voices() const;
    // One sentence: why this sound is not heard, or how loud it is.
    [[nodiscard]] std::string why(std::string_view file) const;
    [[nodiscard]] std::string json() const; // State, problems and voices, for tools.

  private:
    [[nodiscard]] std::array<float, 15> lips(Voice voice); // mouth() is in speak.cpp, for programs that call it.
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace raysynapse::sound
