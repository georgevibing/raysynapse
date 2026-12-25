# Check if a change made it slower

Play the same frames with your new build and an earlier one, in turns, and get a plain answer: slower, faster, same or cannot tell. When it is slower you see which part of the frame grew. It also checks a time budget, for you or for a script.

## Use it

In your game's folder, keep the build that you trust. Then change the game and compare:

```sh
./dev measure --keep before
./dev measure --against before
```

```text
Compared with "before", played in turns: SLOWER
  processor, usual frame          1.05 ->   1.013 ms   -4.6% (-9.2% to 12.9%)   same
  graphics card, usual frame     6.061 ->   6.656 ms   +9.9% (5.6% to 21.4%)   slower
  gpu: Contact shadows: 0 -> 0.723 ms
```

A usual frame is the middle one. A slow frame is one in twenty. The numbers in brackets are the range that holds the true change in 19 of 20 cases.

Add `--web` on Windows to measure in the browser. On other systems that is the default.

### Hold a budget

```sh
./dev measure --budget 16.6
```

This fails when slow frames keep the processor or the graphics card busy for longer than 16.6 ms, the time of a frame at 60 a second.

### Measure the scene that matters

Without a script, the player's own test run plays: `Game::script` in `main.cpp`. Give [the steps of a shot](agents.md) to go where it is busy:

```sh
./dev measure --against before --input '[{"hold":"w","seconds":6}]'
```

The first 60 frames never count, because programs and caches still fill.

### Look inside a run

Each run leaves a folder under `out/measure/`. Open `trace.json` at [ui.perfetto.dev](https://ui.perfetto.dev) to see every [zone and pass](profiler.md), or `frames.csv` in a spreadsheet.

### In a script

`--json` prints one object with all of it. The exit code is 1 when the game is slower or over the budget.

## Cost

A comparison plays both builds six times and takes about a minute. The build you ship is not changed. A kept build is a copy of the player's folder under `out/measure/kept/`, a few dozen megabytes.

## Limits

- **Compare on one computer.** Kept builds stay in `out/`, so each computer keeps its own.
- **Other programs disturb it.** Close them first. With a busy computer the answer is often `cannot tell`.
- **A change below 5% or 0.2 ms counts as the same.** `--tolerance` sets the share.
- **A browser that cannot time its graphics card** compares only the processor and says so.
- **There is no display to wait for**, so this finds slow work and not uneven frames. Watch [the profiler](profiler.md) in the running game for those.

## When it fails

- **`cannot tell`.** The runs differ too much. Close other programs, or play more pairs with `--runs 12`.
- **`RS-MEASURE-SLOWER`.** Look at the parts that grew. If you want the change, keep the new build.
- **`RS-MEASURE-BUDGET`.** Open a trace, then lower the quality or raise the budget.
- **`RS-MEASURE-KEPT`.** No build has that name. The message lists those that are kept.
- **An earlier build does not start.** Builds from before this command existed cannot record. Build that version again with the new renderer.
