#pragma once
// Play sounds in a game. A Mixer reads files from one folder, plays any number of copies of them and mixes
// them for the speakers. The same calls work on Windows and in the browser.
//
//     engine::sound::Mixer sounds(content / "sounds");
//     sounds.play("jump");     // content/sounds/jump.wav, .ogg or .mp3
//     sounds.play("bark", {.at = dog.position}); // From a place in the world.
//     sounds.listen(camera);   // Where the player hears from.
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
};

// How a group is turned down while another one is heard.
struct Duck {
    float volume = .35f; // While the other is heard. .35 is 9 dB quieter. 1 ends the rule.
    float attack = .15f, hold = .4f, release = .8f; // Seconds to go down, to wait in a pause, and to come back.
    float above = .003f; // Level at which the other counts as heard: -50 dB. Far away speech changes nothing.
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
    Group group = groups::effects;
    Priority priority = Priority::automatic;
    std::optional<glm::vec3> at{}; // Place in the world, in metres. Empty: right at the player, as music and menus.
    glm::vec3 facing{0, 0, -1};    // Where the cone points to.
    Space space{};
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
    float loudness = -70;    // LUFS of all that was heard since the start or measure(). Silence does not count.
    float loudnessNow = -70; // LUFS of the last 3 seconds.
    double time = 0;         // Seconds mixed.
    bool headphones = false; // Sounds with a place are made for headphones now.
    std::uint32_t channels = 2; // Speakers of the mix: 2, 6 for 5.1 or 8 for 7.1.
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
    [[nodiscard]] Info info(Sound sound) const;
    [[nodiscard]] bool ready() const; // Nothing is loading any more.

    Voice play(std::string_view file, const Play& play = {});
    Voice play(Sound sound, const Play& play = {});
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

    // Open the speakers again. For a button in the settings: some phones lose the sound of a page without
    // telling it. What plays goes on.
    void restart();

    // Once a frame, with the seconds since the last. Sends what changed and hears what ended.
    void update(float seconds);

    [[nodiscard]] State state() const;
    [[nodiscard]] std::span<const Problem> problems() const; // Every different one, oldest first.
    [[nodiscard]] std::string json() const; // state() and problems() for tools and agents.

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace engine::sound
