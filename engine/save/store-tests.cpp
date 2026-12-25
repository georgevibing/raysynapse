// Saved games and settings on a disk: what is there after a crash at any moment, after damage, and when somebody
// else writes to the same place.
#include "save.hpp"
#include "storage.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <thread>

using namespace engine::save;
namespace fs = std::filesystem;

#define CHECK(...) \
    do { \
        if (!(__VA_ARGS__)) { \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
            std::exit(1); \
        } \
    } while (false)

namespace {
struct World {
    int day = 0;
    std::vector<std::uint32_t> cells;
};
void fields(Fields& f, World& w) { f("day", w.day), f("cells", w.cells); }
World world(int day, std::size_t cells = 200000) {
    World out{day, std::vector<std::uint32_t>(cells)};
    std::mt19937 random(unsigned(day) + 1);
    for (std::size_t i = 0; i < cells; ++i)
        out.cells[i] = i % 8 ? 7 : random();
    return out;
}
Parts parts(int day) {
    Parts out;
    out.put("world", world(day));
    out.put("note", std::string("day ") + std::to_string(day));
    return out;
}
int dayOf(const Parts& parts) {
    World w;
    std::string note;
    CHECK(parts.get("world", w) && parts.get("note", note));
    CHECK(w.cells == world(w.day).cells && note == "day " + std::to_string(w.day)); // All of one save, never a mixture.
    return w.day;
}

fs::path folder;
Store::Options options(unsigned version = 1) {
    Store::Options out;
    out.game = "Test", out.folder = folder, out.version = version;
    return out;
}
template <class Start> auto wait(Store& saves, Start start) { // Until the answer is there.
    bool there = false;
    start([&] { there = true; });
    int tries = 0;
    while (!there) {
        CHECK(++tries < 20000);
        saves.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
Result save(Store& saves, std::string_view slot, const Parts& parts, Facts facts = {}, bool force = false) {
    Result out;
    wait(saves, [&](auto ready) { saves.save(slot, parts, std::move(facts), [&, ready](const Result& r) { out = r, ready(); }, force); });
    return out;
}
Result autosave(Store& saves, const Parts& parts) {
    Result out;
    wait(saves, [&](auto ready) { saves.autosave(parts, {}, [&, ready](const Result& r) { out = r, ready(); }); });
    return out;
}
Loaded load(Store& saves, std::string_view slot) {
    Loaded out;
    wait(saves, [&](auto ready) { saves.load(slot, [&, ready](Loaded& l) { out = std::move(l), ready(); }); });
    return out;
}
std::vector<Entry> list(Store& saves) {
    std::vector<Entry> out;
    wait(saves, [&](auto ready) { saves.list([&, ready](const Result& r, std::span<const Entry> all) { CHECK(bool(r)); out.assign(all.begin(), all.end()), ready(); }); });
    return out;
}
Status simple(Store& saves, void (Store::*call)(std::string_view, Store::Done), std::string_view slot) {
    Status out{};
    wait(saves, [&](auto ready) { (saves.*call)(slot, [&, ready](const Result& r) { out = r.status, ready(); }); });
    return out;
}
Bytes read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto bytes = std::as_bytes(std::span(text));
    return {bytes.begin(), bytes.end()};
}
void write(const fs::path& path, std::span<const std::byte> bytes) {
    std::ofstream(path, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}
void clean() {
    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

void ordinary() {
    clean();
    Store saves(options());
    CHECK(list(saves).empty() && load(saves, "slot-1").status == Status::missing);
    Facts facts{.title = "The \"old\" pier", .place = "Harbour", .played = 3723.5, .kind = Kind::manual, .picture = {.width = 64, .height = 36, .pixels = {}}, .more = {}};
    facts.picture.pixels.assign(64 * 36 * 4, 200);
    facts.more["chapter"] = 3;
    CHECK(save(saves, "slot-1", parts(1), facts).status == Status::good);
    CHECK(save(saves, "slot-1", parts(2), facts).status == Status::good && saves.sinceSave() < 5);
    auto loaded = load(saves, "slot-1");
    CHECK(loaded.status == Status::good && dayOf(loaded.parts) == 2 && loaded.parts.names() == std::vector<std::string>{"note", "world"});
    const auto all = list(saves);
    CHECK(all.size() == 1 && all[0].slot == "slot-1" && all[0].title == facts.title && all[0].place == "Harbour" && all[0].played == 3723.5);
    CHECK(all[0].picture.pixels == facts.picture.pixels && all[0].picture.width == 64 && all[0].more.find("chapter")->get<int>() == 3);
    CHECK(all[0].status == Status::good && all[0].bytes == fs::file_size(folder / "slot-1.save") && all[0].at > 1700000000000);
    CHECK(fs::exists(folder / "slot-1.old") && !fs::exists(folder / "slot-1.new"));
    // Nonsense is refused with words.
    for (const char* name : {"", "Slot", "../up", "con", "com1", "a b"})
        CHECK(save(saves, name, parts(1)).status == Status::unavailable);
    // A part of a save, streamed in later, and one that did not change.
    World w;
    CHECK(!loaded.parts.get("nothing", w) && loaded.parts.has("world") && loaded.parts.remove("note") && !loaded.parts.remove("note"));
    loaded.parts.packed("raw", Bytes(3, std::byte(9)));
    loaded.parts.packed("empty", {});
    CHECK(save(saves, "slot-2", loaded.parts).status == Status::good);
    const auto second = load(saves, "slot-2").parts;
    CHECK(second.get("world", w) && w.day == 2 && second.packed("raw")->size() == 3 && second.packed("empty")->empty());
    // Deleted, brought back, and gone.
    CHECK(simple(saves, &Store::remove, "slot-1") == Status::good && load(saves, "slot-1").status == Status::missing && list(saves).size() == 1);
    CHECK(simple(saves, &Store::remove, "slot-1") == Status::missing && simple(saves, &Store::restore, "slot-1") == Status::good);
    CHECK(dayOf(load(saves, "slot-1").parts) == 2 && simple(saves, &Store::restore, "slot-1") == Status::missing);
    // Another device.
    Bytes file;
    wait(saves, [&](auto ready) { saves.take("slot-1", [&, ready](const Result& r, Bytes bytes) { CHECK(bool(r)); file = std::move(bytes), ready(); }); });
    const auto give = [&](Bytes bytes) {
        Status out{};
        wait(saves, [&](auto ready) { saves.give("slot-9", std::move(bytes), [&, ready](const Result& r) { out = r.status, ready(); }); });
        return out;
    };
    CHECK(give(file) == Status::good);
    const auto given = load(saves, "slot-9");
    CHECK(dayOf(given.parts) == 2 && given.entry.title == facts.title && given.entry.picture.pixels == facts.picture.pixels);
    file[file.size() / 2] ^= std::byte(1);
    CHECK(give(file) == Status::damaged && give({}) == Status::damaged && dayOf(load(saves, "slot-9").parts) == 2);
    write(folder / "notes.txt", Bytes(3));
    wait(saves, [&](auto ready) { saves.removeAll([ready](const Result& r) { CHECK(bool(r)); ready(); }); });
    CHECK(list(saves).empty() && fs::exists(folder / "notes.txt") && std::distance(fs::directory_iterator(folder), {}) == 1);
}

void inTurn() {
    clean();
    Store saves(options());
    CHECK(save(saves, "slot-1", parts(100)).status == Status::good);
    for (int day = 1; day <= 5; ++day) {
        CHECK(autosave(saves, parts(day)).status == Status::good);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    std::vector<int> days;
    for (const auto& entry : list(saves)) {
        days.push_back(dayOf(load(saves, entry.slot).parts));
        CHECK((entry.kind == Kind::automatic) == entry.slot.starts_with("auto-"));
    }
    CHECK(days == std::vector<int>{5, 4, 3, 100});
    // Another start of the game goes on with the oldest.
    Store later(options());
    CHECK(autosave(later, parts(6)).status == Status::good && dayOf(load(later, "auto-3").parts) == 6);
    // Many at once: the last one counts, and each is told.
    int good = 0, replaced = 0;
    for (int day = 10; day < 30; ++day)
        saves.save("slot-1", parts(day), {}, [&](const Result& r) { good += r.status == Status::good, replaced += r.status == Status::replaced; });
    CHECK(saves.busy());
    saves.finish();
    CHECK(!saves.busy() && good >= 1 && good + replaced == 20 && dayOf(load(saves, "slot-1").parts) == 29);
}

void somebodyElse() {
    clean();
    Store one(options()), two(options()), newer(options(2));
    CHECK(save(one, "slot-1", parts(1)).status == Status::good);
    CHECK(dayOf(load(two, "slot-1").parts) == 1 && save(two, "slot-1", parts(2)).status == Status::good);
    CHECK(save(one, "slot-1", parts(3)).status == Status::changed && dayOf(load(two, "slot-1").parts) == 2);
    CHECK(save(one, "slot-1", parts(3), {}, true).status == Status::good && dayOf(load(two, "slot-1").parts) == 3);
    // Both save by themselves, and nobody loses anything.
    for (int day = 1; day <= 4; ++day)
        CHECK(autosave(one, parts(day)).status == Status::good && autosave(two, parts(day + 10)).status == Status::good);
    // A newer version of the game.
    CHECK(save(newer, "slot-1", parts(8)).status == Status::good);
    CHECK(load(one, "slot-1").status == Status::newer && save(one, "slot-1", parts(9)).status == Status::newer && dayOf(load(newer, "slot-1").parts) == 8);
    const auto all = list(one);
    CHECK(std::ranges::find(all, "slot-1", &Entry::slot)->status == Status::newer);
}

// The program ends after every possible step on the disk. The save before or the new one is there, whole.
void crashes() {
    int newer = 0, steps = 0;
    for (int stop = 1; stop < 60; ++stop) {
        clean();
        {
            Store saves(options());
            CHECK(save(saves, "slot-1", parts(1)).status == Status::good && save(saves, "slot-1", parts(2)).status == Status::good);
            detail::stepsLeft = stop;
            saves.save("slot-1", parts(3), {}, [](const Result&) {});
            saves.finish();
            steps += detail::stepsLeft == 0;
            detail::stepsLeft = -1;
        }
        Store saves(options());
        const auto loaded = load(saves, "slot-1");
        const int day = dayOf(loaded.parts);
        CHECK(bool(loaded) && (day == 2 || day == 3));
        newer += day == 3;
        CHECK(list(saves).size() == 1 && save(saves, "slot-1", parts(4)).status == Status::good && dayOf(load(saves, "slot-1").parts) == 4);
    }
    CHECK(newer > 0 && steps > 5 && steps < 59);
}

void damage() {
    clean();
    {
        Store saves(options());
        CHECK(save(saves, "slot-1", parts(1)).status == Status::good && save(saves, "slot-1", parts(2)).status == Status::good);
    }
    const auto good = read(folder / "slot-1.save"), before = read(folder / "slot-1.old");
    std::mt19937 random(5);
    Store saves(options());
    for (int round = 0; round < 120; ++round) {
        auto bad = good;
        if (round % 3)
            bad[round % 3 == 1 ? random() % 400 : random() % bad.size()] ^= std::byte(1 + random() % 255);
        else
            bad.resize(random() % bad.size());
        write(folder / "slot-1.save", bad);
        const auto loaded = load(saves, "slot-1");
        CHECK(loaded.status == Status::recovered && dayOf(loaded.parts) == 1 && !loaded.message.empty() && loaded.entry.status == Status::recovered);
    }
    // The next save must not push the damaged one over the good one before it.
    CHECK(save(saves, "slot-1", parts(3)).status == Status::good && dayOf(load(saves, "slot-1").parts) == 3 && read(folder / "slot-1.old") == before);
    write(folder / "slot-1.save", Bytes(5)), write(folder / "slot-1.old", Bytes());
    CHECK(load(saves, "slot-1").status == Status::damaged);
    const auto all = list(saves);
    CHECK(all.size() == 1 && all[0].status == Status::damaged && all[0].slot == "slot-1");
    CHECK(save(saves, "slot-1", parts(4)).status == Status::good && load(saves, "slot-1").status == Status::good);
}

void secrets() {
    clean();
    auto with = options();
    with.seal = [](Bytes& bytes) {
        for (auto& byte : bytes)
            byte ^= std::byte(0x5A);
        bytes.push_back(std::byte(42));
    };
    with.open = [](Bytes& bytes) {
        if (bytes.empty() || bytes.back() != std::byte(42))
            return false;
        bytes.pop_back();
        for (auto& byte : bytes)
            byte ^= std::byte(0x5A);
        return true;
    };
    {
        Store saves(with);
        CHECK(save(saves, "slot-1", parts(1)).status == Status::good && dayOf(load(saves, "slot-1").parts) == 1);
    }
    Store without(options());
    World w;
    CHECK(!load(without, "slot-1").parts.get("world", w));
    CHECK(save(without, "slot-2", parts(1)).status == Status::good);
    Store saves(with);
    CHECK(load(saves, "slot-2").status == Status::damaged);
    auto small = options();
    small.largest = 1000;
    Store tight(small);
    CHECK(load(tight, "slot-1").status == Status::damaged && save(tight, "slot-3", parts(1)).status == Status::noSpace);
}

void settings() {
    clean();
    const Settings::Options where{.game = "Test", .studio = {}, .name = "settings", .device = false, .folder = folder};
    {
        Settings s(where);
        CHECK(s.get("volume", .8f) == .8f && s.get("name", "nobody") == "nobody" && !s.has("volume"));
        s.set("volume", .5f), s.set("name", "Ada \"the\" fast"), s.set("size", glm::ivec2(1920, 1080)), s.set("loud", 7);
        s.set("bag", std::map<std::string, int>{{"rope", 2}});
        CHECK(s.get("loud", 1, 0, 5) == 5 && s.get("volume", 1.f, 0.f, 1.f) == .5f);
    } // Written here.
    {
        Settings s(where), other(where);
        CHECK(s.problems().empty() && s.get("volume", .8f) == .5f && s.get("name", "") == "Ada \"the\" fast" && s.get("size", glm::ivec2(0)) == glm::ivec2(1920, 1080));
        CHECK(s.get("bag", std::map<std::string, int>())["rope"] == 2 && s.get("name", 3) == 3 && s.names().size() == 5);
        // Two copies of the game change different things.
        s.set("volume", .1f), other.set("fov", 90), other.remove("loud");
        CHECK(s.write() && other.write());
        s.set("volume", .2f);
        for (int i = 0; i < 300 && Settings(where).get("volume", 0.f) != .2f; ++i) {
            s.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    {
        Settings s(where);
        CHECK(s.get("volume", 0.f) == .2f && s.get("fov", 0) == 90 && !s.has("loud") && s.has("name"));
        // By hand, with one wrong value and one that nobody knows.
        const auto text = s.json();
        CHECK(!s.json("[1]") && s.json("{\"volume\": \"loud\", \"fov\": 70, \"later\": {\"a\": 1}}") && s.get("volume", .8f) == .8f && s.get("fov", 0) == 70);
        CHECK(s.json(text) && s.get("fov", 0) == 90 && !s.has("later"));
        s.set("fov", 91);
    }
    // Damaged: the ones before.
    write(folder / "settings.json", Bytes(40, std::byte('{')));
    {
        Settings s(where);
        CHECK(s.problems().size() == 1 && s.get("name", "") == "Ada \"the\" fast");
        s.clear();
    }
    Settings s(where);
    CHECK(s.names().empty());
    bool refused = false;
    try {
        Settings none({});
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
}
} // namespace

void inMemory() {
    clean();
    auto how = options();
    how.memory = true;
    Store saves(how);
    CHECK(save(saves, "slot-1", parts(1)).status == Status::good && save(saves, "slot-1", parts(2)).status == Status::good);
    CHECK(dayOf(load(saves, "slot-1").parts) == 2 && list(saves).size() == 1);
    const auto result = [&](auto&& call) {
        Status out = Status::unavailable;
        call([&](const Result& r) { out = r.status; });
        saves.finish();
        return out;
    };
    CHECK(result([&](auto done) { saves.remove("slot-1", done); }) == Status::good && list(saves).empty());
    CHECK(result([&](auto done) { saves.remove("slot-1", done); }) == Status::missing);
    CHECK(result([&](auto done) { saves.restore("slot-1", done); }) == Status::good && dayOf(load(saves, "slot-1").parts) == 2);
    for (int day = 10; day < 15; ++day) {
        CHECK(autosave(saves, parts(day)).status == Status::good);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    CHECK(list(saves).size() == 4 && dayOf(load(saves, list(saves)[0].slot).parts) == 14);
    CHECK(result([&](auto done) { saves.removeAll(done); }) == Status::good && list(saves).empty());
    CHECK(list(*std::make_unique<Store>(options())).empty() && (!fs::exists(folder) || fs::is_empty(folder)));
    {
        const Settings::Options where{.game = "Test", .folder = folder, .memory = true};
        Settings s(where);
        s.set("volume", .5f);
        CHECK(s.write() && s.get("volume", 1.f) == .5f && !Settings(where).has("volume"));
    }
    CHECK(!fs::exists(folder / "settings.json"));
}
int main() {
    folder = fs::temp_directory_path() / ("engine-save-tests-" + std::to_string(std::random_device()()));
    ordinary();
    inMemory();
    inTurn();
    somebodyElse();
    crashes();
    damage();
    secrets();
    settings();
    clean();
    std::puts("store tests passed");
}
