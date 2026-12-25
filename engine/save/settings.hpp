#pragma once
// What a player chose, kept from one start to the next: volume, language, controls.
//
//     Settings settings({.game = "Night Harbour", .studio = "Pier Nine"});
//     float volume = settings.get("volume", .8f);  // .8 until the player chooses.
//     settings.set("volume", .5f);
//     settings.update();                           // Once a frame. Writes soon after a change.
//
// Everything is read at the start, so get never waits. The file is JSON that a person can read and repair. One
// wrong entry costs only itself.

#include "fields.hpp"

#include <filesystem>
#include <memory>

namespace engine::save {
class Settings {
  public:
    struct Options {
        std::string game = {};             // They are found by it, so never change it.
        std::string studio = {};           // The folder around the one of the game. Do not change it either.
        std::string name = "settings";     // Another name has other settings. Small letters, digits, - and _.
        bool device = false;               // For this computer only, such as the resolution. A cloud service leaves them here.
        std::filesystem::path folder = {}; // Windows: in place of the usual one.
        bool memory = false;               // Reads and writes nothing, for a test.
    };
    explicit Settings(Options options); // Throws without a name of the game.
    ~Settings();                        // Writes what is new.
    Settings(const Settings&) = delete;
    Settings& operator=(const Settings&) = delete;

    // Any type that can be saved. `otherwise` when the player chose nothing, or when it is no T.
    template <class T> [[nodiscard]] T get(std::string_view name, T otherwise) const {
        const auto* value = find(name);
        return value ? value->template get<T>(std::move(otherwise)) : otherwise;
    }
    [[nodiscard]] std::string get(std::string_view name, const char* otherwise) const { return get(name, std::string(otherwise)); }
    // The same, moved between the two.
    template <class T> [[nodiscard]] T get(std::string_view name, T otherwise, T low, T high) const {
        const T value = get(name, otherwise);
        return value >= low && value <= high ? value : value > high ? high : value < low ? low : otherwise;
    }
    template <class T> void set(std::string_view name, const T& value) { put(name, Value(value)); }
    [[nodiscard]] bool has(std::string_view name) const { return find(name) != nullptr; }
    bool remove(std::string_view name); // Back to what the game starts with.
    void clear();
    [[nodiscard]] std::vector<std::string> names() const;

    void update();                   // Once a frame.
    bool write();                    // Now. False when the disk or the browser refuses.
    [[nodiscard]] std::string json() const;
    bool json(std::string_view text); // Takes over all of them. False for anything else, and then nothing changes.
    [[nodiscard]] const Problems& problems() const;

  private:
    [[nodiscard]] const Value* find(std::string_view name) const;
    void put(std::string_view name, Value value);
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::save
