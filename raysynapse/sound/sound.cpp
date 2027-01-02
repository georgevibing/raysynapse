#include "sound.hpp"
#include "hear.hpp"
#include "../render/input-file.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <random>
#include <stdexcept>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace raysynapse::sound {
constinit Speaking speaking;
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
constexpr float SOUND = 343;      // Speed of sound in air, in metres a second.
constexpr float TREBLE = 24000;   // Hertz. The low-pass filter is off.
float octaves(float hertz) { // Cutoff in octaves above 1 Hz, as the mixer takes it.
    return std::log2(clean(hertz, 60, TREBLE, TREBLE));
}
bool finite(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
Config checked(Config c) {
    constexpr auto most = UINT32_MAX - core::FADING; // Voices have 32-bit indices.
    if (!c.voices || c.voices > most)
        throw std::invalid_argument("Config::voices is " + std::to_string(c.voices) + ". It must be from 1 to " + std::to_string(most));
    if (!c.streams || c.streams > core::MOST_STREAMS)
        throw std::invalid_argument("Config::streams is " + std::to_string(c.streams) + ". It must be from 1 to " + std::to_string(core::MOST_STREAMS));
    if (!(c.ceiling >= 0 && c.ceiling <= 1))
        throw std::invalid_argument("Config::ceiling is " + std::to_string(c.ceiling) + ". It must be from 0 to 1, for example decibels(-1). 0 turns the limiter off");
    return c;
}
glm::vec3 unit(const glm::vec3& v, const glm::vec3& otherwise) {
    const float length = glm::length(v);
    return length > 1e-6f ? v / length : otherwise;
}

std::string lower(std::string text) {
    for (auto& c : text)
        c = c >= 'A' && c <= 'Z' ? char(c + 32) : c == '\\' ? '/' : c;
    return text;
}
bool readable(const std::string& extension) {
    return extension == ".wav" || extension == ".ogg" || extension == ".mp3";
}
// Edit distance between two names, for "Did you mean".
std::size_t edits(std::string_view a, std::string_view b) {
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
    try {
        render::detail::InputFile in(path);
        if (!in)
            return "Cannot read " + path.generic_string() + ": " + in.error().message();
        out.resize(std::size_t(in.size()));
        return in.read(out.data(), out.size()) ? std::string() : "Cannot read the whole file " + path.generic_string();
    } catch (const std::exception& e) { // Out of memory, or a path with characters that the code page of Windows lacks.
        return std::string("The file could not be read: ") + e.what();
    }
}
float Curve::at(float value, float otherwise) const {
    if (points.empty() || !std::isfinite(value))
        return points.empty() ? otherwise : points.front().y;
    for (std::size_t i = 0; i < points.size(); ++i)
        if (value <= points[i].x) {
            if (!i || points[i].x <= points[i - 1].x)
                return points[i].y;
            return points[i - 1].y + (points[i].y - points[i - 1].y) * (value - points[i - 1].x) / (points[i].x - points[i - 1].x);
        }
    return points.back().y;
}
float decibels(float value) {
    return std::pow(10.f, value / 20);
}

namespace curves {
float natural(float metres, float close, float reach) { // Inverse distance law, shifted to 0 at `reach`.
    return metres <= close ? 1 : metres >= reach ? 0 : (close / metres - close / reach) / (1 - close / reach);
}
float linear(float metres, float close, float reach) {
    return metres <= close ? 1 : metres >= reach ? 0 : (reach - metres) / (reach - close);
}
float flat(float metres, float, float reach) {
    return metres < reach ? 1.f : 0.f;
}
} // namespace curves

struct Mixer::Impl {
    struct Rule {
        std::optional<Limit> limit;
        double last = -1e9; // When a copy started last.
    };
    struct File {
        std::uint32_t version = 0; // Of the handle.
        std::uint32_t samples = 0; // Of the samples: incremented when they are replaced.
        bool used = false;
        std::string name;
        std::filesystem::path path;
        Info::Stage stage = Info::Stage::loading;
        std::uint32_t frames = 0, channels = 0, rate = 0;
        std::uint64_t bytes = 0;
        float loudness = -70, peak = 0;
        const char* format = "";
        bool streamed = false;
        std::string problem;
        std::uint32_t slot = 0; // Of its samples in the mixer.
        std::uint32_t nextSlot = UINT32_MAX, nextSamples = 0; // Of a new version that is still being read.
        Rule rule{};
        std::vector<Sound> members; // A name for several files. It has no samples of its own.
        bool chosen = false;        // The caller set the members with vary(), so numbered files are not added.
        std::array<std::uint32_t, 2> recent{UINT32_MAX, UINT32_MAX}; // Members that were chosen last.
        std::optional<Vary> vary;
        std::filesystem::file_time_type saved{}; // The version that was read.
        std::uintmax_t size = 0;
        double ended = -1; // When a copy last played to its end.
    };
    struct Away { // A copy that did not start or was replaced.
        std::uint32_t file = 0, version = 0;
        const char* why = "";
        double when = 0;
    };
    // Everything needed to start a copy again at its current position, for a browser that opens its output late.
    struct Copy {
        std::uint32_t version = 0;
        bool used = false, leaving = false;
        std::uint32_t file = 0, slot = 0, samples = 0;
        std::uint32_t name = 0; // The file, or the name that it was chosen for.
        std::uint64_t order = 0; // Start order, for Limit::Stop::oldest.
        core::Start start;
        float volume = 1, pitch = 1, treble = TREBLE; // As set by the caller. start holds the values after drive() and vary().
        float louder = 1, higher = 1;                 // Factors of vary().
        std::shared_ptr<const Driven> driven;         // All loops of drive(). `loop` is the index of this one.
        std::uint32_t loop = 0;
        float value = 0;
        std::vector<Voice> others;
        double age = 0;   // Seconds of the file played, while no mixer runs.
        double began = 0; // The clock at play().
        float waited = 0; // Seconds it waited for its file.
        bool placed = false;
        bool watched = false; // The mixer reports where it is, for mouth().
        glm::vec3 at{0}, facing{0, 0, -1}, last{0}, velocity{0}; // Metres, and metres a second.
        Space space;
        core::Place heard; // As last sent to the mixer.
        double asked = -1; // Time of the last answer of walls().
        float direct = 0, echo = 0, further = 0;                      // Current occlusion, and extra path length in metres.
        glm::vec3 aside{0};                                           // From its position to its apparent one.
        float directTo = 0, echoTo = 0, furtherTo = 0;                // Targets from the last answer.
        glm::vec3 asideTo{0};
    };
    struct Bus {
        std::string name;
        std::uint32_t parent = 0;
        float volume = 1;
        bool held = false;
        float treble = core::WIDE, level = 0;
        float cap = 1; // Peak ceiling. 1 is off.
        bool lane = false; // It has had a cap or a duck with `from`, for which it needs a mix bus of its own.
        Priority priority = Priority::automatic;
        Rule rule{};
    };
    struct Mix {
        std::string name;
        std::vector<core::Part> parts;
        float amount = 0;
    };
    struct Piece { // Of music.
        Music about;
        std::uint32_t tune = 0;     // Its number in the mixer. 0: silence.
        std::vector<Sound> files;   // Of each layer. Without an owner: it cannot be played.
        std::vector<Voice> voices;  // Of each layer.
        bool started = false;
    };
    struct Slot { // Samples in the mixer.
        std::uint32_t version = 0;
        std::uint64_t bytes = 0;
        std::uint32_t frames = 0;
        bool used = false, ready = false, leaving = false;
        bool speech = false, heard = false; // Its mouth shapes are wanted, and have been requested.
        std::vector<std::uint8_t> mouth{};  // Found so far, 15 bytes for each step.
    };

    std::uint64_t owner = nextOwner();
    Config config;
    core::Limits limits;
    std::shared_ptr<Backend> backend;
    std::filesystem::path folder;
    // A stem and its numbered files: step for step1, step2 and step3.
    std::map<std::string, std::vector<std::string>, std::less<>> families;
    std::minstd_rand chance;
    std::array<Away, 16> refused{}; // The last ones.
    std::uint32_t refusals = 0;
    std::unordered_map<std::string, std::filesystem::path> listed; // Files in the folder, with and without extension.
    std::map<std::string, std::uint32_t, std::less<>> names;       // Loaded files by the name they were asked for.
    std::vector<File> files;
    std::vector<Slot> slots;
    std::vector<Copy> copies;
    std::vector<std::uint32_t> spare; // Copies that can start, last first.
    std::vector<Bus> buses;
    std::vector<core::Duck> ducks; // A volume of 1 marks a free one.
    std::vector<Mix> mixes;
    core::Grow size; // Of the tables in the mixer.
    std::vector<std::uint32_t> words, drops; // drops are sent to a paused mixer too.
    std::vector<Loaded> loaded;
    std::vector<Spoken> spoken;
    std::vector<core::Event> events;
    core::Report snapshot;
    OutputState output; // The device report for this frame, shared by the HUD and state readers.
    std::vector<Problem> problems;
    std::uint64_t bytes = 0;
    std::uint32_t session = 0; // Session of the mixer that has the full state.
    Listener ears;
    glm::vec3 right{1, 0, 0}, up{0, 1, 0}, forward{0, 0, -1}; // Of the listener.
    glm::vec3 earsLast{0}, earsVelocity{0};
    std::uint64_t shot = 0;
    bool listened = false, headphones = false;
    std::uint64_t order = 0;
    double clock = 0; // Time of the game, in seconds.
    std::uint32_t skipped = 0, replaced = 0;
    std::vector<std::uint32_t> leaving; // Copies that are replaced by the next one.
    std::optional<Piece> tune, coming; // The music that plays, and the piece that follows it.
    Change how;
    std::uint32_t tunes = 0;
    std::vector<Zone> zones;
    Room outside{.volume = 0};
    core::Room echo; // Room reverb as last sent.
    Walls walls;
    Muffle muffle;
    std::vector<std::uint32_t> waiting; // Copies with a pending query of walls().
    float unheard = 0; // Seconds with positioned sounds but no listener.

    explicit Impl(Config c) : config(checked(std::move(c))) {
        chance.seed(config.seed);
        limits.voices = config.voices, limits.streams = config.streams;
        backend = config.output ? config.output : speakers(limits);
        output = backend->state();
        copies.resize(std::size_t(config.voices) + core::FADING);
        slots.resize(limits.sounds);
        for (auto i = std::uint32_t(copies.size()); i-- > 0;)
            spare.push_back(i);
        for (const char* name : {"all", "music", "effects", "speech", "menus"})
            buses.push_back({name});
        for (const auto g : {groups::music, groups::speech, groups::menus})
            buses[g.index].priority = Priority::high;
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
        listed.clear(), families.clear();
        std::error_code error;
        std::filesystem::recursive_directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, error), end;
        if (error) {
            complain(folder.generic_string(), "The folder of the sounds does not exist or cannot be read. Check the path that the Mixer was given");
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
            const auto [entry, added] = listed.emplace(name, path);
            if (added)
                (void)enlist(name);
            else
                entry->second.clear();
        }
        for (const auto& f : files) // Files loaded from memory are not in the folder.
            if (f.used && f.path.empty() && f.members.empty())
                (void)enlist(f.name);
    }
    // Adds a numbered file to its stem: step2 to "step". Returns the stem, or nothing.
    std::string enlist(const std::string& name) {
        auto stem = name;
        while (!stem.empty() && stem.back() >= '0' && stem.back() <= '9')
            stem.pop_back();
        if (stem.size() == name.size())
            return {};
        if (!stem.empty() && (stem.back() == '_' || stem.back() == '-' || stem.back() == ' '))
            stem.pop_back();
        if (stem.empty() || stem.back() == '/')
            return {};
        auto& members = families[stem]; // In order. Folders have none.
        if (const auto at = std::ranges::lower_bound(members, name); at == members.end() || *at != name)
            members.insert(at, name);
        return stem;
    }
    // Update the members of a name that was played before, when its files changed.
    void regather(const std::string& stem) {
        const auto it = names.find(stem);
        const auto family = families.find(stem);
        if (it != names.end() && !files[it->second].members.empty() && !files[it->second].chosen && family != families.end())
            (void)gather(stem, family->second);
    }

    // Asks for larger tables before the first command that needs them. Each size doubles, so this stays rare.
    void fit() {
        const auto before = size;
        const auto enlarge = [](std::uint32_t& have, std::size_t need) {
            while (have < need)
                have *= 2;
        };
        enlarge(size.groups, buses.size()), enlarge(size.rules, ducks.size()), enlarge(size.mixes, mixes.size());
        enlarge(size.lanes, std::size_t(std::ranges::count(buses, true, &Bus::lane)));
        if (size != before)
            core::put(words, Op::grow, backend->prepare(size));
    }

    // State that a new mixer needs first: the groups, then the samples that it may already play.
    void introduce() {
        if (size != core::Grow{})
            core::put(words, Op::grow, backend->prepare(size));
        core::put(words, Op::ceiling, core::Ceiling{config.ceiling});
        core::put(words, Op::ears, core::Ears{headphones, std::max(config.heard, 1u)});
        for (std::uint32_t g = 0; g < buses.size(); ++g) {
            core::put(words, Op::group, core::Group{g, buses[g].parent, buses[g].volume, 0});
            if (buses[g].held)
                core::put(words, Op::holdGroup, core::HoldGroup{g, 1});
            core::put(words, Op::tone, core::Tone{g, buses[g].treble, 0});
            core::put(words, Op::level, core::Level{g, buses[g].level});
            if (buses[g].cap < 1)
                core::put(words, Op::cap, core::Cap{g, buses[g].cap});
        }
        for (const auto& d : ducks)
            if (d.volume != 1)
                core::put(words, Op::duck, d);
        echo = here(), echo.glide = 0;
        core::put(words, Op::room, echo);
        for (std::uint32_t m = 0; m < mixes.size(); ++m) {
            for (const auto& p : mixes[m].parts)
                core::put(words, Op::part, p);
            core::put(words, Op::blend, core::Blend{m, mixes[m].amount, 0});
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
        if (c.placed) {
            c.heard = hear(index);
            core::put(words, Op::place, c.heard);
        }
        if (c.watched || slots[c.slot].speech || (speaking.wanted && speaks(c.start.group)))
            listenTo(index);
    }

    // The reverb at the listener.
    core::Room here() const {
        const auto as = [](const Room& r) { return core::Room{r.seconds, r.volume, r.treble, r.size, 0}; };
        auto now = as(outside);
        const auto at = ears.body.value_or(ears.position);
        for (const auto& z : zones) {
            const auto way = at - z.at;
            const float c = std::cos(z.turn), s = std::sin(z.turn);
            const glm::vec3 in(std::abs(way.x * c - way.z * s), std::abs(way.y), std::abs(way.x * s + way.z * c));
            const float away = glm::length(glm::max(in - z.half, glm::vec3(0)));
            const float near01 = away <= 0 ? 1 : away >= z.blend ? 0 : 1 - away / z.blend, part = near01 * near01 * (3 - 2 * near01);
            if (part <= 0)
                continue;
            const float volume = now.volume + (z.room.volume - now.volume) * part;
            // A silent room does not change the character of the reverb.
            const float share = volume > 0 ? std::clamp(part * z.room.volume / volume, 0.f, 1.f) : part;
            const auto blend = [&](float a, float b) { return a * std::pow(b / a, share); };
            now = {blend(now.seconds, z.room.seconds), volume, blend(now.treble, z.room.treble), blend(now.size, z.room.size), 0};
        }
        return now;
    }
    void ask(std::uint32_t index) {
        auto& c = copies[index];
        const auto listener = ears.body.value_or(ears.position);
        const auto b = walls(c.at, listener);
        const bool first = c.asked < 0;
        c.asked = clock;
        c.directTo = clean(b.direct, 0, 1, 0), c.echoTo = clean(b.echo, 0, 1, 0), c.furtherTo = 0, c.asideTo = glm::vec3(0);
        if (b.through && finite(*b.through)) {
            c.asideTo = *b.through - c.at;
            c.furtherTo = glm::length(c.asideTo); // From the apparent position to the listener.
        }
        if (first)
            c.direct = c.directTo, c.echo = c.echoTo, c.further = c.furtherTo, c.aside = c.asideTo;
    }
    void listenThroughWalls(float seconds) {
        waiting.clear();
        for (std::uint32_t i = 0; i < copies.size(); ++i) {
            auto& c = copies[i];
            if (!c.used || !c.placed || !c.space.walls)
                continue;
            if (!walls)
                c.directTo = c.echoTo = c.furtherTo = 0, c.asideTo = glm::vec3(0);
            else if (clock - c.asked >= double(muffle.every) && glm::distance(c.at, ears.body.value_or(ears.position)) < c.space.reach)
                waiting.push_back(i);
            const float part = muffle.glide > 0 ? 1 - std::exp(-seconds / muffle.glide) : 1;
            const auto go = [&](auto& a, const auto& b) { a += (b - a) * part; };
            go(c.direct, c.directTo), go(c.echo, c.echoTo), go(c.further, c.furtherTo), go(c.aside, c.asideTo);
        }
        // The longest wait comes first.
        const auto count = std::min<std::size_t>(waiting.size(), muffle.most);
        std::partial_sort(waiting.begin(), waiting.begin() + std::ptrdiff_t(count), waiting.end(),
                          [&](auto a, auto b) { return copies[a].asked != copies[b].asked ? copies[a].asked < copies[b].asked : a < b; });
        for (std::size_t i = 0; i < count; ++i)
            ask(waiting[i]);
    }

    // Direction and attenuation of a copy with a position.
    core::Place hear(std::uint32_t index) const {
        const auto& c = copies[index];
        const auto& s = c.space;
        core::Place p{.voice = index, .version = c.version};
        const auto from = ears.body.value_or(ears.position);
        const auto at = c.at + c.aside;
        const auto away = from - at;
        const float metres = glm::length(away) + c.further;
        p.volume = clean(s.curve(metres, s.close, s.reach), 0, LOUDEST, 0);
        p.treble = TREBLE;
        if (const float air = s.air * metres; air > 1) // Air absorption: 3 dB at 4 kHz after 100 m and at 8 kHz after 30 m.
            p.treble = std::min(p.treble, 63400 * std::pow(air, -.6f));
        if (echo.volume > 0) // The reverberant field falls more slowly with distance than the direct sound.
            p.echo = std::sqrt(p.volume) * s.echo * (1 - c.echo);
        if (c.direct > 0) {
            p.volume *= 1 + (muffle.volume - 1) * c.direct;
            p.treble = std::min(p.treble, TREBLE * std::pow(muffle.treble / TREBLE, c.direct));
        }
        const auto toListener = unit(away, unit(c.facing, {0, 0, -1}));
        if (s.cone.inner < s.cone.outer || s.cone.outer < std::numbers::pi_v<float>) {
            const float angle = std::acos(std::clamp(glm::dot(toListener, unit(c.facing, toListener)), -1.f, 1.f));
            const float out = angle <= s.cone.inner ? 0 : angle >= s.cone.outer ? 1 : (angle - s.cone.inner) / (s.cone.outer - s.cone.inner);
            p.volume *= 1 + (s.cone.volume - 1) * out;
            p.treble = std::min(p.treble, TREBLE * std::pow(s.cone.treble / TREBLE, out));
        }
        if (s.doppler > 0) {
            const float source = glm::dot(c.velocity, toListener) * s.doppler, listener = glm::dot(earsVelocity, toListener) * s.doppler;
            // Near the speed of sound the pitch grows without end, so it stops at what the mixer can resample.
            constexpr float most = core::FASTEST;
            p.pitch = std::clamp((SOUND - listener) / std::max(SOUND - source, SOUND / most), 1 / most, most);
        }
        // The channels of a stereo file are placed at both sides of the source, as seen by the listener.
        const auto offset = at - ears.position;
        const auto side = unit(glm::cross(offset, up), right) * s.size;
        for (int channel = 0; channel < 2; ++channel) {
            const bool stereo = files[c.file].channels == 2;
            const auto way = stereo ? offset + side * (channel ? 1.f : -1.f) : offset;
            const auto near01 = way / std::max({glm::length(way), s.size, 1e-3f});
            p.way[channel][0] = glm::dot(near01, right), p.way[channel][1] = glm::dot(near01, up), p.way[channel][2] = glm::dot(near01, forward);
        }
        return p;
    }
    // Update all positions, once a frame.
    void place(float seconds) {
        const auto follow = [&](const glm::vec3& at, glm::vec3& last, glm::vec3& velocity) {
            if (seconds > 0)
                // A faster move is a jump and gives no Doppler shift.
                if (const auto now = (at - last) / seconds; glm::length(now) < SOUND)
                    velocity += (now - velocity) * (1 - std::exp(seconds / -.05f));
            last = at;
        };
        const bool jump = std::exchange(shot, ears.shot) != ears.shot;
        if (jump)
            earsLast = ears.body.value_or(ears.position);
        else
            follow(ears.body.value_or(ears.position), earsLast, earsVelocity);
        const float glide = jump ? 0 : seconds > 0 ? std::clamp(seconds, .005f, .1f) : .016f;
        if (auto r = here(); r.volume != echo.volume || r.seconds != echo.seconds || r.treble != echo.treble || r.size != echo.size) {
            r.glide = glide;
            core::put(words, Op::room, r);
            echo = r;
        }
        listenThroughWalls(jump ? LONGEST : seconds);
        bool any = false;
        for (std::uint32_t i = 0; i < copies.size(); ++i) {
            auto& c = copies[i];
            if (!c.used || !c.placed)
                continue;
            any = true;
            follow(c.at, c.last, c.velocity);
            auto now = hear(i);
            const auto same = [&] {
                return std::equal(&now.way[0][0], &now.way[0][0] + 6, &c.heard.way[0][0]) && now.volume == c.heard.volume &&
                       now.treble == c.heard.treble && now.pitch == c.heard.pitch && now.echo == c.heard.echo;
            };
            if (same() || (now.volume == 0 && c.heard.volume == 0 && now.echo == 0 && c.heard.echo == 0))
                continue;
            now.seconds = glide;
            core::put(words, Op::place, now);
            c.heard = now;
        }
        if (any && !listened && (unheard += seconds) > 1) {
            listened = true; // Report it once.
            complain("listen()", "Sounds have a position, but no listener is set. Call listen(camera) every frame. Until then they are heard from the origin of the world");
        }
    }
    void chooseEars() {
        const bool now = config.headphones == Headphones::on || (config.headphones == Headphones::automatic && output.headphones);
        if (now != std::exchange(headphones, now))
            core::put(words, Op::ears, core::Ears{now, std::max(config.heard, 1u)});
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

    // Estimated level of a copy at the listener.
    float loud(const Copy& c) const {
        const auto& f = files[c.file];
        float volume = c.start.volume * std::pow(10.f, (f.stage == Info::Stage::ready ? f.loudness : -20) / 20) * (c.placed ? c.heard.volume : 1);
        bool levelled = f.stage != Info::Stage::ready || f.loudness <= -70;
        for (auto g = c.start.group;; g = buses[g].parent) {
            volume *= buses[g].volume;
            if (const float to = buses[g].level; to != 0 && !std::exchange(levelled, true)) // As in Core::attach.
                volume *= std::min(std::pow(10.f, (to - f.loudness) / 20), std::max(1.f, (config.ceiling > 0 ? config.ceiling : 1) / std::max(f.peak, 1e-3f)));
            if (!g)
                return volume;
        }
    }
    static bool less(std::pair<std::uint32_t, float> a, std::pair<std::uint32_t, float> b) { return a.first != b.first ? a.first < b.first : a.second < b.second; }
    // Applies the limits to a copy that is ready to start. False: it must not start.
    void turnAway(std::uint32_t file, const char* why) { refused[refusals++ % refused.size()] = {file, files[file].version, why, clock}; }
    static constexpr const char* TOO_MANY = "Its limit of copies was reached";
    bool admit(Copy& c) {
        const char* why = "";
        if (decide(c, why))
            return true;
        turnAway(c.name, why);
        return false;
    }
    bool decide(Copy& c, const char*& why) {
        leaving.clear();
        const std::pair mine{c.start.priority, loud(c)};
        const auto room = [&](Rule& rule, const auto& same) {
            if (!rule.limit)
                return true;
            const auto& limit = *rule.limit;
            why = "It was played again sooner than Limit::apart allows";
            if (clock - rule.last < double(limit.apart) - 1e-6)
                return false;
            why = TOO_MANY;
            std::uint32_t count = 0, victim = UINT32_MAX;
            for (std::uint32_t i = 0; i < copies.size(); ++i) {
                const auto& o = copies[i];
                if (&o == &c || !o.used || o.leaving || !same(o) || std::ranges::find(leaving, i) != leaving.end())
                    continue;
                ++count;
                if (victim == UINT32_MAX || (limit.stop == Limit::Stop::oldest ? o.order < copies[victim].order
                                                                               : less({o.start.priority, loud(o)}, {copies[victim].start.priority, loud(copies[victim])})))
                    victim = i;
            }
            if (count < std::max(limit.copies, 1u))
                return limit.copies > 0;
            if (limit.stop == Limit::Stop::none || (limit.stop == Limit::Stop::quietest && less(mine, {copies[victim].start.priority, loud(copies[victim])})))
                return false;
            leaving.push_back(victim);
            return true;
        };
        if (!room(files[c.file].rule, [&](const Copy& o) { return o.file == c.file; }))
            return false;
        if (c.name != c.file && !room(files[c.name].rule, [&](const Copy& o) { return o.name == c.name; }))
            return false;
        for (auto g = c.start.group;; g = buses[g].parent) {
            const auto inside = [&](const Copy& o) {
                for (auto at = o.start.group;; at = buses[at].parent) {
                    if (at == g)
                        return true;
                    if (!at)
                        return false;
                }
            };
            if (!room(buses[g].rule, inside)) {
                if (why == TOO_MANY)
                    why = "The limit of its group was reached";
                return false;
            }
            if (!g)
                break;
        }
        if (leaving.empty() && spare.size() < core::FADING) { // The free voices are used up.
            Rule all{Limit{.copies = config.voices}, -1e9};
            const auto before = leaving.size();
            const bool fits = room(all, [](const Copy&) { return true; });
            if (!fits || leaving.size() > before)
                complain(files[c.file].name, "All " + std::to_string(config.voices) + " voices are in use, so the least important sound stopped or did not start. Check for a loop that starts in every frame, or raise Config::voices");
            if (!fits)
                return why = "All voices were in use", false;
        }
        files[c.file].rule.last = files[c.name].rule.last = clock;
        for (auto g = c.start.group;; g = buses[g].parent) {
            buses[g].rule.last = clock;
            if (!g)
                break;
        }
        for (const auto i : leaving)
            ++replaced, turnAway(copies[i].name, "It was replaced by a newer sound"), letGo(i, .008f);
        return true;
    }

    // tune: not zero for a layer of music.
    Voice start(Sound sound, const Play& options, std::uint32_t tuneOf, const std::shared_ptr<const Driven>& driven = {}, std::uint32_t loop = 0, float value = 0) {
        const auto* f = find(sound);
        if (!f) {
            complain("", "play() was called with a sound that was unloaded or belongs to another Mixer");
            return {};
        }
        const auto name = sound.slot;
        if (!f->members.empty()) {
            sound = choose(files[name]);
            f = find(sound);
            if (!f)
                return {}; // None of its files could be read, which was reported.
        }
        if (f->stage == Info::Stage::failed)
            return {}; // Its problem was reported when it was read.
        if (options.at && !(finite(*options.at) && finite(options.facing))) {
            complain(f->name, "Play::at or Play::facing is not finite. The sound was skipped");
            return {};
        }
        if (spare.empty()) // All spare voices are still fading out.
            return turnAway(name, "All voices were in use"), ++skipped, Voice{};
        const auto index = spare.back();
        spare.pop_back();
        auto& c = copies[index];
        c.version = std::max(1u, c.version + 1);
        c.used = true, c.leaving = c.watched = false, c.age = 0, c.began = clock, c.waited = 0;
        c.file = sound.slot, c.name = name, c.slot = f->slot, c.samples = f->samples, c.order = ++order;
        c.volume = clean(options.volume, 0, LOUDEST, 1), c.pitch = clean(options.pitch, 1.f / 16, 8, 1), c.treble = options.treble;
        c.louder = c.higher = 1;
        if (const auto& vary = files[name].vary; vary && !tuneOf) // Layers of music must stay in sync.
            c.higher = 1 + (draw() * 2 - 1) * vary->pitch, c.louder = 1 - draw() * vary->volume;
        c.driven = driven, c.loop = loop, c.value = value;
        c.others.clear();
        const auto group = options.group.index < buses.size() ? options.group.index : groups::effects.index;
        auto priority = options.priority;
        for (auto g = group; priority >= Priority::automatic; g = buses[g].parent)
            priority = buses[g].priority < Priority::automatic || g ? buses[g].priority : Priority::normal;
        c.start = {.voice = index,
                   .version = c.version,
                   .sound = f->slot,
                   .soundVersion = f->samples,
                   .group = group,
                   .loop = options.loop,
                   .held = options.paused,
                   .pan = clean(options.pan, -1, 1, 0),
                   .fade = clean(options.fade, 0, LONGEST, 0),
                   .delay = clean(options.delay, 0, LONGEST, 0),
                   .from = clean(options.from, 0, std::numeric_limits<float>::max(), 0),
                   .priority = std::uint32_t(priority),
                   .tune = tuneOf,
                   .when = std::uint32_t(std::min(options.when, When::end))};
        settle(c);
        c.placed = options.at.has_value();
        c.space = options.space;
        auto& s = c.space;
        s.close = clean(s.close, .01f, 1e6f, 1), s.reach = std::max(clean(s.reach, .01f, 1e9f, 50), s.close * 1.001f);
        s.curve = s.curve ? s.curve : curves::natural;
        s.size = clean(s.size, 0, 1e6f, .5f), s.doppler = clean(s.doppler, 0, 10, 0), s.air = clean(s.air, 0, 1000, 1);
        s.cone.inner = clean(s.cone.inner, 0, 4, 4), s.cone.outer = std::max(clean(s.cone.outer, 0, 4, 4), s.cone.inner);
        s.cone.volume = clean(s.cone.volume, 0, LOUDEST, 1), s.cone.treble = clean(s.cone.treble, 60, TREBLE, TREBLE);
        s.echo = clean(s.echo, 0, LOUDEST, 1);
        c.at = c.last = options.at.value_or(glm::vec3(0)), c.facing = options.facing, c.velocity = glm::vec3(0);
        c.asked = -1, c.direct = c.echo = c.further = c.directTo = c.echoTo = c.furtherTo = 0, c.aside = c.asideTo = glm::vec3(0);
        if (c.placed) {
            if (walls && s.walls && glm::distance(c.at, ears.body.value_or(ears.position)) < s.reach)
                ask(index);
            c.heard = hear(index);
        }
        if (!admit(c)) {
            c.used = false, spare.push_back(index), ++skipped;
            return {};
        }
        if (name != sound.slot) // A copy that was turned away does not count as the last choice.
            files[name].recent = {sound.slot, files[name].recent[0]};
        begin(index);
        return {index, c.version, owner};
    }

    // Starts the requested music when every layer is loaded, all layers at the same sample.
    void playMusic(bool live) {
        if (coming && !coming->started) {
            auto& c = *coming;
            const auto loading = [&](const Sound& f) { const auto* file = find(f); return file && file->stage == Info::Stage::loading; };
            if (std::ranges::any_of(c.files, loading))
                return;
            const auto good = [&](const Sound& f) { const auto* file = find(f); return file && file->stage == Info::Stage::ready; };
            if (c.tune && std::ranges::none_of(c.files, good)) { // Reported already. The current piece plays on.
                coming.reset();
                return;
            }
            c.started = true;
            for (std::size_t i = 0; i < c.files.size(); ++i)
                c.voices.push_back(!good(c.files[i]) ? Voice{} : start(c.files[i], {.volume = c.about.layers[i].volume, .loop = c.about.loop, .fade = how.fade, .group = groups::music}, c.tune));
            core::put(words, Op::change, changeTo(c, how));
        }
        if (coming && (!live || snapshot.tune == coming->tune)) {
            leave(live);
            tune = std::exchange(coming, std::nullopt);
            if (!tune->tune)
                tune.reset();
        }
        if (tune && std::ranges::none_of(tune->voices, [&](Voice v) { return find(v) != nullptr; })) { // Played to its end.
            auto again = std::exchange(tune, std::nullopt);
            // Its voices ended while another change was pending.
            if (again->about.loop && !coming && std::ranges::any_of(again->voices, [](Voice v) { return bool(v); }))
                ask(again->about, {When::now, how.fade});
        }
    }
    void leave(bool live) {
        if (tune)
            for (const auto v : tune->voices)
                if (auto* c = find(v)) {
                    c->leaving = true;
                    if (!live)
                        end(v.slot);
                }
    }
    static core::Change changeTo(const Piece& p, const Change& h) {
        return {p.tune, std::uint32_t(std::min(h.when, When::end)), h.fade, h.along, p.about.tempo, p.about.beats, p.about.first};
    }
    void ask(const Music& piece, const Change& change) {
        const auto same = [&](const std::optional<Piece>& p) {
            return p && std::ranges::equal(p->about.layers, piece.layers, {}, &Layer::file, &Layer::file);
        };
        if (coming ? same(coming) : same(tune))
            return;
        if (coming && coming->started) // Not begun, or just begun. The mixer ends it with the next change.
            for (const auto v : coming->voices)
                if (auto* c = find(v))
                    c->leaving = true;
        how = {change.when, clean(change.fade, 0, LONGEST, 1), change.along};
        if (coming && same(tune)) { // The current piece was requested again.
            coming.reset();
            core::put(words, Op::change, changeTo(*tune, {When::now, how.fade}));
            return;
        }
        Piece p;
        p.about = piece;
        p.about.tempo = clean(piece.tempo, 0, 10000, 0), p.about.beats = std::clamp(piece.beats, 1u, 1024u), p.about.first = clean(piece.first, 0, LONGEST, 0);
        for (const auto& l : piece.layers)
            if (const auto file = named(l.file); file.owner && !files[file.slot].members.empty())
                p.files.push_back(choose(files[file.slot]));
            else
                p.files.push_back(file);
        if (!piece.layers.empty()) {
            if (std::ranges::none_of(p.files, [](const Sound& f) { return f.owner != 0; })) {
                coming.reset();
                return; // Reported by named().
            }
            p.tune = ++tunes ? tunes : ++tunes;
        }
        coming = std::move(p);
    }

    // A free sample slot in the mixer, or UINT32_MAX.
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
        stamp(f);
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
        if (f.stage == Info::Stage::ready) { // The old samples stay until the new ones are valid.
            if (f.nextSlot != UINT32_MAX)
                leaveSlot(f.nextSlot, true);
            f.nextSlot = slot, f.nextSamples = version;
        } else {
            if (f.samples && f.stage == Info::Stage::loading)
                leaveSlot(f.slot, true);
            f.slot = slot, f.samples = version, f.stage = Info::Stage::loading;
        }
        source.whole = clean(config.stream, 0, 1e9f, 20), source.most = config.memory;
        backend->load(slot, version, std::move(source));
        collect(); // The offline mixer has read it already.
    }

    // The loaded file of a name. Reads it on first use. Null after a reported problem.
    std::string missing(const std::string& name) const {
        std::string message = folder.empty() ? "No sound of that name was loaded" : "There is no such file in " + folder.generic_string();
        std::string_view closest;
        std::size_t best = name.size() / 2 + 1;
        const auto consider = [&](const std::string& other) {
            if (const auto d = edits(name, other); d < best || (d == best && !closest.empty() && other < closest))
                best = d, closest = other;
        };
        for (const auto& [other, path] : listed)
            consider(other);
        for (const auto& [other, index] : names)
            consider(other);
        for (const auto& [other, members] : families)
            consider(other);
        if (!closest.empty())
            message += ". Did you mean \"" + std::string(closest) + "\"";
        return message;
    }
    static void stamp(File& f) {
        std::error_code ignored;
        f.size = f.path.empty() ? 0 : std::filesystem::file_size(f.path, ignored);
        f.saved = f.path.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(f.path, ignored);
    }
    Sound named(std::string_view text) {
        const auto name = lower(std::string(text));
        if (const auto it = names.find(name); it != names.end())
            return {it->second, files[it->second].version, owner};
        const auto it = listed.find(name);
        if (it == listed.end())
            if (const auto family = families.find(name); family != families.end())
                return gather(name, family->second);
        if (it == listed.end()) {
            complain(text, missing(name));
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

    static std::string about(float value, const char* unit) {
        char text[32];
        std::snprintf(text, sizeof text, std::abs(value) < 10 ? "%.1f%s" : "%.0f%s", double(value), unit);
        return text;
    }
    float strength(const Copy& c) const { return std::max(20 * std::log10(std::max(loud(c), 1e-6f)), -120.f); }
    // The first reason why a copy is silent. Empty: it is audible.
    std::string silence(std::uint32_t index) const {
        const auto& c = copies[index];
        if (output.status != Status::playing && output.status != Status::offline)
            return output.reason.empty() ? std::string("The sound is ") + statusName(output.status) : output.reason;
        if (!slots[c.slot].ready)
            return "It is still loading";
        if (c.start.held)
            return "It is paused";
        for (auto g = c.start.group;; g = buses[g].parent) {
            if (buses[g].held)
                return "Its group \"" + buses[g].name + "\" is paused";
            if (!g)
                break;
        }
        if (c.start.delay > 0)
            return "It starts in " + about(c.start.delay, " s, because of Play::delay");
        if (c.start.tune && coming && c.start.tune == coming->tune)
            return "It waits for the change of music, see Change::when";
        if (index / 32 < snapshot.mixed.size() && snapshot.mixed[index / 32] >> (index % 32) & 1)
            return {};
        if (c.start.when)
            return "It waits for its start in the music, see Play::when";
        if (c.volume <= 0)
            return "Its volume is 0";
        if (c.start.volume <= 0)
            return "Its curve gives volume 0 at the value " + about(c.value, "");
        for (auto g = c.start.group;; g = buses[g].parent) {
            if (buses[g].volume <= 0)
                return "The volume of its group \"" + buses[g].name + "\" is 0";
            if (!g)
                break;
        }
        if (c.placed) {
            const float metres = glm::distance(ears.body.value_or(ears.position), c.at);
            if (c.space.curve(metres, c.space.close, c.space.reach) <= .001f)
                return "It is " + about(metres, " m away and reaches ") + about(c.space.reach, " m");
            if (c.direct > .5f)
                return "An obstacle between it and the listener occludes it";
        }
        if (clock - c.began < .1) // The mixer reports with a delay.
            return "It has just started";
        if (snapshot.heard < config.heard)
            return "It is too quiet to be heard, at " + about(strength(c), " dB");
        return "Louder or more important sounds use all " + std::to_string(config.heard) + " voices that are mixed. Raise its priority or Config::heard";
    }
    // One name for several files.
    Sound gather(const std::string& name, const std::vector<std::string>& from) {
        std::vector<Sound> members;
        for (const auto& file : from)
            if (const auto sound = named(file); sound.owner) {
                const auto& inner = files[sound.slot].members;
                if (inner.empty())
                    members.push_back(sound);
                else
                    members.insert(members.end(), inner.begin(), inner.end());
            }
        if (members.empty())
            return {}; // Reported by named().
        std::uint32_t index = 0;
        if (const auto it = names.find(name); it != names.end())
            index = it->second;
        else {
            while (index < files.size() && files[index].used)
                ++index;
            if (index == files.size())
                files.emplace_back();
            const auto version = files[index].version + 1;
            files[index] = {};
            files[index].version = version, files[index].used = true, files[index].name = name, files[index].stage = Info::Stage::ready;
            names.emplace(name, index);
        }
        files[index].members = std::move(members);
        files[index].recent = {UINT32_MAX, UINT32_MAX};
        return {index, files[index].version, owner};
    }
    float draw() { return float(chance() % 10001) / 10000; } // Random value from 0 to 1, the same on every platform.
    // Chooses the file of this play. A loaded one is preferred to one that still loads.
    Sound choose(File& f) {
        std::vector<std::uint32_t> can, late;
        for (std::uint32_t i = 0; i < f.members.size(); ++i)
            if (const auto* member = find(f.members[i]); member && member->stage != Info::Stage::failed)
                (member->stage == Info::Stage::ready ? can : late).push_back(i);
        if (can.empty())
            can = std::move(late);
        // Excludes the last choice, and the last two from four members on. With three that would fix the order.
        for (std::size_t i = 0, most = can.size() > 3 ? 2 : 1; i < most && can.size() > 1; ++i)
            std::erase_if(can, [&](auto k) { return f.members[k].slot == f.recent[i]; });
        return can.empty() ? Sound{} : f.members[can[chance() % can.size()]];
    }
    // Combines the values of the caller, of vary() and of the curves of drive().
    static void settle(Copy& c) {
        const auto* loop = c.driven ? &(*c.driven)[c.loop] : nullptr;
        const auto at = [&](const Curve Loop::* curve, float otherwise) { return loop ? (loop->*curve).at(c.value, otherwise) : otherwise; };
        c.start.volume = clean(c.volume * c.louder * at(&Loop::volume, 1), 0, LOUDEST, 1);
        c.start.pitch = clean(c.pitch * c.higher * at(&Loop::pitch, 1), 1.f / 16, 8, 1);
        c.start.treble = octaves(std::min(c.treble, at(&Loop::treble, TREBLE)));
    }
    void glide(Op op, std::uint32_t index, float to, float seconds) {
        core::put(words, op, core::Glide{index, copies[index].version, to, clean(seconds, 0, LONGEST, 0)});
    }
    // Applies f to a voice and to all loops that belong to it.
    template <class F>
    bool each(Voice v, F&& f) {
        auto* c = find(v);
        if (!c)
            return false;
        f(v.slot);
        for (const auto o : c->others)
            if (find(o))
                f(o.slot);
        return true;
    }
    void letGo(std::uint32_t index, float fade) {
        each({index, copies[index].version, owner}, [&](std::uint32_t i) {
            copies[i].leaving = true;
            core::put(words, Op::stop, core::Stop{i, copies[i].version, fade});
        });
    }

    void end(std::uint32_t index) {
        auto& c = copies[index];
        if (!c.used)
            return;
        files[c.file].ended = files[c.name].ended = clock;
        c.used = false;
        spare.push_back(index);
        c.driven.reset();
        for (const auto o : std::exchange(c.others, {}))
            if (const auto* other = find(o); other && !other->leaving)
                letGo(o.slot, .02f);
        // The last copy of replaced samples releases them.
        auto& s = slots[c.slot];
        if (s.used && s.leaving && s.version == c.samples &&
            std::ranges::none_of(copies, [&](const Copy& o) { return o.used && o.slot == c.slot && o.samples == c.samples; }))
            core::put(drops, Op::drop, core::Drop{c.slot, s.version});
    }

    // Requests the mouth shapes of a copy, now or when its file is loaded, and the report of its position.
    void listenTo(std::uint32_t index) {
        auto& c = copies[index];
        auto& s = slots[c.slot];
        s.speech = c.watched = true;
        if (s.ready && !s.leaving && !std::exchange(s.heard, true))
            backend->hear(c.slot, s.version);
        core::put(words, Op::watch, core::Watch{index, c.version});
    }
    [[nodiscard]] bool speaks(std::uint32_t group) const {
        for (; group; group = buses[group].parent)
            if (group == groups::speech.index)
                return true;
        return false;
    }

    void collect() {
        spoken.clear();
        backend->spoken(spoken);
        for (const auto& part : spoken) // Parts arrive in order, after the report that the file is ready.
            if (part.sound < slots.size() && slots[part.sound].version == part.version && slots[part.sound].mouth.size() == std::size_t(part.first) * Mouth::SHAPES)
                slots[part.sound].mouth.insert(slots[part.sound].mouth.end(), part.shapes.begin(), part.shapes.end());
        loaded.clear();
        events.clear();
        backend->poll(loaded, events, snapshot);
        for (auto& l : loaded) {
            if (l.sound >= slots.size() || slots[l.sound].version != l.version)
                continue;
            auto& s = slots[l.sound];
            const bool full = l.problem.empty() && bytes + l.bytes > config.memory;
            if (full)
                l.problem = "Its " + std::to_string((l.bytes + 524288) >> 20) + " MB and the " + std::to_string((bytes + 524288) >> 20) + " MB of the loaded sounds exceed the " +
                            std::to_string((config.memory + 524288) >> 20) + " MB of Config::memory. Unload sounds or raise it";
            const auto file = std::ranges::find_if(files, [&](const File& f) {
                return f.used && ((f.slot == l.sound && f.samples == l.version) || (f.nextSlot == l.sound && f.nextSamples == l.version));
            });
            const bool next = file != files.end() && file->nextSlot == l.sound;
            if (!l.problem.empty()) {
                if (full) // The mixer holds the samples. The slot is free again after their Dropped event.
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
                    complain(file->name, next ? l.problem + ". The previous version keeps playing" : l.problem);
                    if (next)
                        file->nextSlot = UINT32_MAX;
                    else
                        file->stage = Info::Stage::failed, file->problem = l.problem;
                }
                continue;
            }
            s.ready = true, s.bytes = l.bytes, s.frames = l.frames;
            if (s.speech && !std::exchange(s.heard, true))
                backend->hear(l.sound, l.version);
            bytes += l.bytes;
            if (s.leaving) // Unloaded while it was being read.
                core::put(drops, Op::drop, core::Drop{l.sound, s.version});
            if (next) {
                const auto old = file->slot;
                file->slot = l.sound, file->samples = l.version, file->nextSlot = UINT32_MAX;
                leaveSlot(old, false);
            }
            if (file != files.end()) {
                file->stage = Info::Stage::ready;
                file->frames = l.frames, file->channels = l.channels, file->rate = l.rate, file->bytes = l.bytes;
                file->loudness = l.loudness, file->peak = l.peak, file->format = l.format, file->streamed = l.streamed;
            }
        }
        if (snapshot.crowded)
            complain("", "More than " + std::to_string(config.streams) + " streamed files play at once, so some are silent. Raise Config::streams, or raise Config::stream to keep files in memory");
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
                turnAway(copies[e.voice].name, "It was still loading half a second after it was played"), complain(files[copies[e.voice].file].name, "It was still loading half a second after it was played, so it was skipped. Call load() before it is needed");
            end(e.voice);
        }
    }

    // Advances the time of every copy, for a browser that opens its output later or loses it for a while. Without a
    // running mixer a one-shot sound ends here.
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
            if (c.start.tune && (!live || (coming && c.start.tune == coming->tune))) // Music waits while nothing plays it.
                continue;
            float left = seconds;
            const float waited = std::min(c.start.delay, left);
            c.start.delay -= waited, left -= waited;
            if (!s.ready) {
                if (!live && !c.start.loop && (c.waited += left) > .5f)
                    end(i); // The mixer also drops a one-shot sound that starts late.
                continue;
            }
            if (left <= 0)
                continue;
            c.age += double(left) * std::min(double(c.start.pitch) * (c.placed ? double(c.heard.pitch) : 1.), double(core::FASTEST));
            const double length = double(s.frames) / core::RATE;
            if (!live && !c.start.loop && double(c.start.from) + c.age >= length)
                end(i);
        }
    }

    void flush() {
        if (!backend->live())
            words.clear(); // introduce() and begin() send the full state when a mixer runs.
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
        f.members.clear();
        m.read(f, {{}, std::move(data)});
        sound = {it->second, f.version, m.owner};
    } else {
        sound = m.add(name, {{}, std::move(data)});
        m.regather(m.enlist(name));
    }
    m.flush();
    return sound;
}
bool Mixer::unload(Sound sound) {
    auto& m = *impl;
    auto* f = m.find(sound);
    if (!f)
        return false;
    if (!f->members.empty()) {
        for (const auto member : std::exchange(f->members, {}))
            unload(member);
    } else if (f->stage != Info::Stage::failed)
        m.leaveSlot(f->slot, true);
    f->used = false;
    std::erase_if(m.names, [&](const auto& entry) { return entry.second == sound.slot; });
    if (f->path.empty()) // Only files of the folder can be read again.
        for (auto& [stem, members] : m.families)
            if (std::erase(members, f->name) && !members.empty())
                m.regather(stem);
    std::erase_if(m.families, [](const auto& family) { return family.second.empty(); });
    m.flush();
    return true;
}
std::uint32_t Mixer::reload() {
    auto& m = *impl;
    if (m.folder.empty())
        return 0;
    m.list(std::filesystem::path(m.folder));
    std::uint32_t count = 0;
    for (std::uint32_t i = 0; i < m.files.size(); ++i) {
        auto& f = m.files[i];
        std::error_code gone;
        if (!f.used || f.path.empty() || !std::filesystem::is_regular_file(f.path, gone))
            continue; // A deleted file keeps its samples.
        const auto saved = f.saved;
        const auto size = f.size;
        Impl::stamp(f);
        if (f.saved == saved && f.size == size)
            continue;
        std::erase_if(m.problems, [&](const Problem& p) { return p.sound == f.name; });
        m.read(f, {f.path, {}}), ++count;
    }
    for (const auto& [name, members] : m.families) // step4.wav may be new.
        m.regather(name);
    m.flush();
    return count;
}
Info Mixer::info(Sound sound) const {
    const auto* f = impl->find(sound);
    if (!f) {
        Info gone;
        gone.stage = Info::Stage::failed, gone.problem = "This sound was unloaded";
        return gone;
    }
    if (!f->members.empty()) { // The first member gives the values, except the state.
        Info all = info(f->members[0]);
        all.name = f->name, all.stage = Info::Stage::failed, all.bytes = 0;
        for (const auto member : f->members)
            if (const auto one = info(member); one.stage != Info::Stage::failed) {
                all.bytes += one.bytes, all.problem = {};
                if (all.stage != Info::Stage::loading)
                    all.stage = one.stage;
            }
        return all;
    }
    return {f->name, f->stage, float(f->frames) / core::RATE, f->channels, f->rate, f->format, f->loudness, f->bytes, f->streamed, f->problem};
}
bool Mixer::ready() const {
    return std::ranges::none_of(impl->files, [](const auto& f) { return f.used && f.stage == Info::Stage::loading; });
}

Voice Mixer::play(std::string_view file, const Play& options) {
    const auto sound = impl->named(file);
    return sound.owner ? play(sound, options) : Voice{};
}
Voice Mixer::play(Sound sound, const Play& options) {
    const auto voice = impl->start(sound, options, 0);
    impl->flush();
    return voice;
}

void Mixer::music(std::string_view file, const Change& how) {
    music(Music{.layers = {{std::string(file)}}}, how);
}
void Mixer::music(const Music& piece, const Change& how) {
    impl->ask(piece, how);
    impl->playMusic(impl->backend->live() != 0);
    impl->flush();
}
void Mixer::stopMusic(const Change& how) {
    if (impl->tune || impl->coming)
        music(Music{}, how);
}
bool Mixer::layer(std::size_t index, float volume, float seconds) {
    auto& m = *impl;
    auto& piece = m.coming && m.coming->tune ? m.coming : m.tune;
    if (!piece || index >= piece->about.layers.size() || !std::isfinite(volume))
        return false;
    auto& now = piece->about.layers[index].volume;
    if (const float to = clean(volume, 0, LOUDEST, 1); to != std::exchange(now, to) && index < piece->voices.size())
        this->volume(piece->voices[index], to, seconds);
    return true;
}
float Mixer::beat() const {
    const auto& m = *impl;
    if (!m.tune || m.tune->about.tempo <= 0 || m.snapshot.tune != m.tune->tune)
        return 0;
    return std::max((float(m.snapshot.place) / core::RATE - m.output.latency - m.tune->about.first) * m.tune->about.tempo / 60, 0.f);
}

bool Mixer::vary(std::string_view text, const Vary& how) {
    auto& m = *impl;
    const auto name = lower(std::string(text));
    if (const auto it = m.names.find(name); !how.files.empty() && (m.listed.contains(name) || (it != m.names.end() && m.files[it->second].members.empty()))) {
        m.complain(text, "vary() was given a list of files under the name of an existing file. Use another name for the list");
        return false;
    }
    const auto sound = how.files.empty() ? m.named(name) : m.gather(name, how.files);
    m.flush();
    if (!sound.owner)
        return false;
    if (!how.files.empty())
        m.files[sound.slot].chosen = true;
    m.files[sound.slot].vary = Vary{{}, clean(how.pitch, 0, .9f, 0), clean(how.volume, 0, 1, 0)};
    return true;
}
Voice Mixer::drive(const Driven& sound, float value, const Play& options) {
    auto& m = *impl;
    const auto line = [](const Curve& c) {
        for (std::size_t i = 0; i < c.points.size(); ++i)
            if (!std::isfinite(c.points[i].x) || !std::isfinite(c.points[i].y) || (i && c.points[i].x < c.points[i - 1].x))
                return false;
        return true;
    };
    for (const auto& loop : sound)
        if (!line(loop.volume) || !line(loop.pitch) || !line(loop.treble)) {
            m.complain(loop.file, "A curve of drive() has points that are not finite or not in rising order");
            return {};
        }
    if (sound.empty() || !std::isfinite(value)) {
        m.complain("", sound.empty() ? "drive() was given no loops" : "The value given to drive() is not finite");
        return {};
    }
    const auto driven = std::make_shared<const Driven>(sound);
    auto play = options;
    play.loop = true;
    Voice first;
    for (std::uint32_t i = 0; i < sound.size(); ++i) {
        const auto file = m.named(sound[i].file);
        const auto voice = file.owner ? m.start(file, play, 0, driven, i, value) : Voice{};
        if (!voice)
            continue;
        if (!first)
            first = voice;
        else if (auto* c = m.find(first))
            c->others.push_back(voice);
    }
    m.flush();
    return first;
}
bool Mixer::drive(Voice voice, float value, float seconds) {
    auto& m = *impl;
    const auto* lead = m.find(voice);
    if (!lead || !lead->driven || !std::isfinite(value))
        return false;
    m.each(voice, [&](std::uint32_t i) {
        auto& c = m.copies[i];
        const auto old = c.start;
        c.value = value;
        Impl::settle(c);
        if (c.start.volume != old.volume)
            m.glide(Op::volume, i, c.start.volume, seconds);
        if (c.start.pitch != old.pitch)
            m.glide(Op::pitch, i, c.start.pitch, seconds);
        if (c.start.treble != old.treble)
            m.glide(Op::treble, i, c.start.treble, seconds);
    });
    m.flush();
    return true;
}
bool Mixer::stop(Voice voice, float fade) {
    if (!impl->find(voice))
        return false;
    impl->letGo(voice.slot, clean(fade, 0, LONGEST, .02f));
    impl->flush();
    return true;
}
void Mixer::stop(Group group, float fade) {
    auto& m = *impl;
    if (group == groups::music || group == groups::all)
        stopMusic({.when = When::now, .fade = fade});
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
    const bool found = impl->each(voice, [&](std::uint32_t i) {
        impl->copies[i].start.held = 1;
        core::put(impl->words, Op::hold, core::Hold{i, impl->copies[i].version, 1});
    });
    impl->flush();
    return found;
}
bool Mixer::resume(Voice voice) {
    const bool found = impl->each(voice, [&](std::uint32_t i) {
        impl->copies[i].start.held = 0;
        core::put(impl->words, Op::hold, core::Hold{i, impl->copies[i].version, 0});
    });
    impl->flush();
    return found;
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
    if (!std::isfinite(volume))
        return false;
    const bool found = impl->each(voice, [&](std::uint32_t i) {
        auto& c = impl->copies[i];
        c.volume = clean(volume, 0, LOUDEST, 1);
        Impl::settle(c);
        impl->glide(Op::volume, i, c.start.volume, seconds);
    });
    impl->flush();
    return found;
}
void Mixer::volume(Group group, float volume, float seconds) {
    if (group.index >= impl->buses.size() || !std::isfinite(volume))
        return;
    auto& bus = impl->buses[group.index];
    bus.volume = clean(volume, 0, LOUDEST, 1);
    core::put(impl->words, Op::group, core::Group{group.index, bus.parent, bus.volume, clean(seconds, 0, LONGEST, 0)});
    impl->flush();
}
std::array<float, 15> Mixer::lips(Voice voice) {
    static_assert(Mouth::SHAPES == 15);
    auto& m = *impl;
    std::array<float, 15> shut{1};
    const auto* c = m.find(voice);
    if (!c)
        return shut;
    const auto& s = m.slots[c->slot];
    if (!c->watched)
        m.listenTo(voice.slot), m.flush();
    if (s.mouth.empty() || c->start.held || m.held(c->start.group) || c->start.delay > 0)
        return shut;
    // Playback position in the file as it is heard now. Without a running mixer, for example before the first click on
    // a page, the time since play().
    constexpr double AHEAD = .05; // Lead of the mouth over the sound, in seconds. Includes the smoothing of Face.
    double at = double(c->start.from) + c->age;
    if (m.session) {
        const auto w = std::ranges::lower_bound(m.snapshot.watched, voice.slot, {}, &core::Watched::voice);
        if (w == m.snapshot.watched.end() || w->voice != voice.slot || w->version != voice.version) // It has just started.
            return shut;
        if (m.snapshot.resting)
            return shut;
        at = double(w->frame) / core::RATE - double(m.output.latency) * double(c->start.pitch);
    }
    at = (at + AHEAD) / double(Mouth::STEP); // The first step is at time 0.
    const auto steps = s.mouth.size() / Mouth::SHAPES;
    if (at >= double(steps) || at < 0)
        return shut;
    const auto first = std::size_t(at), next = std::min(first + 1, steps - 1);
    const float f = float(at - double(first));
    for (std::size_t i = 0; i < shut.size(); ++i)
        shut[i] = glm::mix(float(s.mouth[first * Mouth::SHAPES + i]), float(s.mouth[next * Mouth::SHAPES + i]), f) / 255;
    return shut;
}
float Mixer::volume(Group group) const {
    return group.index < impl->buses.size() ? impl->buses[group.index].volume : 0;
}
bool Mixer::pitch(Voice voice, float pitch, float seconds) {
    if (!std::isfinite(pitch))
        return false;
    const bool found = impl->each(voice, [&](std::uint32_t i) {
        auto& c = impl->copies[i];
        c.pitch = clean(pitch, 1.f / 16, 8, 1);
        Impl::settle(c);
        impl->glide(Op::pitch, i, c.start.pitch, seconds);
    });
    impl->flush();
    return found;
}
bool Mixer::treble(Voice voice, float hertz, float seconds) {
    if (!std::isfinite(hertz))
        return false;
    const bool found = impl->each(voice, [&](std::uint32_t i) {
        auto& c = impl->copies[i];
        c.treble = hertz;
        Impl::settle(c);
        impl->glide(Op::treble, i, c.start.treble, seconds);
    });
    impl->flush();
    return found;
}
void Mixer::treble(Group group, float hertz, float seconds) {
    if (group.index >= impl->buses.size() || !std::isfinite(hertz))
        return;
    const float to = impl->buses[group.index].treble = octaves(hertz);
    core::put(impl->words, Op::tone, core::Tone{group.index, to, clean(seconds, 0, LONGEST, 0)});
    impl->flush();
}
void Mixer::level(Group group, float lufs) {
    if (group.index >= impl->buses.size() || !std::isfinite(lufs))
        return;
    const float to = impl->buses[group.index].level = std::clamp(lufs, -70.f, 0.f);
    core::put(impl->words, Op::level, core::Level{group.index, to});
    impl->flush();
}
void Mixer::measure() {
    core::put(impl->words, Op::measure, core::Measure{});
    impl->flush();
}
bool Mixer::duck(Group group, Group under, const Duck& how) {
    auto& m = *impl;
    if (group.index >= m.buses.size() || under.index >= m.buses.size())
        return false;
    const auto about = [&] { return "duck(" + m.buses[group.index].name + ", " + m.buses[under.index].name + ")"; };
    for (auto g = under.index;; g = m.buses[g].parent) {
        if (g == group.index)
            return m.complain(about(), "The rule would also lower \"" + m.buses[under.index].name + "\", which belongs to \"" + m.buses[g].name + "\". Lower a group that does not contain it"), false;
        if (!g)
            break;
    }
    auto it = std::ranges::find_if(m.ducks, [&](const auto& d) { return d.volume != 1 && d.group == group.index && d.under == under.index; });
    if (it == m.ducks.end())
        it = std::ranges::find(m.ducks, 1.f, &core::Duck::volume);
    if (it == m.ducks.end())
        it = m.ducks.insert(it, core::Duck{});
    *it = {.duck = std::uint32_t(it - m.ducks.begin()),
           .group = group.index,
           .under = under.index,
           .volume = clean(how.volume, 0, LOUDEST, 1),
           .above = clean(how.above, 0, 1, .003f),
           .attack = clean(how.attack, 0, LONGEST, .15f),
           .hold = clean(how.hold, 0, LONGEST, .4f),
           .release = clean(how.release, 0, LONGEST, .8f),
           .from = clean(how.from, 0, 16000, 0)};
    m.buses[group.index].lane |= it->from > 0 && it->volume != 1;
    m.fit();
    core::put(m.words, Op::duck, *it);
    m.flush();
    return true;
}
bool Mixer::hold(Group group, float level) {
    auto& m = *impl;
    if (group.index >= m.buses.size())
        return false;
    auto& bus = m.buses[group.index];
    if (!(level > 0 && level <= 1))
        return m.complain("hold(" + bus.name + ")", "The level must be above 0 and at most 1, for example decibels(-6). 1 removes it"), false;
    if (level != std::exchange(bus.cap, level)) {
        bus.lane = true;
        m.fit();
        core::put(m.words, Op::cap, core::Cap{group.index, level});
        m.flush();
    }
    return true;
}
bool Mixer::save(std::string_view name, std::span<const Part> parts) {
    auto& m = *impl;
    auto it = std::ranges::find(m.mixes, name, &Impl::Mix::name);
    if (it == m.mixes.end())
        it = m.mixes.insert(it, {std::string(name), {}, 0}), m.fit();
    const auto index = std::uint32_t(it - m.mixes.begin());
    for (auto& p : it->parts) // Clear the parts of the previous version.
        core::put(m.words, Op::part, core::Part{index, p.group});
    it->parts.clear();
    for (const auto& p : parts) {
        if (p.group.index >= m.buses.size())
            continue;
        it->parts.push_back({index, p.group.index, clean(p.volume, 0, LOUDEST, 1), octaves(p.treble)});
        core::put(m.words, Op::part, it->parts.back());
    }
    m.flush();
    return true;
}
bool Mixer::blend(std::string_view name, float amount, float seconds) {
    auto& m = *impl;
    const auto it = std::ranges::find(m.mixes, name, &Impl::Mix::name);
    if (it == m.mixes.end()) {
        std::string known;
        for (const auto& mix : m.mixes)
            known += (known.empty() ? "" : ", ") + mix.name;
        return m.complain(name, known.empty() ? "No mix was saved. Call save() first" : "No mix of that name was saved. Saved mixes: " + known), false;
    }
    it->amount = clean(amount, 0, 1, 0);
    core::put(m.words, Op::blend, core::Blend{std::uint32_t(it - m.mixes.begin()), it->amount, clean(seconds, 0, LONGEST, 0)});
    m.flush();
    return true;
}
void Mixer::limit(std::string_view file, const Limit& limit) {
    this->limit(load(file), limit);
}
void Mixer::limit(Sound sound, const Limit& limit) {
    if (auto* f = impl->find(sound))
        f->rule.limit = limit, f->rule.limit->apart = clean(limit.apart, 0, LONGEST, 0);
}
void Mixer::limit(Group group, const Limit& limit) {
    if (group.index < impl->buses.size())
        impl->buses[group.index].rule.limit = limit, impl->buses[group.index].rule.limit->apart = clean(limit.apart, 0, LONGEST, 0);
}
void Mixer::priority(Group group, Priority priority) {
    if (group.index < impl->buses.size())
        impl->buses[group.index].priority = priority;
}
bool Mixer::playing(Voice voice) const {
    const auto* c = impl->find(voice);
    return c && !c->leaving;
}

bool Mixer::move(Voice voice, const glm::vec3& at) {
    return finite(at) && impl->each(voice, [&](std::uint32_t i) {
        auto& c = impl->copies[i];
        if (!std::exchange(c.placed, true))
            c.last = at, c.heard.volume = -1; // Forces its first position to be sent.
        c.at = at;
    });
}
bool Mixer::move(Voice voice, const glm::vec3& at, const glm::vec3& facing) {
    return finite(facing) && move(voice, at) && impl->each(voice, [&](std::uint32_t i) { impl->copies[i].facing = facing; });
}
void Mixer::listen(const Listener& listener) {
    auto& m = *impl;
    if (!finite(listener.position) || !finite(listener.forward) || !finite(listener.up) || (listener.body && !finite(*listener.body)))
        return m.complain("listen()", "The position or a direction of the listener is not finite. The previous listener is kept");
    m.forward = unit(listener.forward, {0, 0, -1});
    m.right = unit(glm::cross(m.forward, listener.up), unit(glm::cross(m.forward, m.up), m.right));
    m.up = glm::cross(m.right, m.forward);
    m.ears = listener;
    if (!std::exchange(m.listened, true))
        m.shot = ~listener.shot; // No smoothing to the first position.
}
void Mixer::listen(const render::Perspective& camera, std::uint64_t shot, std::optional<glm::vec3> body) {
    listen({camera.eye, camera.forward, camera.up, body, shot});
}
void Mixer::rooms(std::span<const Zone> zones, const Room& outside) {
    auto& m = *impl;
    const auto fit = [](Room r) {
        return Room{clean(r.seconds, .05f, 60, .8f), clean(r.volume, 0, LOUDEST, 0), clean(r.treble, 200, 20000, 5000), clean(r.size, 2, 37, 6)};
    };
    m.outside = fit(outside);
    m.zones.clear();
    for (auto z : zones) {
        if (!finite(z.at) || !finite(z.half) || !std::isfinite(z.turn)) {
            m.complain("rooms()", "The position or size of a zone is not finite. The zone was ignored");
            continue;
        }
        z.half = glm::abs(z.half), z.blend = clean(z.blend, 1e-3f, 1e6f, 2), z.room = fit(z.room);
        m.zones.push_back(z);
    }
}
void Mixer::walls(Walls query, const Muffle& how) {
    impl->walls = std::move(query);
    impl->muffle = {clean(how.volume, 0, 1, .3f), clean(how.treble, 60, TREBLE, 700), clean(how.every, 0, LONGEST, .15f), clean(how.glide, 0, 10, .1f), std::max(how.most, 1u)};
}
void Mixer::headphones(Headphones choice) {
    impl->config.headphones = choice;
    impl->chooseEars();
    impl->flush();
}

Group Mixer::group(std::string_view name, Group parent) {
    auto& m = *impl;
    const auto it = std::ranges::find(m.buses, name, &Impl::Bus::name);
    if (it != m.buses.end())
        return {std::uint32_t(it - m.buses.begin())};
    const auto index = std::uint32_t(m.buses.size());
    m.buses.push_back({std::string(name), parent.index < index ? parent.index : 0});
    m.fit();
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
    // The device can change between two reads, so one report is used for the whole frame.
    m.output = m.backend->state();
    const auto live = m.backend->live();
    if (live && live != m.session) { // A browser opened its output, or opened it again.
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
        if (m.tune)
            core::put(m.words, Op::change, Impl::changeTo(*m.tune, {When::now, .05f}));
        if (m.coming && m.coming->started)
            core::put(m.words, Op::change, Impl::changeTo(*m.coming, m.how));
    }
    m.session = live;
    const float passed = clean(seconds, 0, 1, 0);
    m.clock += double(passed);
    m.pass(passed, live != 0);
    m.playMusic(live != 0);
    m.chooseEars();
    m.place(passed);
    core::put(m.words, Op::beat, core::Beat{m.config.keepPlaying});
    m.flush();
}

State Mixer::state() const {
    const auto& m = *impl;
    const auto& output = m.output;
    State s;
    s.status = output.status, s.reason = output.reason, s.device = output.device, s.latency = output.latency, s.gaps = output.gaps;
    s.playing = std::uint32_t(m.copies.size() - m.spare.size());
    s.skipped = m.skipped, s.replaced = m.replaced;
    if (m.session) {
        s.heard = m.snapshot.heard, s.peak = m.snapshot.peak;
        s.limited = m.snapshot.reduction < 1 ? 20 * std::log10(std::max(m.snapshot.reduction, 1e-6f)) : 0.f;
        s.ducked = m.snapshot.duck < 1 ? 20 * std::log10(std::max(m.snapshot.duck, 1e-6f)) : 0.f;
        s.held = m.snapshot.cap < 1 ? 20 * std::log10(std::max(m.snapshot.cap, 1e-6f)) : 0.f;
        s.loudness = m.snapshot.loudness, s.loudnessNow = m.snapshot.recent;
        s.stalls = m.snapshot.stalls;
        if (m.tune && m.snapshot.tune == m.tune->tune)
            s.musicTime = std::max(float(m.snapshot.place) / core::RATE - output.latency, 0.f), s.beat = beat();
        s.time = (double(m.snapshot.clock[1]) * 4294967296. + m.snapshot.clock[0]) / core::RATE;
    }
    for (const auto& f : m.files)
        if (f.used && f.members.empty())
            ++s.sounds, s.loading += f.stage == Info::Stage::loading, s.failed += f.stage == Info::Stage::failed;
    s.bytes = m.bytes;
    s.headphones = m.headphones, s.channels = output.channels;
    if (m.tune)
        s.music = m.tune->about.layers[0].file;
    if (m.coming && m.coming->tune)
        s.musicNext = m.coming->about.layers[0].file;
    s.echo = m.echo.volume > 0 ? m.echo.seconds : 0;
    s.muffled = std::uint32_t(std::ranges::count_if(m.copies, [](const auto& c) { return c.used && c.placed && c.direct >= .1f; }));
    return s;
}
std::vector<Heard> Mixer::voices() const {
    const auto& m = *impl;
    std::vector<Heard> out;
    for (std::uint32_t i = 0; i < m.copies.size(); ++i) {
        const auto& c = m.copies[i];
        if (!c.used)
            continue;
        Heard h;
        h.voice = {i, c.version, m.owner}, h.file = m.files[c.file].name, h.group = m.buses[c.start.group].name, h.level = m.strength(c);
        if (c.placed)
            h.at = c.at, h.distance = glm::distance(m.ears.body.value_or(m.ears.position), c.at);
        h.why = m.silence(i);
        h.heard = h.why.empty();
        out.push_back(std::move(h));
    }
    std::ranges::stable_sort(out, [](const Heard& a, const Heard& b) { return a.heard != b.heard ? a.heard : a.level > b.level; });
    return out;
}
std::string Mixer::why(std::string_view text) const {
    const auto& m = *impl;
    const auto name = lower(std::string(text));
    std::uint32_t index = UINT32_MAX;
    if (const auto it = m.names.find(name); it != m.names.end())
        index = it->second;
    else {
        const auto path = m.listed.find(name);
        if (path == m.listed.end())
            return m.families.contains(name) ? "It was never played or loaded" : m.missing(name);
        for (std::uint32_t i = 0; i < m.files.size(); ++i)
            if (m.files[i].used && !path->second.empty() && m.files[i].path == path->second)
                index = i;
        if (index == UINT32_MAX)
            return path->second.empty() ? "Several files have this name. Add the extension" : "It was never played or loaded";
    }
    const auto& f = m.files[index];
    if (f.stage == Info::Stage::failed)
        return f.problem;
    const Impl::Copy* best = nullptr;
    std::string silent;
    for (std::uint32_t i = 0; i < m.copies.size(); ++i) {
        const auto& c = m.copies[i];
        if (!c.used || c.leaving || (c.file != index && c.name != index))
            continue;
        auto reason = m.silence(i);
        if (reason.empty())
            return "It is heard, at " + Impl::about(m.strength(c), " dB");
        if (!best || m.loud(c) > m.loud(*best))
            best = &c, silent = std::move(reason);
    }
    if (best)
        return silent;
    const auto ago = [&](double when) { return ", " + Impl::about(float(m.clock - when), " s ago"); };
    for (std::uint32_t k = 1; k <= std::min<std::size_t>(m.refusals, m.refused.size()); ++k)
        if (const auto& a = m.refused[(m.refusals - k) % m.refused.size()]; a.file == index && a.version == f.version && a.when >= f.ended)
            return a.why + ago(a.when);
    if (f.ended >= 0)
        return "It has ended" + ago(f.ended);
    return "It was never played";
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
           ",\"heard\":" + std::to_string(s.heard) + ",\"skipped\":" + std::to_string(s.skipped) + ",\"replaced\":" + std::to_string(s.replaced) + ",\"files\":" + std::to_string(s.sounds) + ",\"loading\":" + std::to_string(s.loading) +
           ",\"failed\":" + std::to_string(s.failed) + ",\"bytes\":" + std::to_string(s.bytes) + ",\"peak\":" + number(s.peak) +
           ",\"headphones\":" + (s.headphones ? "true" : "false") + ",\"channels\":" + std::to_string(s.channels) + ",\"echo\":" + number(s.echo) + ",\"muffled\":" + std::to_string(s.muffled) +
           ",\"limitedDb\":" + number(s.limited) + ",\"duckedDb\":" + number(s.ducked) + ",\"heldDb\":" + number(s.held) + ",\"loudness\":" + number(s.loudness) +
           ",\"loudnessNow\":" + number(s.loudnessNow) + ",\"time\":" + number(s.time) + ",\"stalls\":" + std::to_string(s.stalls) + ",\"music\":";
    quote(out, s.music);
    out += ",\"musicNext\":";
    quote(out, s.musicNext);
    out += ",\"musicTime\":" + number(s.musicTime) + ",\"beat\":" + number(s.beat) + ",\"voices\":[";
    const auto all = voices();
    for (std::size_t i = 0; i < std::min<std::size_t>(all.size(), 24); ++i) { // The quietest ones are left out.
        const auto& v = all[i];
        out += i ? ",{\"sound\":" : "{\"sound\":";
        quote(out, v.file);
        out += ",\"group\":";
        quote(out, v.group);
        out += ",\"db\":" + number(std::round(double(v.level) * 10) / 10);
        if (v.at)
            out += ",\"metres\":" + number(std::round(double(v.distance) * 10) / 10);
        out += ",\"heard\":" + std::string(v.heard ? "true" : "false");
        if (!v.heard)
            out += ",\"why\":", quote(out, v.why);
        out += "}";
    }
    out += "],\"away\":[";
    bool first = true;
    for (std::uint32_t k = 1; k <= std::min<std::size_t>(impl->refusals, impl->refused.size()); ++k) { // Newest first.
        const auto& a = impl->refused[(impl->refusals - k) % impl->refused.size()];
        if (!impl->files[a.file].used || impl->files[a.file].version != a.version)
            continue;
        out += std::exchange(first, false) ? "{\"sound\":" : ",{\"sound\":";
        quote(out, impl->files[a.file].name);
        out += ",\"why\":";
        quote(out, a.why);
        out += ",\"ago\":" + number(std::round((impl->clock - a.when) * 10) / 10) + "}";
    }
    out += "],\"problems\":[";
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
} // namespace raysynapse::sound
