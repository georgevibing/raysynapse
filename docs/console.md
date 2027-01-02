# Change the game while it runs

Open a console over the picture, type `fog.density 0.02` and see it at once. You name the settings and commands of your game, and the console finds them, completes them and explains them. A log beside it keeps the messages of your game and of the renderer. Scripts and agents use the same lines.

## Turn it on

**The console is off by default** because players do not need it. Turn on [debug shapes](debug-draw.md#turn-it-on) in `raster.hpp` and CMakeLists.txt first, because the console is drawn with them. Then `main.cpp` needs a `Console`, its panel and a `Log`, as [this guide](console.md#turn-it-on) shows.

Include `<raysynapse/input/console-keys.hpp>` and add these members to the game:

```cpp
raysynapse::render::Log log;
raysynapse::render::Console console;
raysynapse::render::ConsolePanel lines{console};
```

At the end of the constructor, start both and name what may change:

```cpp
log.start(), console.start();
console.add("sun.height", sunHeight, "Degrees above the ground", {0, 90});
console.add("grass", grass, "Shows the grass");
console.command("spawn", "Puts something down: spawn WHAT", [this](raysynapse::render::Console::Words words) {
    return words.empty() ? "Say what" : spawn(words[0]);
});
```

At the start of `update`, give it the keyboard. In `draw`, before `effects.debugDraw = &draws;`, put it on the picture:

```cpp
const auto input = raysynapse::input::drive(lines, *host::devices) ? host::Input{} : asked; // Who writes does not walk.
lines.draw(draws, {width, height});
```

Press **F1**, type `help` and press Enter. The third value of `drive` is another key. [Physics Yard](../examples/physics-yard/README.md) has one with slow motion and gravity.

### Write a line

| Line | What happens |
|---|---|
| `sun.height 20` | Sets it |
| `sun.height` | Shows its value, its range and what it is for |
| `grass off; spawn crate` | Does both |
| `title "A new day"` | Words with spaces go in quotes |
| `help sun` | Lists what has these letters in its name or its text |
| `toggle grass`, `reset sun.height`, `reset all` | Turns a switch, brings back the first value |
| `changes` | Lists all that is not as it was |
| `log`, `log gpu error` | Shows the last messages. Takes only errors of the topic `gpu` from now on |

Tab completes a word and the next Tab takes the next one. The up arrow brings back older lines. Page Up scrolls. A name that is nearly right gets a suggestion.

### Name what can change

A setting is a variable of yours: `bool`, `int`, `float`, `std::string`, or one of several by name. The last argument runs after each change:

```cpp
console.add("weather", weather, {{"clear", Weather::clear}, {"rain", Weather::rain}}, "Of the day",
            [this] { changeWeather(); });
```

Call `remove` before a variable goes away.

### Keep what you found

`changes()` returns the lines that bring back every changed setting. `run()` takes them, so a text file is enough to keep a set of values or to start a test with them. [A recipe](recipes/tune-while-playing.md) does so.

### Write to the log

```cpp
raysynapse::render::writeLog(raysynapse::render::LogLevel::warning, "guards", "No way to the gate");
```

The levels are `detail`, `info`, `warning` and `error`. A line that comes again and again is kept once, with a count. `log.pass(...)` hands each new line to your own file or crash report. Until you do so, warnings and errors also go to the standard error output, which in a page is the browser's console.

### Use it from outside

In the starter's page, `game.console('sun.height 20')` in the browser's own console returns the answer. `game.log()` has the last lines and [`game.profile()`](profiler.md) the times. A script or an [agent](agents.md) calls the same. On Windows, `--console "sun.height 20; memory"` runs lines before the first frame and prints the answers. In code, use `console.run(...)`, `console.json()` and `log.json()`.

## Cost

Nothing while it is closed, except a look at the log for new lines. Open, it draws about a thousand short lines. The log keeps 500 messages and the console a table of names. Writing a message takes a lock and about a microsecond, so do not write one for every object in every frame.

## Limits

- **It is a tool for you, not a menu.** It has one plain font for Latin letters, without accents. For players use the [settings](saving.md) and the [text](text.md) of your game.
- **A setting is changed on the thread that calls `run`**, so use one thread for the console. The log takes lines from all threads.
- **No keyboard on a touchscreen.** Use `game.console` from a computer that is connected to the phone.
- **The renderer writes little.** You find its warnings under `gpu`. [One line](memory.md#show-it-in-the-game) adds its commands.
- **It opens for everyone.** Leave the `drive` line out of the game that you ship, or ask for a password of your own. Nothing listens on the network.

## When it fails

- **`The console already has ...`.** Two settings share a name. Call `remove` for the old one first.
- **`A name in the console has no spaces ...`.** Use dots, such as `sun.height`.
- **F1 does nothing.** `drive` must run after the devices were read, once in each frame. On a Mac, hold **fn** or choose another key.
- **The player walks while you type.** Give the game an empty input while `drive` returns true.
- **`game.console` returns null.** The game has not called `console.start()`.
- **A value jumps back.** Your game writes the variable in each frame. Name the value that it is made from.
