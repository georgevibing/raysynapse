#pragma once
// Saved games. A save has a slot, metadata for lists, and named parts with arbitrary data.
//
//     Store saves({.game = "Night Harbour", .studio = "Pier Nine"});
//     Parts parts;                        // Keep it between saves.
//
//     parts.put("player", player);        // Copies the data now. Any type with fields(), see fields.hpp.
//     saves.save("slot-1", parts, {.title = "The old pier", .played = seconds});
//     saves.load("slot-1", [&](Loaded& loaded) {
//         if (!loaded) return say(loaded.message);
//         parts = std::move(loaded.parts);
//         parts.get("player", player);
//     });
//     saves.update();                     // Once per frame. Calls the callbacks of finished operations.
//
// Saving does not block the frame: put() serializes, and the rest runs on a thread or, in a browser, in small steps in
// update(). Saves are atomic: after an interrupted write the previous save is intact. A Store has to be used from one
// thread.

#include "fields.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace raysynapse::save {
namespace detail {
struct Part;
struct Core;
} // namespace detail

// The contents of a save. Copies are cheap: unchanged parts are shared between saves and are not compressed again.
// Large worlds can use one part per region and call put() only for the loaded ones.
class Parts {
  public:
    template <class T> void put(std::string_view name, const T& value, Problems* problems = nullptr) { packed(name, pack(value, problems)); }
    // Returns false when the part is missing or damaged. `value` is then unchanged.
    template <class T> [[nodiscard]] bool get(std::string_view name, T& value, Problems* problems = nullptr) const {
        const auto bytes = packed(name);
        return bytes && unpack(*bytes, value, problems);
    }
    // Raw bytes in any format.
    void packed(std::string_view name, Bytes bytes);
    [[nodiscard]] std::optional<Bytes> packed(std::string_view name) const;

    [[nodiscard]] bool has(std::string_view name) const;
    bool remove(std::string_view name);
    [[nodiscard]] std::vector<std::string> names() const;
    [[nodiscard]] bool empty() const { return all.empty(); }
    void clear() { all.clear(); }

  private:
    friend struct detail::Core;
    std::vector<std::shared_ptr<detail::Part>> all; // Sorted by name.
};

enum class Status : std::uint8_t {
    good,
    recovered,   // The newest copy is damaged and the previous one was loaded. Should be shown to the player.
    missing,     // The slot is empty.
    damaged,     // No valid copy exists.
    newer,       // Made by a newer version of the game. It is not overwritten.
    changed,     // Another tab, process or cloud service wrote to the slot in the meantime.
    replaced,    // Not written, because a newer save for the same slot was queued before its turn.
    noSpace,     // The disk or the storage quota of the browser is full.
    unavailable, // The disk or the browser refuses access, for example in a private window.
};
[[nodiscard]] const char* name(Status status);

struct Result {
    Status status = Status::good;
    std::string message; // Description for a log or a generic error dialog. Empty for Status::good.
    explicit operator bool() const { return status == Status::good || status == Status::recovered; }
};

// A thumbnail for lists, such as 320 by 180 pixels.
struct Picture {
    unsigned width = 0, height = 0;
    std::vector<std::uint8_t> pixels = {}; // RGBA, 8 bits per channel, from the top left.
};
enum class Kind : std::uint8_t { manual, automatic, quick };

// Metadata for a list of saves. Readable without the save itself.
struct Facts {
    std::string title = {};
    std::string place = {};
    double played = 0; // Play time, s.
    Kind kind = Kind::manual;
    Picture picture = {};
    Value more = {}; // Additional data of the application.
};
struct Entry : Facts {
    std::string slot = {};
    Status status = Status::good; // Or recovered, damaged and newer.
    std::int64_t at = 0;          // Milliseconds since 1970-01-01 UTC.
    unsigned version = 0;         // Options::version of the game that wrote it.
    std::uint64_t bytes = 0;      // Size on the disk.
};
struct Loaded : Result {
    Entry entry;
    Parts parts;
};

class Store {
  public:
    struct Options {
        std::string game = {};             // Determines the location of the saves. Do not change it after a release.
        std::string studio = {};           // Parent folder of `game`. Do not change it after a release.
        std::filesystem::path folder = {}; // Windows: overrides "Saved Games", for a cloud service or a test.
        bool memory = false;               // Keeps saves in memory only, for tests and demos.
        unsigned version = 1;              // Increase it when older versions of the game cannot read the new saves.
        unsigned autosaves = 3;            // Number of autosave slots, used in rotation.
        bool backup = true;                // Keeps the previous save of each slot as a fallback. Doubles the space.
        bool persist = true;               // Browser: requests persistent storage after the first manual save. Firefox asks the user.
        std::size_t largest = std::size_t(1) << 30; // Maximum size in bytes. Larger saves are rejected.
        // Called when the page is hidden, which can be the last chance to save. On Windows, call leave() before the
        // exit. The browser can close the page before such a save is complete. A copy in localStorage covers that for
        // saves of up to 2 MiB after compression.
        std::function<void()> leaving = {};
        // Optional encryption or signature. It does not protect against a determined user. `open` returns false for
        // invalid data. On Windows both are called from another thread.
        std::function<void(Bytes& bytes)> seal = {};
        std::function<bool(Bytes& bytes)> open = {};
    };
    using Done = std::function<void(const Result&)>;

    explicit Store(Options options); // Throws when `game` is empty.
    ~Store(); // Waits for pending writes. In a browser it cannot wait and completes only the write in progress.
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    // A slot is an identifier of up to 64 lowercase letters, digits, - and _. The display name is Facts::title. `force`
    // also overwrites a slot that has changed or that a newer version wrote.
    void save(std::string_view slot, const Parts& parts, Facts facts = {}, Done done = {}, bool force = false);
    // Writes to "auto-1", "auto-2" and so on, over the oldest one. Manual saves are not affected.
    void autosave(const Parts& parts, Facts facts = {}, Done done = {});
    void load(std::string_view slot, std::function<void(Loaded& loaded)> done);
    void list(std::function<void(const Result& result, std::span<const Entry> newestFirst)> done);
    void remove(std::string_view slot, Done done = {}); // restore() undoes it until the slot is saved again.
    void restore(std::string_view slot, Done done = {});
    void removeAll(Done done = {}); // All saves of this game, including removed ones.

    // Exports a save as one file, for a backup or another device. Browsers can evict the storage of a site.
    void take(std::string_view slot, std::function<void(const Result& result, Bytes file)> done);
    void give(std::string_view slot, Bytes file, Done done = {}); // Imports a file after validation.

    void update();                             // Once per frame.
    void finish();                             // Completes all operations. In a browser it starts them without waiting.
    void leave();                              // Calls Options::leaving and then finish().
    [[nodiscard]] bool busy() const;           // A write is pending or in progress. Can be shown as an indicator.
    [[nodiscard]] double sinceSave() const;    // Seconds since the last successful save, or since the start.
    [[nodiscard]] std::filesystem::path folder() const; // Windows: the folder of the saves. Empty in a browser.
    // Browser: whether persistent storage was granted. Windows: true.
    [[nodiscard]] bool persistent() const;

  private:
    std::unique_ptr<detail::Core> core;
};

// For files of take(). A browser downloads the file, Windows shows a save dialog. Returns false when neither is
// available.
bool offerFile(std::string_view name, std::span<const std::byte> file);
// Shows a file dialog and calls `done` with the file, or not at all. Browsers require a preceding user gesture.
bool askForFile(std::function<void(Bytes file)> done);
} // namespace raysynapse::save
