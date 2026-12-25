#pragma once
// Play sounds in a game. A Mixer reads files from one folder, plays any number of copies of them and mixes
// them for the speakers. The same calls work on Windows and in the browser.
//
//     engine::sound::Mixer sounds(content / "sounds");
//     sounds.play("jump");     // content/sounds/jump.wav, .ogg or .mp3
//     sounds.play("bark", {.at = dog.position}); // From a place in the world.
//     sounds.listen(camera);   // Where the player hears from.
//     sounds.music("calm");    // Loops. Another name fades over to it.
//     sounds.duck(groups::music, groups::speech); // Music goes down while somebody speaks.
//     sounds.update(seconds);  // Once a frame.
//
// Use a Mixer from one thread. No call waits for a file or for the speakers. Nothing here throws while the
// game plays: a sound that cannot play is skipped, named once on stderr and kept in problems().
// See docs/sound.md.

#include "../render/camera.hpp"
#include "backend.hpp"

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

namespace engine::sound {
// A file that can be played. Keep it to save a name lookup, or play by name.
struct Sound {
    std::uint32_t slot = UINT32_MAX, version = 0;
    std::uint64_t owner = 0;
    bool operator==(const Sound&) const = default;
    explicit operator bool() const noexcept { return slot != UINT32_MAX; } // False when there is no such file.
};
// One copy that plays. It may end by itself at any time, and then calls with it do nothing and return false.
struct Voice {
    std::uint32_t slot = UINT32_MAX, version = 0;
    std::uint64_t owner = 0;
    bool operator==(const Voice&) const = default;
    explicit operator bool() const noexcept { return slot != UINT32_MAX; } // Something was started.
};

// Sounds that share a volume control. A group turns down everything below it.
struct Group {
    std::uint32_t index = 0;
    bool operator==(const Group&) const = default;
};
namespace groups {
inline constexpr Group all{0}, music{1}, effects{2}, speech{3}, menus{4};
} // namespace groups

// Volumes are factors: 1 is as recorded, 0 is silent, .5 is 6 dB quieter. decibels(-6) gives .5.
[[nodiscard]] float decibels(float value);

// How the volume falls from 1 at `close` to 0 at `reach`, all in metres. Write your own in the same way.
namespace curves {
[[nodiscard]] float natural(float metres, float close, float reach); // Half as loud at twice the distance.
[[nodiscard]] float linear(float metres, float close, float reach);
[[nodiscard]] float flat(float metres, float close, float reach); // Full volume up to `reach`.
} // namespace curves

// A sound that is louder in front of its source, such as a voice or a loudspeaker. Angles from the middle, in radians.
struct Cone {
    float inner = std::numbers::pi_v<float>; // Full volume up to here.
    float outer = std::numbers::pi_v<float>; // From here on it has the two values below.
    float volume = .3f;
    float treble = 4000; // Hertz. Higher tones are cut.
};

// How a sound at a place reaches the listener.
struct Space {
    float close = 1;  // Metres up to which it is as loud as recorded.
    float reach = 50; // Metres from which on it is silent.
    float (*curve)(float metres, float close, float reach) = curves::natural;
    float size = .5f;  // Radius of what sounds, in metres. Within it the sound is all around.
    float doppler = 0; // Pitch of fast things: 1 is as in nature, 0 is off.
    float air = 1;     // Dulls what is far away: 1 is as outdoors, 0 is off.
    Cone cone{};       // Around Play::facing.
    float echo = 1;    // How much of it the rooms() give back. 0 is none.
    bool walls = true; // Ask walls() about it.
};

// The echo of a room.
struct Room {
    float seconds = .8f; // Until the echo is 60 dB quieter.
    float volume = .3f;  // Of the echo of a near sound, next to the sound itself.
    float treble = 5000; // Hertz at which it dies away twice as fast: 2000 for carpets, 8000 for stone.
    float size = 6;      // Metres from wall to wall, 2 to 37. A large room answers later.
};
// A box in the world that has an echo of its own.
struct Zone {
    glm::vec3 at{0}, half{4}; // Its centre, and from there to its sides. Metres.
    float turn = 0;           // Around the vertical axis, in radians.
    float blend = 2;          // Metres around the box over which the echo fades in.
    Room room{};
};

// What is between a sound and the listener.
struct Barrier {
    float direct = 0; // How much of the straight way is blocked: 0 is nothing, 1 is a wall.
    float echo = 0;   // How much of the echo: 0 behind a pillar in the same room, 1 in a closed room next door.
    std::optional<glm::vec3> through{}; // Heard from here, for example from an open door on the way.
};
using Walls = std::function<Barrier(const glm::vec3& sound, const glm::vec3& listener)>;
struct Muffle {
    float volume = .3f, treble = 700; // Of a sound that is fully blocked. Hertz: higher tones are cut.
    float every = .15f;               // Seconds between two questions about the same sound.
    float glide = .1f;                // Seconds to change by about two thirds.
    std::uint32_t most = 8;           // Questions in one frame, besides one for each sound that starts.
};

// How a group is turned down while another one is heard.
struct Duck {
    float volume = .35f; // While the other is heard. .35 is 9 dB quieter. 1 ends the rule.
    float attack = .15f, hold = .4f, release = .8f; // Seconds to go down, to wait in a pause, and to come back.
    float above = .003f; // Level at which the other counts as heard: -50 dB. Far away speech changes nothing.
    float from = 0; // Hertz. Only tones above it go down, so engines keep their growl under a radio: 2500. 0 is all tones.
};
// What a saved mix does to a group and everything below it.
struct Part {
    Group group;
    float volume = 1;     // On top of the volume that the game or the player chose.
    float treble = 24000; // Hertz. Higher tones are cut, as behind a wall or under water.
};

// Who is heard when too much plays at once. A higher one comes first, however quiet it is. Among equals the
// louder one does. Automatic is high for music, speech and menus and normal for the rest.
enum class Priority : std::uint32_t { low, normal, high, vital, automatic };

// How many copies of a sound, or of all sounds in a group, may play at once.
struct Limit {
    // What makes room for a new copy: the quietest, which may be the new one, or the one that began first.
    // With `none` the new one does not start.
    enum class Stop { quietest, oldest, none };
    std::uint32_t copies = 8;
    Stop stop = Stop::quietest;
    float apart = 0; // Seconds between two starts. What comes sooner is skipped. .03 keeps equal shots from adding up.
};

// What something waits for in the music.
enum class When : std::uint32_t { now, beat, bar, end };

struct Play {
    float volume = 1;
    float pitch = 1; // Speed, from 1/16 to 8. 2 is an octave higher and half as long.
    float pan = 0;   // -1 is left, 1 is right.
    float treble = 24000; // Hertz. Higher tones are cut, as behind a door.
    bool loop = false;  // Again and again, without a gap, between the loop points of the file if it has them.
    float fade = 0;     // Seconds until it is at full volume.
    float delay = 0;    // Seconds to wait.
    float from = 0;     // Seconds into the file.
    bool paused = false; // Start with resume().
    When when = When::now; // Start on a beat of the music. Without music it starts at once.
    Group group = groups::effects;
    Priority priority = Priority::automatic;
    std::optional<glm::vec3> at{}; // Place in the world, in metres. Empty: right at the player, as music and menus.
    glm::vec3 facing{0, 0, -1};    // Where the cone points to.
    Space space{};
};

// How a sound differs each time, so that repeats do not sound like a machine.
struct Vary {
    std::vector<std::string> files{}; // One of them plays, never the last one, and of four or more none of the last two. Empty: those the name stands for.
    float pitch = .06f; // Higher or lower by at most this share. .06 is a semitone.
    float volume = .2f; // Quieter by at most this share.
};

// A line through points {value, result}, in rising order. Before the first and after the last it is level.
struct Curve {
    std::vector<glm::vec2> points;
    [[nodiscard]] float at(float value, float otherwise) const; // otherwise: without points.
};
// A sound that follows a value of the game, such as the revs of an engine. All of its loops play together, and the
// value says how each one sounds.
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
    std::uint32_t beats = 4; // In a bar.
    float first = 0;         // Seconds into the file at which the first beat comes.
    bool loop = true;
};
// How the music that plays gives way to another piece.
struct Change {
    When when = When::bar;
    float fade = 1;     // Seconds in which one goes and the other comes. 0 cuts on the beat.
    bool along = false; // The new piece goes on at the same place, for two versions of one tune.
};

// Who hears the sounds that have a place.
struct Listener {
    glm::vec3 position{0}, forward{0, 0, -1}, up{0, 1, 0};
    // Where distances are measured from, for example the character of a game seen from behind. Directions stay
    // those of the camera. Empty: position.
    std::optional<glm::vec3> body{};
    std::uint64_t shot = 0; // A new number means a jump. Sounds do not glide there.
};

// How sounds with a place reach the ears.
enum class Headphones {
    automatic, // As the system says. Windows tells headphones from speakers. Browsers do not, so there it is off.
    on,        // Each ear hears what it would hear in the world: in front, behind, above.
    off        // Shared between the speakers.
};

struct Config {
    float volume = 1; // Of everything. The same as volume(groups::all, ...).
    std::uint32_t voices = 512; // Copies that can play at once. The least important one makes room for one more.
    std::uint32_t heard = 64;   // The most that are mixed at once. The rest go on in silence and come back in time.
    std::uint64_t memory = 128ull << 20;   // Bytes of samples. A second in stereo takes 192 kB.
    std::uint32_t seed = 1; // Of what vary() chooses. The same seed gives the same choices.
    float stream = 20; // Seconds. A longer file stays compressed in memory and is read while it plays.
    // The mix fades out and waits when update() has not been called for a second: the page is hidden, the
    // window is minimized or a debugger stopped the game. True plays on, for example in a music player.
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
    bool streamed = false;    // It is read while it plays. 16 copies of such files can be heard at once.
    std::string_view problem; // Why it failed.
};

struct State {
    Status status = Status::starting;
    std::string reason, device;
    float latency = 0;       // Seconds, from the mixer to the ear.
    std::uint32_t gaps = 0;  // Times the speakers ran out of sound.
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
    std::uint32_t stalls = 0; // Times a long file was not read in time and was silent for a moment.
    bool headphones = false; // Sounds with a place are made for headphones now.
    float echo = 0;          // Seconds of the echo where the listener is. 0: there is none.
    std::uint32_t muffled = 0; // Copies that something blocks by a tenth or more.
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
    // Read files of the folder again that were saved since, and find new ones. Copies that play go on with the old
    // samples. Reads the date of every file, so call it when something was saved. Returns how many files it reads.
    std::uint32_t reload();
    [[nodiscard]] Info info(Sound sound) const;
    [[nodiscard]] bool ready() const; // Nothing is loading any more.

    Voice play(std::string_view file, const Play& play = {});
    Voice play(Sound sound, const Play& play = {});
    // Sounds that are never quite the same. step1.wav, step2.wav and step3.wav need no more than play("step").
    // vary("step") changes pitch and volume a little too, and vary("hit", {.files = {"clang", "thud"}}) makes a new name.
    bool vary(std::string_view name, const Vary& how = {});
    // Start a sound that follows a value, then tell it the value every frame. The voice moves, fades and stops as one.
    Voice drive(const Driven& sound, float value, const Play& play = {});
    bool drive(Voice voice, float value, float seconds = .05f);
    bool stop(Voice voice, float fade = .02f);
    void stop(Group group, float fade = .02f);
    bool pause(Voice voice);
    bool resume(Voice voice);
    void pause(Group group); // With everything below it.
    void resume(Group group);
    bool volume(Voice voice, float volume, float seconds = .02f);
    void volume(Group group, float volume, float seconds = .02f);
    bool pitch(Voice voice, float pitch, float seconds = .02f);
    // Cut tones above so many hertz: 800 is behind a wall, 24000 is nothing.
    bool treble(Voice voice, float hertz, float seconds = .05f);
    void treble(Group group, float hertz, float seconds = .05f);
    // Play this music, and fade over from what plays now. Call it as often as you like: the same piece goes on.
    // It starts when all of its files are loaded. It plays in groups::music.
    void music(std::string_view file, const Change& how = {});
    void music(const Music& piece, const Change& how = {});
    void stopMusic(const Change& how = {.when = When::now, .fade = 2});
    // Turn a layer of the music up or down, for example with the danger the player is in. False: there is no such layer.
    bool layer(std::size_t index, float volume, float seconds = .5f);
    [[nodiscard]] float beat() const; // State::beat, for lights and steps that follow the music. 0 without a tempo.

    // Give a voice a place, or a new one. Call it every frame for something that moves.
    bool move(Voice voice, const glm::vec3& at);
    bool move(Voice voice, const glm::vec3& at, const glm::vec3& facing);
    [[nodiscard]] bool playing(Voice voice) const; // Also while it is paused, delayed or loading.
    [[nodiscard]] float volume(Group group) const;

    // A group of your own, for example group("engines"). The same name gives the same group.
    Group group(std::string_view name, Group parent = groups::effects);

    // Turn `group` down while `under` is heard: duck(groups::music, groups::speech). Call it once. The same two
    // groups again change the rule. False: it would turn `under` down too, or there are too many rules.
    bool duck(Group group, Group under, const Duck& how = {});
    // Keep the peaks of a group below a level, however much plays in it: hold(guns, decibels(-6)). A crowd of its sounds
    // then no longer presses music and speech down. The level counts before the volumes of the groups above it. 1 ends
    // it. False: there is no such level, or too many groups are held.
    bool hold(Group group, float level);
    // Save a mix, then blend it in and out: save("under water", {{groups::effects, .6f, 700}}) and
    // blend("under water"). Several can be in use at once. The volumes the player chose stay.
    bool save(std::string_view mix, std::span<const Part> parts);
    bool save(std::string_view mix, std::initializer_list<Part> parts) { return save(mix, std::span(parts.begin(), parts.size())); }
    bool blend(std::string_view mix, float amount = 1, float seconds = .5f); // 0 takes it out again.
    // Play every file of a group as if it was recorded at this loudness, in LUFS. Files from different
    // sources then fit together. It counts for sounds that start from now on. 0 ends it.
    void level(Group group, float lufs);
    void measure(); // Start State::loudness again.

    // Limit the copies of one sound, limit("step", {.copies = 4}), or of a whole group.
    void limit(std::string_view file, const Limit& limit);
    void limit(Sound sound, const Limit& limit);
    void limit(Group group, const Limit& limit);
    void priority(Group group, Priority priority); // Of what starts in it from now on.

    // Where the player hears from. Call it every frame, before update().
    void listen(const Listener& listener);
    void listen(const render::Perspective& camera, std::uint64_t shot = 0, std::optional<glm::vec3> body = {});
    void headphones(Headphones choice); // For the settings of the game.

    // The echo where the listener is. Zones blend, and where they overlap the last one counts. The list replaces
    // the one before. Only sounds with a place echo.
    void rooms(std::span<const Zone> zones, const Room& outside = {.volume = 0});
    void rooms(std::initializer_list<Zone> zones, const Room& outside = {.volume = 0}) { rooms(std::span(zones.begin(), zones.size()), outside); }
    // Muffle what is behind walls. The game knows its level, so it answers the question what stands between.
    // It is asked during play() and update(). An empty function ends it.
    void walls(Walls query, const Muffle& how = {});

    // Open the speakers again. For a button in the settings: some phones lose the sound of a page without
    // telling it. What plays goes on.
    void restart();

    // Once a frame, with the seconds since the last. Sends what changed and hears what ended.
    void update(float seconds);

    [[nodiscard]] State state() const;
    [[nodiscard]] std::span<const Problem> problems() const; // Every different one, oldest first.
    // For a debug view: every copy that plays, the loudest first, and why some of them are not heard.
    [[nodiscard]] std::vector<Heard> voices() const;
    // One sentence: why this sound is not heard, or how loud it is.
    [[nodiscard]] std::string why(std::string_view file) const;
    [[nodiscard]] std::string json() const; // All of this for tools and agents.

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace engine::sound
