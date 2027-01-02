# Let players choose their controls

Show every action with its key or button, let the player press a new one and keep it for the next time.

```cpp
#include "actions.hpp"
#include "host/hud.hpp"

// Make one beside the player's actions: ControlsMenu controls{player};
struct ControlsMenu {
    raysynapse::input::Actions& player;
    std::optional<raysynapse::input::Id> waiting;

    explicit ControlsMenu(raysynapse::input::Actions& player) : player(player) {
        player.load(host::settings().get("controls", "")); // The choices of last time. Nothing changes without any.
    }
    // Call it when the player picks a line of the menu.
    void change(Do action) {
        const bool pad = player.source() == raysynapse::input::Source::pad;
        waiting = action;
        player.listen(action, pad ? raysynapse::input::Source::pad : raysynapse::input::Source::keyboard);
    }
    // Call it once a frame, after player.update(). While it is true the menu itself must not listen.
    bool update() {
        if (const auto chosen = player.heard()) {
            player.bind(*chosen); // Another action that had this key gets the old one.
            host::settings().set("controls", player.save());
            waiting.reset();
            return true;
        }
        if (player.listening() == 0)
            waiting.reset(); // Escape, or nothing for eight seconds.
        return waiting.has_value();
    }
    void draw(host::Overlay& hud) const {
        float y = 200;
        for (const auto& action : player.list()) {
            const auto key = waiting == action.id ? "press the new one" : player.prompt(action.id).text;
            hud.text(action.name + ": " + key, {32, y}, 22);
            y += 30;
        }
    }
};
```

## What you should see

A list such as `jump: Space`. After `change(Do::copy)` its line says `press the new one`. Press F, and it says `copy: F` at once, F leaves copies, and it still does after a restart. With a gamepad in hand the list shows and changes the buttons of the gamepad.

## Likely mistakes

- **The menu reacts to the key that the player chooses.** Skip the menu's own actions while `update()` returns true.
- **Two actions on one key.** `bind(*chosen)` swaps them. To let both have it, look at `chosen->others`, ask the player and call `bind(*chosen, true)`.
- **Nothing is kept in a test.** `host::settings()` starts empty and writes nothing in `./dev shot`, `check` and `--smoke`, so a test never depends on the choices of the person who runs it.
