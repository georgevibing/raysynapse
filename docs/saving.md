# Save games and settings

Keep what the player chose and how far they came. You name what belongs to a type, and the same few lines save and load it on Windows and in the browser. The game never stops for it. A save is there completely or not at all, and older saves still load. The module is optional.

## Use it

New games have it. Say once what belongs to a type:

```cpp
struct Player {
    glm::vec3 at{0};
    float health = 100;
    std::vector<Item> bag;
};
void fields(raysynapse::save::Fields& f, Player& p) {
    f("at", p.at);
    f("health", p.health);
    f("bag", p.bag); // Item has a function like this one.
}
```

Then make a store, save and load:

```cpp
using namespace raysynapse;
save::Store saves{host::saveOptions()};
save::Parts parts;

parts.put("player", player); // Copies it now. The rest happens beside the game.
saves.save("slot-1", parts, {.title = "The old pier", .played = seconds, .picture = host::picture()});

saves.load("slot-1", [&](save::Loaded& save) {
    if (!save.parts.get("player", player)) show(save.message);
});

saves.update(); // Once a frame. Answers arrive here.
```

An older game or your own host links the module and names the game itself:

```cmake
set(RAYSYNAPSE_BUILD_SAVE ON)          # Before adding the engine
target_link_libraries(my_player PRIVATE RaySynapse::save)
```

```cpp
#include <raysynapse/save/save.hpp>

raysynapse::save::Store saves({.game = "Night Harbour", .studio = "Pier Nine"}); // Never change either name.
```

[The recipe](recipes/save-and-continue.md) saves by hand, by itself and when the player leaves, and continues there.

### Keep what the player chose

```cpp
float volume = host::settings().get("volume", .8f, 0.f, 1.f); // .8 until the player chooses, between 0 and 1.
host::settings().set("volume", .5f);                          // Written half a second after the last change.
```

Any type that can be saved is a setting, also [the controls](own-controls.md). With your own host make a `save::Settings` with the name of your game and call its `update` once a frame. `.device = true` keeps settings that belong to one computer, such as the resolution, apart from those that a cloud service copies.

### Show the list of saves

`saves.list` gives title, place, time played, date and picture of each save, the newest first, without reading the saves. Take the picture with `host::picture()` at the end of `draw`. `remove` deletes a save, and `restore` brings it back until something else is saved there.

### Save by itself

`saves.autosave(parts, facts)` writes `auto-1` to `auto-3` in turn, over the oldest and never over a save by hand. Save when the player leaves too:

```cpp
void leave() override { saves.autosave(parts); } // In your game. The window closes, or the page is hidden.
```

`saves.busy()` is true while something is written. Show a small sign then.

### Change your game later

| You | Write |
|---|---|
| Add a field | Nothing. Older saves keep the value that the struct starts with |
| Take one out | Nothing. It is skipped |
| Rename one | `f("health", p.health).was("hp")` |
| Change what one means | `f.version(2, [](Value& old, unsigned from) { … })` changes the old data before it is read |
| Change the numbers of an enum | `f("mood", p.mood, {"calm", "angry"})` saves names |
| Make saves that older versions cannot read | Raise `Options::version`. They answer `newer` and do not write over them |

### Save a whole world

Give each region a part of its own and put only those that changed. A part that stays the same is neither packed nor compressed again:

```cpp
for (Region& region : loaded)
    if (region.changed) parts.put(region.name, region);
saves.save("slot-1", parts);

parts.get("harbour", harbour); // Later, when the player comes near it.
```

`save::changes(shipped, now)` holds only what differs from the level as you made it, so a level that you improve later keeps what the player did. `save::changed(shipped, changes)` applies it.

### Point from one object to another

`f.self(this)` in the target and `f.refer("target", enemy.target)` in the other keep a pointer, in any order and also in a circle. An object that no longer exists leaves the pointer empty. For a list of a base class name the types that it can hold:

```cpp
const auto enemies = save::Kinds<Enemy>().add<Goblin>("goblin").add<Troll>("troll").gone("ghost");
f("enemies", world.enemies, enemies); // std::vector<std::unique_ptr<Enemy>>
```

### Give a save to the player

A browser can lose what a site stores, so offer a backup. `saves.take("slot-1", …)` gives one file, `save::offerFile` lets the player keep it, `save::askForFile` asks for one and `saves.give` checks it and puts it in a slot.

## Cost

Putting a part copies it on the thread of the game: about 1.5 ms for 10,000 objects with eight fields each. Compressing and writing happen on another thread on Windows, and in steps of 2 ms in the browser. Most saves shrink to about a third, and the store keeps the one before it as well. `host::picture()` waits for the graphics card, about one frame, so take one when the player saves by hand and leave it out of autosaves. A browser downloads 10 kB more for settings, and 52 kB with saved games. [Measurements](progress.md#save-games-and-settings).

## Limits

- **A browser may delete what a site stores.** Safari does so after seven days without a visit, and others when the disk is full. The store asks the browser to keep it after the first save by hand. `saves.persistent()` tells the answer.
- **Private windows** forget everything at the end, or store nothing.
- **A player can change a save.** `Options::seal` and `Options::open` take a cipher of yours, which stops only the curious. Check on a server what must be true.
- **Cloud saves** are up to the shop that sells your game. Name the folder `saves.folder()` there. The browser has none.
- **Use a store from one thread.** Its answers come in `update`.
- **Up to 1 GB a save.** `Options::largest` changes it. Browsers give a site less when the disk is small.

## When it fails

Nothing throws while you play. Each answer has a `status` and a `message`, and what nobody asks for is printed once:

- **recovered**: the newest copy is damaged, and the one before it was loaded. Tell the player.
- **damaged**: no copy can be read. Offer the other saves.
- **missing**: nothing is saved in that slot.
- **newer**: a newer version of your game made it. It is not overwritten.
- **changed**: another tab, another copy of the game or a cloud service saved there since. Ask the player, and pass `force` to write over it.
- **noSpace** and **unavailable**: the disk is full, or the browser stores nothing. The save before is untouched and the game goes on.
- **replaced**: a newer save for the same slot came before this one was written. Nothing is lost.
- **One field did not fit**, for example 300 in a byte. It keeps its start value. The third value of `get` collects such lines, each with its place: `bag[3].count: 300 does not fit`.

[Compiled example](recipes/save-and-continue.md) · [How this was measured](progress.md#save-games-and-settings) · [How it works](engineering/how-it-works.md#save-games-and-settings)
