# Sounds that feel alive

Let a step, a shot or an engine never sound like a recording. One name plays another file each time, with small changes in pitch and volume. An engine or the wind follows a value of your game. Footsteps come from the animation, at the foot that lands and with the sound of the ground.

## Use it

### Play a different file each time

Number the files and leave the number out. `step1.wav`, `step2.wav` and `step3.wav` need nothing more, in the folder or [loaded from memory](sound.md#load-before-the-first-use):

```cpp
sounds.play("step"); // One of them, and never the same twice in a row.
```

Change pitch and volume a little too. Say it once:

```cpp
sounds.vary("step");                               // A semitone up or down, and up to a fifth quieter.
sounds.vary("jump", {.pitch = .03f, .volume = 0}); // One file works too.
sounds.vary("hit", {.files = {"clang", "thud"}});  // A new name for files of any name.
```

### Follow a value

Describe the loops of an engine once. Each curve is a line through points of the value and the result:

```cpp
const sound::Driven engine{
    {.file = "engine-low", .volume = {{{800, 1}, {4000, 0}}}, .pitch = {{{800, .8f}, {4000, 1.6f}}}},
    {.file = "engine-high", .volume = {{{2000, 0}, {5000, 1}}}, .pitch = {{{2000, .6f}, {7000, 1.3f}}}},
};

car = sounds.drive(engine, revs, {.at = position}); // Start it.
sounds.drive(car, revs);                            // Every frame.
```

The result is one `Voice`. Move, pause, fade and stop it like any other. `treble` takes a curve in hertz, for example to open the sound under load.

### Play footsteps

Mark in the [animation graph](animation-graph.md#events) when each foot lands, and play a step for each event:

```cpp
for (const auto& event : hero.events())
    if (event.name == "step")
        sounds.play(onWood ? "wood/step" : "grass/step", {.volume = event.weight, .at = feet});
```

A folder for each ground keeps the names short. `event.weight` makes the steps grow while the character starts to walk.

## Cost

- **Processor.** Choosing a file and following a value cost nothing you can measure. Each loop of `drive` counts as one of the [voices](sound-voices.md). A loop at volume 0 is not mixed.
- **Memory.** All files of a name are loaded together. Four steps of 0.3 seconds take 230 kB.
- **Work for you.** Three to five files are enough for a step that is heard all the time.

## Limits

- **Names.** Only a number at the end counts, as in `step3`, `step_03` or `step 3`. If there is a file `step.wav`, `play("step")` plays that one.
- **Files from memory** have no numbers. Give them a name with `vary(name, {.files = {...}})`.
- **The same each run.** Choices follow `Config::seed`. Set it from the clock for a different order in each game.
- **Music.** `vary` changes no pitch or volume in [music](music.md), because layers have to stay in step.
- **Loops of `drive`** repeat for ever and do not start in step with each other.

## When it fails

- **`Give the list a name of its own`.** `vary` got a list of files under the name of a file. Choose another name.
- **`a curve that is not in rising order`.** The first number of each point has to grow.
- **`drive` returns false.** The voice has ended, or it was started with `play`.
- **One file never plays.** It could not be read and is named in `problems()`. The others play on.
- **Two steps at once.** Both clips of a blend have a marker. Leave out events with a small `weight`.

[Compiled example](recipes/steps-and-engine.md) · [How this was measured](progress.md#sounds-that-feel-alive) · [How it works](engineering/how-it-works.md#sounds-that-feel-alive)
