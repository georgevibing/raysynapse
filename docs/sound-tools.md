# See and fix sounds

Find out in one line why a sound is silent. List all that plays, with its level, distance and reason, or show it in the world as a debug view. Save a sound file and hear the new version in the running game. Scripts and agents read the same facts as JSON.

## Use it

### Ask why a sound is silent

```cpp
std::puts(sounds.why("alarm").c_str());
// It is 90 m away and reaches 50 m
```

The answer names the first thing that stands in the way, such as a missing file, a click the browser waits for, a group at volume 0, a limit or the distance. For a sound that is heard it gives the level: `It is heard, at -18 dB`.

### List what plays

```cpp
for (const auto& v : sounds.voices())
    std::printf("%s  %.0f dB  %.0f m  %s\n", v.file.c_str(), v.level, v.distance, v.why.c_str());
```

The list has every sound that has started and not ended, the ones you hear first. `why` is empty for those. The recipe [show the sounds](recipes/show-the-sounds.md) writes the names on screen where the sounds are.

Call `sounds.update(seconds)` once per frame before drawing the list. The mixer reads the device at construction and once per update. If the speakers open, fail or change while you draw, `state()`, `voices()`, `why()` and `json()` report the change together at the next update. To compare the list with a capture, read both before editing voices or updating again.

### Hear a file when you save it

Run `./dev`, or `./dev --web` for the browser, and save over a file in `sounds/`. It plays from its next start, and what plays now goes on. The starter does it with one line in `Game::reload`:

```cpp
sounds.reload(); // Reads files again that were saved since, and finds new ones.
```

Without files, `sounds.load("jump", bytes)` replaces a sound from memory.

### Let a script or an agent read it

`sounds.json()` has the state, up to 24 voices and the last 16 sounds that were turned away:

```json
{"status": "playing", "playing": 2, "heard": 1, "loudness": -22.4,
 "voices": [{"sound": "motor", "group": "effects", "db": -21.3, "metres": 4.1, "heard": true},
            {"sound": "alarm", "group": "effects", "db": -61, "metres": 90, "heard": false, "why": "It is 90 m away and reaches 50 m"}],
 "away": [{"sound": "step", "why": "Its limit of copies was reached", "ago": 0.4}],
 "problems": []}
```

The starter puts it into its state as `game.sound`, so `./dev check` shows it without speakers. See the [agent guide](agents.md).

## Cost

- **Nothing until you ask.** `voices()`, `why()` and `json()` look when they are called. A list of 100 sounds takes under 0.1 ms.
- **`reload()`** reads the date of each file in the folder. Call it when something was saved and not every frame.

## Limits

- **Levels are estimates.** They count the loudness of the file, the volumes, distance and walls, but not a duck, the limiter or a quiet part of the file.
- **One reason.** A sound that is paused and too far away says that it is paused.
- **Changed files** are found by date and size. A deleted file plays until the game starts again.
- **Packaged games** have no watcher. `reload()` works there too if the files are beside the game.

## When it fails

- **`It was never played or loaded`.** Your code did not get to `play`, or it used another name.
- **`It is heard`, and you hear nothing.** Check the output of the computer. `state().device` names the speakers, and the browser may have muted the tab.
- **`The previous version keeps playing`.** The saved file could not be read. Export it again.
- **A saved file does not change.** The sound is a loop that still plays. Stop it and start it.

[Compiled example](recipes/show-the-sounds.md) · [How this was measured](progress.md#see-and-fix-sounds) · [How it works](engineering/how-it-works.md#see-and-fix-sounds)
