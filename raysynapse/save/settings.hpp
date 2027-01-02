#pragma once
// Persistent user settings such as volume, language and controls.
//
//     Settings settings({.game = "Night Harbour", .studio = "Pier Nine"});
//     float volume = settings.get("volume", .8f);  // 0.8 until it is set.
//     settings.set("volume", .5f);
//     settings.update();                           // Once per frame. Writes shortly after a change.
//
// All settings are loaded in the constructor, so get() does not block. The file is readable JSON. An invalid entry does
// not affect the others.

#include "fields.hpp"

#include <filesystem>
#include <memory>

namespace raysynapse::save {
class Settings {
  public:
    struct Options {
        std::string game = {};             // Determines the location of the file. Do not change it after a release.
        std::string studio = {};           // Parent folder of `game`. Do not change it after a release.
        std::string name = "settings";     // Separate settings have separate names. Lowercase letters, digits, - and _.
        bool device = false;               // Specific to this computer, such as the resolution. Stored where cloud services do not synchronize it.
        std::filesystem::path folder = {}; // Windows: overrides the default folder.
        bool memory = false;               // Does not access any storage. For tests.
    };
    explicit Settings(Options options); // Throws when `game` is empty.
    ~Settings();                        // Writes pending changes.
    Settings(const Settings&) = delete;
    Settings& operator=(const Settings&) = delete;

    // Any serializable type. Returns `otherwise` when there is no value or it has another type.
    template <class T> [[nodiscard]] T get(std::string_view name, T otherwise) const {
        const auto* value = find(name);
        return value ? value->template get<T>(std::move(otherwise)) : otherwise;
    }
    [[nodiscard]] std::string get(std::string_view name, const char* otherwise) const { return get(name, std::string(otherwise)); }
    // The same, clamped to a range.
    template <class T> [[nodiscard]] T get(std::string_view name, T otherwise, T low, T high) const {
        const T value = get(name, otherwise);
        return value >= low && value <= high ? value : value > high ? high : value < low ? low : otherwise;
    }
    template <class T> void set(std::string_view name, const T& value) { put(name, Value(value)); }
    [[nodiscard]] bool has(std::string_view name) const { return find(name) != nullptr; }
    bool remove(std::string_view name); // Removes a value, so that the default applies again.
    void clear();
    [[nodiscard]] std::vector<std::string> names() const;

    void update();                   // Once per frame.
    bool write();                    // Writes now. Returns false when the disk or the browser refuses.
    [[nodiscard]] std::string json() const;
    bool json(std::string_view text); // Replaces all settings. Returns false, without any change, for anything but a JSON object.
    [[nodiscard]] const Problems& problems() const;

  private:
    [[nodiscard]] const Value* find(std::string_view name) const;
    void put(std::string_view name, Value value);
    struct State;
    std::unique_ptr<State> state;
};
} // namespace raysynapse::save
