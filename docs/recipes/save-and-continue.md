# Save and continue a game

Save by hand, by itself every two minutes and when the player leaves, with a picture for the list. Continue where they stopped.

```cpp
#include "host/hud.hpp"

struct Progress { // What must come back. Name each thing in fields. Older saves still load.
    glm::vec3 position{0};
    int coins = 0;
    std::vector<std::string> opened;
};
inline void fields(raysynapse::save::Fields& f, Progress& p) { f("position", p.position), f("coins", p.coins), f("opened", p.opened); }

// Make one beside your progress: Saves saves{progress};
class Saves {
    Progress& now;
    raysynapse::save::Store store{host::saveOptions()};
    double played = 0; bool wanted = false;
    raysynapse::save::Parts parts() const { raysynapse::save::Parts out; out.put("progress", now); return out; }

  public:
    std::string note; // For the player.

    explicit Saves(Progress& progress) : now(progress) {}
    void save() { wanted = true; } // A key or a line of your menu.
    void leave() { store.autosave(parts(), {.title = "When you left", .played = played}); }
    void load(std::string_view slot) {
        store.load(slot, [this](raysynapse::save::Loaded& save) {
            if (save.parts.get("progress", now)) played = save.entry.played;
            note = save ? "Welcome back" : save.message;
        });
    }
    void resume() { // The newest save, by hand or not.
        store.list([this](const auto&, std::span<const raysynapse::save::Entry> saves) {
            if (!saves.empty()) load(saves[0].slot);
        });
    }
    void update(float seconds) { // Once a frame.
        played += seconds;
        store.update();
        if (store.sinceSave() > 120 && !store.busy()) store.autosave(parts(), {.title = "By itself", .played = played});
    }
    void drawn() { // At the end of Game::draw, where the picture is there.
        if (std::exchange(wanted, false))
            store.save("slot-1", parts(), {.title = "Slot 1", .played = played, .picture = host::picture()},
                       [this](const auto& result) { note = result ? "Saved" : result.message; });
    }
};
```

## What you should see

`saves.save()` answers `Saved` a moment later, and the game does not stop. Close it, start it, call `resume()` and the player stands where they stood. The same code writes files on Windows and the storage of the site in a browser.

## Likely mistakes

- **Nothing is there when the player leaves.** Add `void leave() override { saves.leave(); }` to your game.
- **The picture is empty in a browser.** Call `host::picture()` at the end of `draw`. Later the browser has shown the frame and taken it away.
- **Saves are gone after the title changed.** They are found by `"id"` in `raysynapse.json`, or by the title without one. Set the `id` before you change a title that players have.
