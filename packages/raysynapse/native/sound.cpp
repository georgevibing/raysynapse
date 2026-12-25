// The sound module as the npm package calls it. ../src/sound.ts owns the public API and checks its
// inputs. One module serves every mixer of a page, so a voice of one is never taken for one of another.
//
// TypeScript writes the options of a call into the structs that given() holds. See sound.gen.hpp.

#include "sound.gen.hpp"

#include <emscripten/bind.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

// The C++ library turns the type of an exception into readable text with 45 kB of code. The library
// in ../src only looks for words in that name, and they are in its short form too.
extern "C" char* __cxa_demangle(const char*, char*, std::size_t*, int* status) {
    if (status)
        *status = -2;
    return nullptr;
}

namespace {
using namespace emscripten;
using namespace engine::sound;
using package::given;
using Address = std::uintptr_t; // Into the module's heap.
using Text = const std::string&;

template <class T> Address address(const T& value) { return reinterpret_cast<Address>(&value); }
template <class T> Address keep(T value) { // Until the next call for one of these.
    static T last;
    last = std::move(value);
    return address(last);
}

class Sounds {
    Mixer mixer{Config(given<Config>())};
    val query = val::null();
    std::vector<Heard> list;

  public:
    void update(float seconds) { mixer.update(seconds); }
    void load(Text name, Address data, std::size_t bytes) {
        const auto* first = reinterpret_cast<const std::byte*>(data);
        (void)mixer.load(name, {first, first + bytes});
    }
    bool unload(Text name) { return mixer.unload(mixer.load(name)); }
    Address info(Text name) { return keep(mixer.info(mixer.load(name))); }
    bool ready() const { return mixer.ready(); }

    // Options are copied, because the game may start another sound while it answers what is in the way.
    Voice play(Text name) { return mixer.play(name, Play(given<Play>())); }
    Voice drive(float value) { return mixer.drive(Driven(given<Driven>()), value, Play(given<Play>())); }
    bool follow(Voice voice, float value, float seconds) { return mixer.drive(voice, value, seconds); }
    bool vary(Text name) { return mixer.vary(name, given<Vary>()); }
    bool stop(Voice voice, float fade) { return mixer.stop(voice, fade); }
    bool pause(Voice voice) { return mixer.pause(voice); }
    bool resume(Voice voice) { return mixer.resume(voice); }
    bool volume(Voice voice, float volume, float seconds) { return mixer.volume(voice, volume, seconds); }
    bool pitch(Voice voice, float pitch, float seconds) { return mixer.pitch(voice, pitch, seconds); }
    bool treble(Voice voice, float hertz, float seconds) { return mixer.treble(voice, hertz, seconds); }
    bool move(Voice voice, float x, float y, float z) { return mixer.move(voice, {x, y, z}); }
    bool turn(Voice voice, float x, float y, float z, float dx, float dy, float dz) { return mixer.move(voice, {x, y, z}, {dx, dy, dz}); }
    bool playing(Voice voice) const { return mixer.playing(voice); }

    Group group(Text name, Group parent) { return mixer.group(name, parent); }
    void stopGroup(Group group, float fade) { mixer.stop(group, fade); }
    void pauseGroup(Group group) { mixer.pause(group); }
    void resumeGroup(Group group) { mixer.resume(group); }
    void setVolume(Group group, float volume, float seconds) { mixer.volume(group, volume, seconds); }
    float volumeOf(Group group) const { return mixer.volume(group); }
    void trebleGroup(Group group, float hertz, float seconds) { mixer.treble(group, hertz, seconds); }
    bool duck(Group group, Group under) { return mixer.duck(group, under, given<Duck>()); }
    bool save(Text mix) { return mixer.save(mix, given<std::vector<Part>>()); }
    bool blend(Text mix, float amount, float seconds) { return mixer.blend(mix, amount, seconds); }
    void level(Group group, float lufs) { mixer.level(group, lufs); }
    void measure() { mixer.measure(); }
    void limit(Text name) { mixer.limit(name, given<Limit>()); }
    void limitGroup(Group group) { mixer.limit(group, given<Limit>()); }
    void priority(Group group, unsigned priority) { mixer.priority(group, Priority(priority)); }

    void music() { mixer.music(Music(given<Music>()), given<Change>()); }
    void stopMusic() { mixer.stopMusic(given<Change>()); }
    bool layer(unsigned index, float volume, float seconds) { return mixer.layer(index, volume, seconds); }
    float beat() const { return mixer.beat(); }

    void listen() { mixer.listen(given<Listener>()); }
    void headphones(unsigned choice) { mixer.headphones(Headphones(choice)); }
    void rooms() { mixer.rooms(given<std::vector<Zone>>(), given<Room>()); }
    void walls(val answer) { // It writes given<Barrier>().
        query = std::move(answer);
        if (query.isNull())
            return mixer.walls({});
        mixer.walls([this](const glm::vec3& s, const glm::vec3& l) {
            query(s.x, s.y, s.z, l.x, l.y, l.z);
            return given<Barrier>();
        }, given<Muffle>());
    }
    void restart() { mixer.restart(); }

    Address state() const { return keep(mixer.state()); }
    unsigned problems() const { return unsigned(mixer.problems().size()); }
    Address problem(unsigned index) const { return address(mixer.problems()[index]); }
    unsigned voices() { return unsigned((list = mixer.voices()).size()); }
    Address heard(unsigned index) const { return address(list[index]); }
    std::string why(Text name) const { return mixer.why(name); }
    std::string json() const { return mixer.json(); }
};

std::string readString(Address text) { return *reinterpret_cast<const std::string*>(text); }
std::string readView(Address text) { return std::string(*reinterpret_cast<const std::string_view*>(text)); }
void writeString(Address text, Text value) { *reinterpret_cast<std::string*>(text) = value; }
Address defaultsOf(unsigned index) { return reinterpret_cast<Address>(package::defaults(index)); }
Address givenAt(unsigned index) { return reinterpret_cast<Address>(given(index)); }
Address givenList(unsigned index) { return reinterpret_cast<Address>(package::givenList(index)); }
void clear(unsigned index, Address at) { package::clear(index, reinterpret_cast<void*>(at)); }
Address resize(int index, Address list, unsigned count) { return reinterpret_cast<Address>(package::resize(index, reinterpret_cast<void*>(list), count)); }
Address layoutTable() { return address(package::layout); }
unsigned layoutSize() { return unsigned(std::size(package::layout)); }
} // namespace

EMSCRIPTEN_BINDINGS(raysynapse_sound) {
    // The owner is a counter, so a number holds it.
    value_object<Voice>("Voice").field("slot", &Voice::slot).field("version", &Voice::version)
        .field("owner", +[](const Voice& voice) { return double(voice.owner); }, +[](Voice& voice, double owner) { voice.owner = std::uint64_t(owner); });
    value_object<Group>("Group").field("index", &Group::index);
#define FUNCTION(name) function(#name, &name);
    FUNCTION(readString) FUNCTION(readView) FUNCTION(writeString) FUNCTION(defaultsOf) FUNCTION(givenAt) FUNCTION(givenList) FUNCTION(clear) FUNCTION(resize)
    FUNCTION(layoutTable) FUNCTION(layoutSize)
    function("choice", &package::choice);
#define METHOD(name) .function(#name, &Sounds::name)
    class_<Sounds>("Sounds").constructor<>()
        METHOD(update) METHOD(load) METHOD(unload) METHOD(info) METHOD(ready)
        METHOD(play) METHOD(drive) METHOD(follow) METHOD(vary) METHOD(stop) METHOD(pause) METHOD(resume) METHOD(volume) METHOD(pitch) METHOD(treble) METHOD(move) METHOD(turn) METHOD(playing)
        METHOD(group) METHOD(stopGroup) METHOD(pauseGroup) METHOD(resumeGroup) METHOD(setVolume) METHOD(volumeOf) METHOD(trebleGroup) METHOD(duck) METHOD(save) METHOD(blend) METHOD(level) METHOD(measure)
        METHOD(limit) METHOD(limitGroup) METHOD(priority)
        METHOD(music) METHOD(stopMusic) METHOD(layer) METHOD(beat)
        METHOD(listen) METHOD(headphones) METHOD(rooms) METHOD(walls) METHOD(restart)
        METHOD(state) METHOD(problems) METHOD(problem) METHOD(voices) METHOD(heard) METHOD(why) METHOD(json);
}
