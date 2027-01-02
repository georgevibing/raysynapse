# Record and replay input

Write down what a player does and play it back later, press by press. Use it to repeat a mistake that somebody found, to test a level after each change or to let the title screen play by itself. It is part of the input module, so there is nothing to add.

## Use it

```cpp
devices.record(true);
// The player plays.
devices.record(false);
const std::string tape = devices.recording(); // Text. Save it or send it with a report.
```

```cpp
if (!devices.play(tape)) report("This is no recording");
while (devices.playing()) frame();
```

In a new game the devices are `*host::devices`. While a recording plays, nobody hears the real keyboard, mouse and gamepads. When it ends, everything is let go and the player is heard again.

### Run a demo until somebody plays

```cpp
if (devices.interrupted()) devices.stop(); // A real button or key went down.
```

### Get the same game again

The actions are the same when the frames take the same time. Move your game in [fixed steps](input.md#move-in-fixed-steps), start both runs from the same state and give the devices a time of your own:

```cpp
devices.advance(1. / 60); // In place of poll().
player.update();
```

With `poll` a recording runs by the clock. Each press comes at its own moment, but it can fall into another frame than before. That is good enough for a demo.

### Write a test without a player

`./dev shot` plays [short scripts](agent-json.md#input-script-format) and takes pictures. For a test in C++ post events yourself, as [the input guide](input.md#bring-your-own-events) shows.

## Cost

Up to 500 kB a minute for a gamepad with both sticks in motion, and about 2 MB for a mouse that reports 1,000 times a second. Nothing is written while `record` is off.

## Limits

- **Only input.** The recording knows nothing about your level, random numbers or loading times.
- **Typed text.** Keys that no action uses are left out. Letters that your actions use are written, so stop recording while the player types into a field of your own.
- **The pointer and single fingers** of `pointer()` and `contacts()` are not in it. Taps, sticks and buttons on the screen are.
- **What was held before the start** is not known. Start before the player does.
- **Size.** A recording ends by itself at 256 MiB, and `devices.recordingFull()` is true then. What was recorded plays. Another limit is the second value of `record`, in bytes.

## When it fails

- **`play` returns false.** The text was cut off, changed or is something else. Nothing plays, and the player keeps the controls.
- **The replay drifts away from the original.** A frame took another time, or the game started from another state. Use `advance` and fixed steps.
- **Nothing happens.** The actions have other controls than during the recording. Load the same [saved controls](own-controls.md) first.

[Compiled test](../raysynapse/input/tests.cpp) · [How this was measured](progress.md#choose-controls-and-record-input) · [How it works](engineering/how-it-works.md#input)
