#pragma once
// Saved games. Each has a slot, a few facts for the list, and named parts with anything in them.
//
//     Store saves({.game = "Night Harbour", .studio = "Pier Nine"});
//     Parts parts;                        // Keep it as long as the game runs.
//
//     parts.put("player", player);        // Copies it now. Any type with fields, see fields.hpp.
//     saves.save("slot-1", parts, {.title = "The old pier", .played = seconds});
//     saves.load("slot-1", [&](Loaded& loaded) {
//         if (!loaded) return say(loaded.message);
//         parts = std::move(loaded.parts);
//         parts.get("player", player);
//     });
//     saves.update();                     // Once a frame. Calls what has finished.
//
// The game never waits: packing takes place at put, and the rest on a thread, or in small steps in the browser.
// A save is there completely or not at all, whatever goes wrong while it is written. Use a Store from one thread.

#include "fields.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::save {
namespace detail {
struct Part;
struct Core;
} // namespace detail

// What a save contains. A copy costs little: parts that did not change since the last save are the same ones, and
// neither packed nor compressed again. So a large world is one part for each region, and only live ones are put.
class Parts {
  public:
    template <class T> void put(std::string_view name, const T& value, Problems* problems = nullptr) { packed(name, pack(value, problems)); }
    // False when there is no such part, or when it is damaged. Then `value` is as before.
    template <class T> [[nodiscard]] bool get(std::string_view name, T& value, Problems* problems = nullptr) const {
        const auto bytes = packed(name);
        return bytes && unpack(*bytes, value, problems);
    }
    // Bytes of your own, in any format.
    void packed(std::string_view name, Bytes bytes);
    [[nodiscard]] std::optional<Bytes> packed(std::string_view name) const;

    [[nodiscard]] bool has(std::string_view name) const;
    bool remove(std::string_view name);
    [[nodiscard]] std::vector<std::string> names() const;
    [[nodiscard]] bool empty() const { return all.empty(); }
    void clear() { all.clear(); }

  private:
    friend struct detail::Core;
    std::vector<std::shared_ptr<detail::Part>> all; // In the order of their names.
};

enum class Status : std::uint8_t {
    good,
    recovered,   // The newest copy of the save is damaged, and the one before it was loaded. Tell the player.
    missing,     // Nothing is saved there.
    damaged,     // And no older copy is left.
    newer,       // A newer version of the game made it. It is not overwritten either.
    changed,     // Another tab, another copy of the game or a cloud service wrote to the slot in the meantime.
    replaced,    // Not written, because a newer save for the same slot came before its turn.
    noSpace,     // The disk is full, or what the browser gives to a site.
    unavailable, // The disk or the browser refuses. In a private window that is normal.
};
[[nodiscard]] const char* name(Status status);

struct Result {
    Status status = Status::good;
    std::string message; // One sentence for a log, or for a player when nothing better is there. Empty when good.
    explicit operator bool() const { return status == Status::good || status == Status::recovered; }
};

// A small picture for the list, such as 320 by 180.
struct Picture {
    unsigned width = 0, height = 0;
    std::vector<std::uint8_t> pixels = {}; // Red, green, blue and alpha of each, from the top left.
};
enum class Kind : std::uint8_t { manual, automatic, quick };

// What a list of saves shows. Reading it does not read the save.
struct Facts {
    std::string title = {};
    std::string place = {};
    double played = 0; // Seconds.
    Kind kind = Kind::manual;
    Picture picture = {};
    Value more = {}; // Anything else.
};
struct Entry : Facts {
    std::string slot = {};
    Status status = Status::good; // Or recovered, damaged and newer.
    std::int64_t at = 0;          // Milliseconds since 1970, in UTC.
    unsigned version = 0;         // Options::version of the game that made it.
    std::uint64_t bytes = 0;      // On the disk.
};
struct Loaded : Result {
    Entry entry;
    Parts parts;
};

class Store {
  public:
    struct Options {
        std::string game = {};             // Saves are found by it, so never change it.
        std::string studio = {};           // The folder around the one of the game. Do not change it either.
        std::filesystem::path folder = {}; // Windows: in place of "Saved Games", for a cloud service or a test.
        bool memory = false;               // Keeps nothing after the program ends, for a test or a demo.
        unsigned version = 1;              // Raise it when older versions of the game can no longer read what this one saves.
        unsigned autosaves = 3;            // How many are kept in turn.
        bool backup = true;                // Keeps the save before each one, in case that is damaged. Takes twice the space.
        bool persist = true;               // Browser: ask it to keep the saves, after the first one by hand. Firefox asks the player.
        std::size_t largest = std::size_t(1) << 30; // Bytes. Anything that claims to be larger is refused.
        // The player goes away: save now. A browser calls it when the page is hidden, which may be the last moment.
        // On Windows call leave() where the game ends.
        std::function<void()> leaving = {};
        // Encrypts or signs, if you must. A player with time gets around both. `open` returns false for a forged one.
        // Windows calls them from another thread.
        std::function<void(Bytes& bytes)> seal = {};
        std::function<bool(Bytes& bytes)> open = {};
    };
    using Done = std::function<void(const Result&)>;

    explicit Store(Options options); // Throws without a name of the game.
    ~Store(); // Waits until everything is written. A browser cannot wait: there it completes what has begun.
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    // A slot is a name of up to 64 small letters, digits, - and _. What the player calls the save is Facts::title.
    // `force` also overwrites a slot that has changed or that a newer version made.
    void save(std::string_view slot, const Parts& parts, Facts facts = {}, Done done = {}, bool force = false);
    // Into "auto-1", "auto-2" and so on, over the oldest. Never over a save by hand.
    void autosave(const Parts& parts, Facts facts = {}, Done done = {});
    void load(std::string_view slot, std::function<void(Loaded& loaded)> done);
    void list(std::function<void(const Result& result, std::span<const Entry> newestFirst)> done);
    void remove(std::string_view slot, Done done = {}); // restore brings it back, until something else is saved there.
    void restore(std::string_view slot, Done done = {});
    void removeAll(Done done = {}); // Everything of this game, also what restore would bring back.

    // One save as one file, for a backup or another device. A browser can lose what a site stores.
    void take(std::string_view slot, std::function<void(const Result& result, Bytes file)> done);
    void give(std::string_view slot, Bytes file, Done done = {}); // Checks it first.

    void update();                             // Once a frame.
    void finish();                             // Everything now. In a browser it hands everything over without waiting.
    void leave();                              // Calls Options::leaving, then finish.
    [[nodiscard]] bool busy() const;           // Something is being written. Show it.
    [[nodiscard]] double sinceSave() const;    // Seconds since the last good save, or since the start.
    [[nodiscard]] std::filesystem::path folder() const; // Windows: where they are. Empty in a browser.
    // Browser: if it promised to keep the saves when it needs space. Windows: yes.
    [[nodiscard]] bool persistent() const;

  private:
    std::unique_ptr<detail::Core> core;
};

// For take and give. A browser downloads the file, and Windows asks where to put it. False when there is no way.
bool offerFile(std::string_view name, std::span<const std::byte> file);
// Lets the player choose a file and calls `done` with it, or not at all. In a browser call it right after a click.
bool askForFile(std::function<void(Bytes file)> done);
} // namespace engine::save
