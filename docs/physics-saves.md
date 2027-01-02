# Save the physics and go back

Put every crate, door, ragdoll and car back to where it was a moment ago, and let the game go on from there exactly as it did the first time. Use it for a checkpoint, a rewind or a saved game. It is part of the physics module, and one file works on Windows and in the browser.

## Use it

Take a save between two updates, and load it when you like:

```cpp
const raysynapse::physics::Save checkpoint = world.save();
// The player falls into the lava.
world.load(checkpoint);
```

`props.show()` works right after a load. Places, speeds, joints, motors, what sleeps, who touches whom, [characters](walking.md), [vehicles](vehicles.md) and [water](floating.md) are in it. Bodies and joints that came later go. Those that are gone come back, and their old handles work again.

### Rewind

A save is cheap enough to take ten times a second. Keep the last hundred and load them backwards. [The recipe](recipes/rewind-time.md) does it in 30 lines.

### Take ragdolls with you

A [ragdoll](ragdolls.md) knows which clip it plays and how tired it is. It saves that itself. Load it after the world:

```cpp
const auto save = world.save();
const std::vector<std::byte> hero = doll.save();

world.load(save) && doll.load(hero);
```

### Take what broke with you

[Things that break](breaking.md#save-it) know which pieces came off. Load them together with the world: `things.load(save, broken)`.

### Put it in a file

`bytes()` is the save as plain bytes. [Save games and settings](saving.md) writes them with the rest of your game, to the folder where players expect it on Windows and to the storage of the browser:

```cpp
parts.put("physics", world.save().bytes()); // Beside your own parts. Then saves.save("slot-1", parts).
```

In the next session, load the level, make the same characters, vehicles and water in the same order and then load:

```cpp
std::vector<std::byte> bytes;
if (!save.parts.get("physics", bytes)
    || !world.load(raysynapse::physics::Save(bytes), [&](std::uint64_t tag) { return shapeOf(tag); }))
    report("The physics could not be loaded"); // world.problems() says why.
```

Shapes are not in the file, because they come from your models. A body that is there already keeps its own. For any other, `load` asks for the shape by the `tag` that you gave the body. `world.bodies()` lists all of them afterwards, and `world.tag(body)` says who is who.

To keep a handle in your own file, write its `slot` and `version`, and read it with `world.mine(body)`.

### Play the same game again

Save at the start and [record the input](input-recordings.md#get-the-same-game-again). Load both, take the same steps, and every body ends in the same place to the last bit:

| What moves | Same computer | Windows and browser |
|---|---|---|
| Bodies, joints, characters, vehicles, water | The same | The same |
| Ragdolls, and what they touch | The same | Close, but not the same |

Your own code has to do the same too. Sines and random numbers of the system differ between Windows and a browser.

## Cost

- **Time.** A save of 1,000 bodies that move takes 0.3 ms, and 1.1 ms in a browser. Loading takes 0.2 ms, and 1.2 ms in a browser. Bodies at rest cost less.
- **Memory.** About 530 bytes for each body that moves. What does not change is shared between saves.
- **File.** About 560 bytes a body before you pack it.
- **Download.** About 30 kB more in a browser, and nothing for a game that never saves.

## Limits

- **Characters, vehicles, water and ragdolls belong to you.** `load` puts back those that are there. It makes none. Remove characters that came after the save before you load it.
- **So do pictures.** An object that you despawned stays gone while its body comes back. Hide what may return.
- **One version of the module.** A file from a release with another version of the physics is refused. Keep your own list of what matters, such as open doors and places, for saved games that live for years.
- **A fade between two clips** of a ragdoll ends at once.
- **Damaged files are found, forged ones are not.** Do not load saves of strangers.

## When it fails

`load` returns false, changes nothing and adds the reason to `world.problems()`:

- **The save is damaged.** The file was cut off or changed. Use the one before.
- **The save is from another version of the engine.** Start the level from your own data.
- **The save has a body with the tag 7, which this world has not.** Load the level first, or return the shape for this tag.
- **The shape for the tag 7 is not the one that the body had.** The model changed since then.
- **There is a character that was not there.** Remove it before the load.
- **Call it between two updates.** Do not load inside the function that you give to `update`.

[Recipe](recipes/rewind-time.md) · [Example](../examples/physics-yard/README.md) · [How this was measured](progress.md#save-the-physics) · [How it works](engineering/how-it-works.md#saves-of-the-physics)
