#include "sound.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace engine::sound {
namespace {
using core::Op;

std::uint64_t nextOwner() noexcept {
    static std::atomic<std::uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}
float clean(float value, float low, float high, float otherwise) {
    return std::isfinite(value) ? std::clamp(value, low, high) : otherwise;
}
constexpr float LOUDEST = 16, LONGEST = 3600;

std::string lower(std::string text) {
    for (auto& c : text)
        c = c >= 'A' && c <= 'Z' ? char(c + 32) : c == '\\' ? '/' : c;
    return text;
}
bool readable(const std::string& extension) {
    return extension == ".wav" || extension == ".ogg" || extension == ".mp3";
}
// Letters to change to turn one name into the other, for "Did you mean".
std::size_t distance(std::string_view a, std::string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j)
        row[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        auto corner = std::exchange(row[0], i);
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const auto above = row[j];
            row[j] = std::min({above + 1, row[j - 1] + 1, corner + (a[i - 1] != b[j - 1])});
            corner = above;
        }
    }
    return row[b.size()];
}
void quote(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        if (c == '"' || c == '\\')
            out += '\\', out += c;
        else if (std::uint8_t(c) < 0x20) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", unsigned(std::uint8_t(c)));
            out += code;
        } else
            out += c;
    }
    out += '"';
}
std::string number(double value) {
    if (!std::isfinite(value))
        return "null";
    char text[32];
    std::snprintf(text, sizeof text, "%.4g", value);
    return text;
}
} // namespace

std::string readFile(const std::filesystem::path& path, std::vector<std::byte>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto size = in ? std::streamoff(in.tellg()) : -1;
    if (size >= 0) {
        out.resize(std::size_t(size));
        in.seekg(0).read(reinterpret_cast<char*>(out.data()), std::streamsize(size));
    }
    return in ? std::string() : "Cannot read " + path.generic_string();
}
float decibels(float value) {
    return std::pow(10.f, value / 20);
}

struct Mixer::Impl {
    struct File {
        std::uint32_t version = 0; // Of the handle.
        std::uint32_t samples = 0; // Of the samples: grows when they are replaced.
        bool used = false;
        std::string name;
        std::filesystem::path path;
        Info::Stage stage = Info::Stage::loading;
        std::uint32_t frames = 0, channels = 0, rate = 0;
        std::uint64_t bytes = 0;
        float loudness = -70;
        const char* format = "";
        std::string problem;
        std::uint32_t slot = 0; // Of its samples in the mixer.
        std::uint32_t nextSlot = UINT32_MAX, nextSamples = 0; // Of a new version that is still being read.
    };
    // Everything needed to start a copy again where it is now, for a browser that opens its sound late.
    struct Copy {
        std::uint32_t version = 0;
        bool used = false, leaving = false;
        std::uint32_t file = 0, slot = 0, samples = 0;
        core::Start start;
        double age = 0;   // Seconds of the file played, without a mixer to ask.
        float waited = 0; // Seconds it waited for its file.
    };
    struct Bus {
        std::string name;
        std::uint32_t parent = 0;
        float volume = 1;
        bool held = false;
    };
    struct Slot { // Samples in the mixer.
        std::uint32_t version = 0;
        std::uint64_t bytes = 0;
        std::uint32_t frames = 0;
        bool used = false, ready = false, leaving = false;
    };

    std::uint64_t owner = nextOwner();
    Config config;
    core::Limits limits;
    std::shared_ptr<Backend> backend;
    std::filesystem::path folder;
    std::unordered_map<std::string, std::filesystem::path> listed; // Files in the folder, with and without extension.
    std::map<std::string, std::uint32_t, std::less<>> names;       // Loaded files by the name they were asked for.
    std::vector<File> files;
    std::vector<Slot> slots;
    std::vector<Copy> copies;
    std::vector<std::uint32_t> spare; // Copies that can start, last first.
    std::vector<Bus> buses;
    std::vector<std::uint32_t> words, drops; // Drops reach a mixer that waits too.
    std::vector<Loaded> loaded;
    std::vector<core::Event> events;
    core::Snapshot snapshot;
    std::vector<Problem> problems;
    std::uint64_t bytes = 0;
    std::uint32_t session = 0; // Of the mixer that was told everything.

    explicit Impl(Config c) : config(std::move(c)) {
        limits.voices = std::clamp(config.voices, 1u, 4096u);
        backend = config.output ? config.output : speakers(limits);
        copies.resize(limits.voices);
        slots.resize(limits.sounds);
        for (auto i = limits.voices; i-- > 0;)
            spare.push_back(i);
        for (const char* name : {"all", "music", "effects", "speech", "menus"})
            buses.push_back({name, 0, 1, false});
        buses[0].volume = clean(config.volume, 0, LOUDEST, 1);
        session = backend->live();
        if (session)
            introduce();
    }

    void complain(std::string_view sound, const std::string& message) {
        for (auto& p : problems)
            if (p.sound == sound && p.message == message) {
                ++p.times;
                return;
            }
        if (problems.size() >= 100)
            return;
        problems.push_back({std::string(sound), message});
        std::fprintf(stderr, "Sound \"%.*s\": %s\n", int(sound.size()), sound.data(), message.c_str());
    }

    void list(const std::filesystem::path& from) {
        folder = from;
        std::error_code error;
        std::filesystem::recursive_directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, error), end;
        if (error) {
            complain(folder.generic_string(), "There is no such folder. Sounds are played from it by name");
            return;
        }
        for (; it != end; it.increment(error)) {
            if (error)
                break;
            const auto& path = it->path();
            std::error_code ignored;
            if (!it->is_regular_file(ignored) || !readable(lower(path.extension().generic_string())))
                continue;
            auto name = lower(path.lexically_relative(folder).generic_string());
            listed.insert_or_assign(name, path);
            name.resize(name.size() - path.extension().generic_string().size());
            // Two files that differ only in their extension have to be named in full.
            if (const auto [entry, added] = listed.emplace(name, path); !added)
                entry->second.clear();
        }
    }

    // What the mixer has to know before anything else: groups, then samples it was given earlier play on.
    void introduce() {
        for (std::uint32_t g = 0; g < buses.size(); ++g) {
            core::put(words, Op::group, core::Group{g, buses[g].parent, buses[g].volume, 0});
            if (buses[g].held)
                core::put(words, Op::holdGroup, core::HoldGroup{g, 1});
        }
    }
    void begin(std::uint32_t index) {
        auto& c = copies[index];
        auto start = c.start;
        if (c.age > 0) {
            start.delay = 0;
            start.from += float(c.age);
            start.fade = std::max(start.fade, .05f);
        }
        core::put(words, Op::start, start);
    }

    File* find(Sound s) {
        return s.owner == owner && s.slot < files.size() && files[s.slot].used && files[s.slot].version == s.version ? &files[s.slot] : nullptr;
    }
    Copy* find(Voice v) {
        return v.owner == owner && v.slot < copies.size() && copies[v.slot].used && copies[v.slot].version == v.version ? &copies[v.slot] : nullptr;
    }
    bool held(std::uint32_t group) const {
        for (;; group = buses[group].parent) {
            if (buses[group].held)
                return true;
            if (!group)
                return false;
        }
    }

    // A place for samples in the mixer, or UINT32_MAX when all are taken.
    std::uint32_t takeSlot() {
        for (std::uint32_t i = 0; i < slots.size(); ++i)
            if (!slots[i].used) {
                const auto version = slots[i].version + 1;
                slots[i] = {};
                slots[i].version = version, slots[i].used = true;
                return i;
            }
        return UINT32_MAX;
    }
    void leaveSlot(std::uint32_t slot, bool cut) {
        auto& s = slots[slot];
        if (!s.used || s.leaving)
            return;
        s.leaving = true;
        const bool playing = std::ranges::any_of(copies, [&](const Copy& c) { return c.used && c.slot == slot && c.samples == s.version; });
        if (cut || !playing)
            core::put(drops, Op::drop, core::Drop{slot, s.version});
    }

    Sound add(std::string name, Source source) {
        std::uint32_t index = 0;
        while (index < files.size() && files[index].used)
            ++index;
        if (index == files.size())
            files.emplace_back();
        auto& f = files[index];
        const auto version = f.version + 1;
        f = {};
        f.version = version, f.used = true, f.name = name, f.path = source.path;
        names.insert_or_assign(std::move(name), index);
        read(f, std::move(source));
        return {index, f.version, owner};
    }
    void read(File& f, Source source) {
        const auto slot = takeSlot();
        if (slot == UINT32_MAX) {
            f.stage = Info::Stage::failed;
            f.problem = "There are already " + std::to_string(limits.sounds) + " files loaded. Unload some first";
            return complain(f.name, f.problem);
        }
        const auto version = slots[slot].version;
        if (f.stage == Info::Stage::ready) { // The old samples play until the new ones are known to be good.
            if (f.nextSlot != UINT32_MAX)
                leaveSlot(f.nextSlot, true);
            f.nextSlot = slot, f.nextSamples = version;
        } else {
            if (f.samples && f.stage == Info::Stage::loading)
                leaveSlot(f.slot, true);
            f.slot = slot, f.samples = version, f.stage = Info::Stage::loading;
        }
        backend->load(slot, version, std::move(source));
        collect(); // A mixer without a thread has read it already.
    }

    // The loaded file for a name, reading it if this is the first time. Null after a complaint.
    Sound named(std::string_view text) {
        const auto name = lower(std::string(text));
        if (const auto it = names.find(name); it != names.end())
            return {it->second, files[it->second].version, owner};
        const auto it = listed.find(name);
        if (it == listed.end()) {
            std::string message = folder.empty() ? "No sound of that name was loaded" : "There is no such file in " + folder.generic_string();
            std::string_view closest;
            std::size_t best = name.size() / 2 + 1;
            const auto consider = [&](const std::string& other) {
                if (const auto d = distance(name, other); d < best || (d == best && !closest.empty() && other < closest))
                    best = d, closest = other;
            };
            for (const auto& [other, path] : listed)
                consider(other);
            for (const auto& [other, index] : names)
                consider(other);
            if (!closest.empty())
                message += ". Did you mean \"" + std::string(closest) + "\"";
            complain(text, message);
            return {};
        }
        if (it->second.empty()) {
            complain(text, "Several files have this name. Add the extension, for example \"" + name + ".wav\"");
            return {};
        }
        // One file, whether it is asked for with its extension or without.
        for (std::uint32_t i = 0; i < files.size(); ++i)
            if (files[i].used && files[i].path == it->second) {
                names.emplace(name, i);
                return {i, files[i].version, owner};
            }
        return add(name, {it->second, {}});
    }

    void end(std::uint32_t index) {
        auto& c = copies[index];
        if (!c.used)
            return;
        c.used = false;
        spare.push_back(index);
        // The last copy of samples that were replaced lets them go.
        auto& s = slots[c.slot];
        if (s.used && s.leaving && s.version == c.samples &&
            std::ranges::none_of(copies, [&](const Copy& o) { return o.used && o.slot == c.slot && o.samples == c.samples; }))
            core::put(drops, Op::drop, core::Drop{c.slot, s.version});
    }

    void collect() {
        loaded.clear();
        events.clear();
        backend->poll(loaded, events, snapshot);
        for (auto& l : loaded) {
            if (l.sound >= slots.size() || slots[l.sound].version != l.version)
                continue;
            auto& s = slots[l.sound];
            const bool full = l.problem.empty() && bytes + l.bytes > config.memory;
            if (full)
                l.problem = "There is no room for its " + std::to_string((l.bytes + 524288) >> 20) + " MB. The loaded sounds may take " +
                            std::to_string(config.memory >> 20) + " MB together. Unload some or raise Config::memory";
            const auto file = std::ranges::find_if(files, [&](const File& f) {
                return f.used && ((f.slot == l.sound && f.samples == l.version) || (f.nextSlot == l.sound && f.nextSamples == l.version));
            });
            const bool next = file != files.end() && file->nextSlot == l.sound;
            if (!l.problem.empty()) {
                if (full) // The mixer has it. Its place is free again when it is gone from there.
                    s.leaving = true, core::put(drops, Op::drop, core::Drop{l.sound, l.version});
                else
                    s.used = false;
                for (std::uint32_t i = 0; i < copies.size(); ++i)
                    if (copies[i].used && copies[i].slot == l.sound && copies[i].samples == l.version) {
                        core::put(words, Op::stop, core::Stop{i, copies[i].version, 0});
                        if (!backend->live())
                            end(i);
                    }
                if (file != files.end()) {
                    complain(file->name, next ? l.problem + ". The version before it plays on" : l.problem);
                    if (next)
                        file->nextSlot = UINT32_MAX;
                    else
                        file->stage = Info::Stage::failed, file->problem = l.problem;
                }
                continue;
            }
            s.ready = true, s.bytes = l.bytes, s.frames = l.frames;
            bytes += l.bytes;
            if (s.leaving) // Unloaded while it was read.
                core::put(drops, Op::drop, core::Drop{l.sound, s.version});
            if (next) {
                const auto old = file->slot;
                file->slot = l.sound, file->samples = l.version, file->nextSlot = UINT32_MAX;
                leaveSlot(old, false);
            }
            if (file != files.end()) {
                file->stage = Info::Stage::ready;
                file->frames = l.frames, file->channels = l.channels, file->rate = l.rate, file->bytes = l.bytes;
                file->loudness = l.loudness, file->format = l.format;
            }
        }
        for (const auto& e : events) {
            if (e.what == core::What::dropped) {
                if (e.voice < slots.size() && slots[e.voice].used && slots[e.voice].version == e.version) {
                    bytes -= std::min(bytes, slots[e.voice].bytes);
                    slots[e.voice].used = false;
                }
                continue;
            }
            if (e.voice >= copies.size() || !copies[e.voice].used || copies[e.voice].version != e.version)
                continue;
            if (e.what == core::What::late)
                complain(files[copies[e.voice].file].name, "It was still loading half a second after it was played, so it was skipped. Call load() before it is needed");
            end(e.voice);
        }
    }

    // Time passes here too, for a browser that opens its sound later or loses it for a while. Without a mixer
    // that runs, a short sound ends here.
    void pass(float seconds, bool live) {
        for (std::uint32_t i = 0; i < copies.size(); ++i) {
            auto& c = copies[i];
            if (!c.used)
                continue;
            if (c.leaving) {
                if (!live)
                    end(i);
                continue;
            }
            const auto& s = slots[c.slot];
            if (c.start.held || held(c.start.group))
                continue;
            float left = seconds;
            const float waited = std::min(c.start.delay, left);
            c.start.delay -= waited, left -= waited;
            if (!s.ready) {
                if (!live && !c.start.loop && (c.waited += left) > .5f)
                    end(i); // As the mixer does with a sound that comes too late.
                continue;
            }
            if (left <= 0)
                continue;
            c.age += double(left) * double(c.start.pitch);
            const double length = double(s.frames) / core::RATE;
            if (!live && !c.start.loop && double(c.start.from) + c.age >= length)
                end(i);
        }
    }

    void flush() {
        if (!backend->live())
            words.clear(); // introduce() and begin() say it all when a mixer runs.
        else if (!words.empty())
            backend->send(words);
        if (!drops.empty() && words.empty())
            backend->send(drops);
    }
};

Mixer::Mixer(Config config) : impl(std::make_unique<Impl>(std::move(config))) {}
Mixer::Mixer(const std::filesystem::path& folder, Config config) : Mixer(std::move(config)) {
    impl->list(folder);
}
Mixer::~Mixer() = default;

Sound Mixer::load(std::string_view file) {
    const auto sound = impl->named(file);
    impl->flush();
    return sound;
}
Sound Mixer::load(std::string_view text, std::vector<std::byte> data) {
    auto& m = *impl;
    const auto name = lower(std::string(text));
    Sound sound;
    if (const auto it = m.names.find(name); it != m.names.end()) {
        auto& f = m.files[it->second];
        m.read(f, {{}, std::move(data)});
        sound = {it->second, f.version, m.owner};
    } else
        sound = m.add(name, {{}, std::move(data)});
    m.flush();
    return sound;
}
bool Mixer::unload(Sound sound) {
    auto& m = *impl;
    auto* f = m.find(sound);
    if (!f)
        return false;
    if (f->stage != Info::Stage::failed)
        m.leaveSlot(f->slot, true);
    f->used = false;
    std::erase_if(m.names, [&](const auto& entry) { return entry.second == sound.slot; });
    m.flush();
    return true;
}
Info Mixer::info(Sound sound) const {
    const auto* f = impl->find(sound);
    if (!f) {
        Info gone;
        gone.stage = Info::Stage::failed, gone.problem = "This sound was unloaded";
        return gone;
    }
    return {f->name, f->stage, float(f->frames) / core::RATE, f->channels, f->rate, f->format, f->loudness, f->bytes, f->problem};
}
bool Mixer::ready() const {
    return std::ranges::none_of(impl->files, [](const auto& f) { return f.used && f.stage == Info::Stage::loading; });
}

Voice Mixer::play(std::string_view file, const Play& options) {
    const auto sound = impl->named(file);
    return sound.owner ? play(sound, options) : Voice{};
}
Voice Mixer::play(Sound sound, const Play& options) {
    auto& m = *impl;
    const auto* f = m.find(sound);
    if (!f) {
        m.complain("", "play() got a sound that was unloaded or belongs to another Mixer");
        return {};
    }
    if (f->stage == Info::Stage::failed)
        return {}; // Its problem was reported when it was read.
    if (m.spare.empty()) {
        m.complain(f->name, "All " + std::to_string(m.limits.voices) + " voices are in use. Raise Config::voices or stop some sounds");
        return {};
    }
    const auto index = m.spare.back();
    m.spare.pop_back();
    auto& c = m.copies[index];
    c.version = std::max(1u, c.version + 1);
    c.used = true, c.leaving = false, c.age = 0, c.waited = 0;
    c.file = sound.slot, c.slot = f->slot, c.samples = f->samples;
    c.start = {.voice = index,
               .version = c.version,
               .sound = f->slot,
               .soundVersion = f->samples,
               .group = options.group.index < m.buses.size() ? options.group.index : groups::effects.index,
               .loop = options.loop,
               .held = options.paused,
               .volume = clean(options.volume, 0, LOUDEST, 1),
               .pitch = clean(options.pitch, 1.f / 16, 8, 1),
               .pan = clean(options.pan, -1, 1, 0),
               .fade = clean(options.fade, 0, LONGEST, 0),
               .delay = clean(options.delay, 0, LONGEST, 0),
               .from = clean(options.from, 0, LONGEST, 0)};
    m.begin(index);
    m.flush();
    return {index, c.version, m.owner};
}

bool Mixer::stop(Voice voice, float fade) {
    auto* c = impl->find(voice);
    if (!c)
        return false;
    c->leaving = true;
    core::put(impl->words, Op::stop, core::Stop{voice.slot, voice.version, clean(fade, 0, LONGEST, .02f)});
    impl->flush();
    return true;
}
void Mixer::stop(Group group, float fade) {
    auto& m = *impl;
    for (std::uint32_t i = 0; i < m.copies.size(); ++i) {
        if (!m.copies[i].used)
            continue;
        for (auto g = m.copies[i].start.group;; g = m.buses[g].parent) {
            if (g == group.index) {
                stop(Voice{i, m.copies[i].version, m.owner}, fade);
                break;
            }
            if (!g)
                break;
        }
    }
}
bool Mixer::pause(Voice voice) {
    auto* c = impl->find(voice);
    if (!c)
        return false;
    c->start.held = 1;
    core::put(impl->words, Op::hold, core::Hold{voice.slot, voice.version, 1});
    impl->flush();
    return true;
}
bool Mixer::resume(Voice voice) {
    auto* c = impl->find(voice);
    if (!c)
        return false;
    c->start.held = 0;
    core::put(impl->words, Op::hold, core::Hold{voice.slot, voice.version, 0});
    impl->flush();
    return true;
}
void Mixer::pause(Group group) {
    if (group.index >= impl->buses.size())
        return;
    impl->buses[group.index].held = true;
    core::put(impl->words, Op::holdGroup, core::HoldGroup{group.index, 1});
    impl->flush();
}
void Mixer::resume(Group group) {
    if (group.index >= impl->buses.size())
        return;
    impl->buses[group.index].held = false;
    core::put(impl->words, Op::holdGroup, core::HoldGroup{group.index, 0});
    impl->flush();
}
bool Mixer::volume(Voice voice, float volume, float seconds) {
    auto* c = impl->find(voice);
    if (!c || !std::isfinite(volume))
        return false;
    c->start.volume = clean(volume, 0, LOUDEST, 1);
    core::put(impl->words, Op::volume, core::Glide{voice.slot, voice.version, c->start.volume, clean(seconds, 0, LONGEST, 0)});
    impl->flush();
    return true;
}
void Mixer::volume(Group group, float volume, float seconds) {
    if (group.index >= impl->buses.size() || !std::isfinite(volume))
        return;
    auto& bus = impl->buses[group.index];
    bus.volume = clean(volume, 0, LOUDEST, 1);
    core::put(impl->words, Op::group, core::Group{group.index, bus.parent, bus.volume, clean(seconds, 0, LONGEST, 0)});
    impl->flush();
}
float Mixer::volume(Group group) const {
    return group.index < impl->buses.size() ? impl->buses[group.index].volume : 0;
}
bool Mixer::pitch(Voice voice, float pitch, float seconds) {
    auto* c = impl->find(voice);
    if (!c || !std::isfinite(pitch))
        return false;
    c->start.pitch = clean(pitch, 1.f / 16, 8, 1);
    core::put(impl->words, Op::pitch, core::Glide{voice.slot, voice.version, c->start.pitch, clean(seconds, 0, LONGEST, 0)});
    impl->flush();
    return true;
}
bool Mixer::playing(Voice voice) const {
    const auto* c = impl->find(voice);
    return c && !c->leaving;
}

Group Mixer::group(std::string_view name, Group parent) {
    auto& m = *impl;
    const auto it = std::ranges::find(m.buses, name, &Impl::Bus::name);
    if (it != m.buses.end())
        return {std::uint32_t(it - m.buses.begin())};
    if (m.buses.size() >= m.limits.groups) {
        m.complain(name, "There can be " + std::to_string(m.limits.groups) + " groups. This one plays with the effects");
        return groups::effects;
    }
    const auto index = std::uint32_t(m.buses.size());
    m.buses.push_back({std::string(name), parent.index < index ? parent.index : 0, 1, false});
    core::put(m.words, Op::group, core::Group{index, m.buses.back().parent, 1, 0});
    m.flush();
    return {index};
}

void Mixer::restart() {
    impl->backend->restart();
}
void Mixer::update(float seconds) {
    auto& m = *impl;
    m.collect();
    const auto live = m.backend->live();
    if (live && live != m.session) { // A browser opened its sound, or opened it again.
        m.words.clear();
        core::put(m.words, Op::reset, core::Reset{});
        m.introduce();
        for (std::uint32_t i = 0; i < m.copies.size(); ++i)
            if (m.copies[i].used) {
                if (m.copies[i].leaving)
                    m.end(i);
                else
                    m.begin(i);
            }
    }
    m.session = live;
    m.pass(clean(seconds, 0, 1, 0), live != 0);
    core::put(m.words, Op::beat, core::Beat{m.config.keepPlaying});
    m.flush();
}

State Mixer::state() const {
    const auto& m = *impl;
    const auto output = m.backend->state();
    State s;
    s.status = output.status, s.reason = output.reason, s.device = output.device, s.latency = output.latency, s.gaps = output.gaps;
    s.playing = std::uint32_t(m.copies.size() - m.spare.size());
    if (m.backend->live()) {
        s.heard = m.snapshot.heard, s.peak = m.snapshot.peak;
        s.limited = m.snapshot.reduction < 1 ? 20 * std::log10(std::max(m.snapshot.reduction, 1e-6f)) : 0.f;
        s.time = (double(m.snapshot.clock[1]) * 4294967296. + m.snapshot.clock[0]) / core::RATE;
    }
    for (const auto& f : m.files)
        if (f.used)
            ++s.sounds, s.loading += f.stage == Info::Stage::loading, s.failed += f.stage == Info::Stage::failed;
    s.bytes = m.bytes;
    return s;
}
std::span<const Problem> Mixer::problems() const {
    return impl->problems;
}
std::string Mixer::json() const {
    const auto s = state();
    std::string out = "{\"status\":";
    quote(out, statusName(s.status));
    out += ",\"reason\":";
    quote(out, s.reason);
    out += ",\"device\":";
    quote(out, s.device);
    out += ",\"latency\":" + number(s.latency) + ",\"gaps\":" + std::to_string(s.gaps) + ",\"playing\":" + std::to_string(s.playing) +
           ",\"heard\":" + std::to_string(s.heard) + ",\"files\":" + std::to_string(s.sounds) + ",\"loading\":" + std::to_string(s.loading) +
           ",\"failed\":" + std::to_string(s.failed) + ",\"bytes\":" + std::to_string(s.bytes) + ",\"peak\":" + number(s.peak) +
           ",\"limitedDb\":" + number(s.limited) + ",\"time\":" + number(s.time) + ",\"problems\":[";
    for (std::size_t i = 0; i < impl->problems.size(); ++i) {
        const auto& p = impl->problems[i];
        out += i ? ",{\"sound\":" : "{\"sound\":";
        quote(out, p.sound);
        out += ",\"message\":";
        quote(out, p.message);
        out += ",\"times\":" + std::to_string(p.times) + "}";
    }
    return out + "]}";
}
} // namespace engine::sound
