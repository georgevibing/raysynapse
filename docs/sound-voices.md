# Play many sounds at once

Start as many sounds as your game needs. The mixer plays the 64 that matter most and lets the others go on in silence. They come back at the right moment when the player gets close or the noise is over. Priorities decide who comes first. Limits keep twenty equal shots from turning into one roar.

## Use it

There is nothing to turn on. Say what matters, if the defaults do not:

```cpp
sounds.play("alarm", {.loop = true, .priority = sound::Priority::vital});
sounds.play("leaves", {.priority = sound::Priority::low, .at = tree});
```

A higher priority always comes first, however quiet it is. Among equals the louder sound does. Music, speech and menus start as `high` and everything else as `normal`. Change a group with `sounds.priority(group, priority)`.

### Limit the copies of a sound

```cpp
sounds.limit("step", {.copies = 4});
sounds.limit("shot", {.copies = 6, .apart = .04f});           // And 0.04 seconds between two starts.
sounds.limit(sounds.group("engines"), {.copies = 8});         // All sounds of a group together.
```

When the limit is reached, the quietest copy makes room. That may be the new one, and then `play` returns an empty `Voice`. So near shots win over far ones. `stop` changes the rule:

| `Limit::stop` | What happens to a new copy |
|---|---|
| `quietest` | It plays unless it is the quietest itself |
| `oldest` | It plays and the first one stops. Good for one voice that interrupts itself |
| `none` | It does not play |

### See what happens

`state().playing` counts all sounds and `heard` those that are mixed now. `skipped` counts what a limit turned away and `replaced` what had to make room.

## Cost

- **Processor.** 64 sounds in the world take 0.07 ms of every 21 ms on speakers. Another 448 that go on in silence add 0.05 ms.
- **Memory.** About 1 kB for each of the 512 voices, taken at the start.

## Limits

- **Mixed at once.** 64. `Config::heard` changes it. A phone may want 32 and a large battle on a computer 128.
- **At once in all.** 512. `Config::voices` sets any number from 1. Above it the least important sound stops.
- **Silence.** A sound with peaks below -60 dB goes on in silence. Nobody hears the difference.
- **Coming back.** It takes 5 ms to fade in.
- **Loudness.** The mixer compares the volume, the distance and the loudness of the file. It does not know that a sound is hidden behind another one.

## When it fails

- **`All 512 voices are in use`.** Most often a loop is started in every frame. Keep its `Voice` and check `playing`.
- **`Config::voices is 0`.** The `Mixer` throws `std::invalid_argument`. Leave the option out for 512.
- **A sound does not start.** `play` returned an empty `Voice` and `skipped` went up. A limit was reached, or `apart` has not passed.
- **An important sound drops out.** Raise its priority. A loud `normal` sound never replaces a `high` one.
- **Too much is `high`.** Then loudness decides again. Keep `high` and `vital` for a few sounds.

[Compiled example](recipes/many-shots.md) · [How this was measured](progress.md#play-many-sounds-at-once) · [How it works](engineering/how-it-works.md#many-sounds)
