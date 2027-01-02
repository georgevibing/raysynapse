# Music that follows the game

Play music with one line. Ask for another piece and the mixer fades over to it on the next bar. A piece can have layers, such as drums and strings, that come and go with what happens. Long files are read while they play, so an hour of music takes little memory.

## Use it

Put `calm.ogg` and `fight.ogg` in `sounds/` and say what you want to hear. Call it every frame if you like, because the same piece simply goes on:

```cpp
sounds.music(inDanger ? "fight" : "calm");
```

Music repeats, plays in `groups::music` and starts when its file is loaded. `sounds.stopMusic()` fades it out.

### Change on the beat

Give the tempo, and a change waits for the end of the bar:

```cpp
const sound::Music calm{.layers = {{"calm"}}, .tempo = 90}, fight{.layers = {{"fight"}}, .tempo = 140};

sounds.music(fight, {.when = sound::When::bar, .fade = .5f});
```

| `Change` option | Meaning | Default |
|---|---|---|
| `when` | `now`, or the next `beat`, `bar` or `end` of the file | `bar` |
| `fade` | Seconds in which one goes and the other comes. 0 cuts on the beat | 1 |
| `along` | The new piece goes on at the same place, for two versions of one tune | false |

`Music` also has `beats` in a bar, 4 unless you say so, and `first`, the seconds in the file before the first beat. The end of a loop counts as the end of a bar.

### Add layers

Export each layer as a file of the same length. They start in the same sample and stay together:

```cpp
sounds.music({.layers = {{"strings"}, {"drums", 0}, {"brass", 0}}, .tempo = 120});

sounds.layer(1, danger);              // Drums rise with the danger, from 0 to 1.
sounds.layer(2, boss ? 1.f : 0.f, 2); // Over two seconds.
```

### Follow the beat

`sounds.beat()` counts the beats as the player hears them. Use it for lights and steps. A sound can wait for the beat too:

```cpp
sounds.play("hit", {.when = sound::When::beat});
```

## Cost

- **Memory.** A file longer than 20 seconds stays compressed. It takes its own size and 64 kB. The first one takes 2 MB more, which is 128 kB for each of `Config::streams`. `Config::stream` changes the 20 seconds.
- **Processor.** Reading Ogg Vorbis or MP3 takes about 0.1% of one core for each stereo file that is heard. It runs beside the game and beside the mixer.
- **Loading.** A long file is read once from start to end before it plays, to know how loud it is. Three minutes take about 0.2 seconds in the background.
- **Silent layers** cost nothing until you turn them up.

## Limits

- **16 long files** can be heard at once. `Config::streams` changes it. More of them stay silent, and `problems()` says so. A browser has room for about 4,000, and the `Mixer` throws `std::invalid_argument` above that.
- **One piece at a time.** For a second one, `play` a file in `groups::music`.
- **Tempo.** A piece has one tempo. For a change of tempo use two pieces.
- **Turning up a silent layer** of a long file takes a moment to read, about 0.05 seconds. It comes in at the right place.
- **MP3.** Starting a long MP3 in the middle is slow. Use Ogg Vorbis for music.
- **Before the first click** in a browser the music waits, and then starts from the beginning.

## When it fails

- **The change comes at once.** The piece that plays has no `tempo`, or no music was playing.
- **The change comes late.** A bar at 60 beats a minute is four seconds long. Use `When::beat`.
- **The music goes on as before.** The new files are still loading, or none of them could be read. Load them early with `load`.
- **Layers drift.** They do not have the same length. A shorter one repeats sooner.
- **`stalls` in the state grows.** A piece of a file was not read in time, and it was silent for a moment. Something keeps the computer busy.

[Compiled example](recipes/music-with-danger.md) · [How this was measured](progress.md#music-that-follows-the-game) · [How it works](engineering/how-it-works.md#music-that-follows-the-game)
