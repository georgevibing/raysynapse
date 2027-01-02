# Mix music, speech and effects

Keep speech clear and the whole game at the right loudness. Music goes down while somebody talks, and a crowd of shots stays in its place. Saved mixes change many volumes together, for a menu or underwater. Files from different sources play equally loud. A limiter keeps the sum from clipping, and a meter shows how loud it is.

## Use it

Turn music down while there is speech. Say it once, after you made the `Mixer`:

```cpp
sounds.duck(sound::groups::music, sound::groups::speech);
```

Play each sound in its [group](sound.md#set-the-volume-of-music-effects-and-speech):

```cpp
sounds.play("theme", {.loop = true, .group = sound::groups::music});
sounds.play("hello", {.group = sound::groups::speech});
```

`Duck` sets how far and how fast. By default music falls by 9 dB in 0.15 seconds, waits 0.4 seconds in a pause and comes back in 0.8 seconds. Speech from far away that nobody can hear changes nothing.

### Turn down only the high tones

A radio over twenty engines needs room where voices are clear, and the engines need their growl. `from` leaves everything below it alone:

```cpp
sounds.duck(engines, radio, {.volume = .4f, .attack = .02f, .from = 2500}); // Hertz.
```

Tones up to 2,500 Hz stay within half a decibel. Those an octave above fall by nearly all that `volume` says.

### Hold a loud group in its place

When many sounds start at once, the limiter turns the whole mix down for a moment, music and speech too. Hold the group that causes it:

```cpp
const auto fight = sounds.group("fight");
sounds.hold(fight, sound::decibels(-7));
```

The peaks of the group and of everything below it now stay under that level. One blow is as loud as before, and thirty at once no longer press the music. Choose a level a little above what a single loud sound reaches. `state().held` says by how many decibels a group is turned down now. `hold(fight, 1)` ends it.

The level counts before the volumes of the groups above. So a player who turns the effects down hears the same mix, only quieter.

### Save a mix and blend it in

A saved mix says what happens to some groups. Blend it in and out:

```cpp
sounds.save("under water", {{sound::groups::effects, .6f, 700}, {sound::groups::music, .5f}});

sounds.blend("under water", 1, .4f); // All of it, in 0.4 seconds.
sounds.blend("under water", 0, .8f); // Gone again.
```

Each part has a group, a volume and the highest tone in hertz that still passes. A mix works on top of the volumes that the player chose, so the settings menu keeps its values. Several mixes can be in use at once, each by any amount from 0 to 1.

### Muffle one sound or a group

```cpp
sounds.treble(radio, 1200, .2f);                 // Behind a door.
sounds.treble(sound::groups::effects, 24000);    // All tones again.
```

### Bring files to one loudness

Downloaded and recorded files are rarely equally loud. Give a group a level, and each file is turned to it when it starts:

```cpp
sounds.level(sound::groups::speech, -20); // LUFS, the unit of loudness.
sounds.level(sound::groups::music, -26);
```

### Hit the loudness that players expect

`state().loudness` is the loudness of all that was heard, and `loudnessNow` that of the last 3 seconds. Play for half an hour with every volume at full, then compare. `measure()` starts again.

| Where people play | Aim for |
|---|---|
| Television and computer | -24 LUFS, 2 more or less |
| Phone, tablet and web page | -16 to -18 LUFS |

If you are off, change `Config::volume`. `state().limited` should stay near 0. When it often passes -3, sounds are too loud together. [Hold the loudest group](#hold-a-loud-group-in-its-place).

## Cost

- **Processor.** The meter takes 0.007 ms of every 21 ms and always runs. A duck or a mix takes less. Muffling 64 sounds takes 0.05 ms.
- **A held group, or one with `from`.** 0.01 to 0.02 ms of every 21 ms, and 0.1 ms with headphones. Other groups cost next to nothing.
- **Memory.** 12 kB for the meter and 150 kB for the groups. From the ninth group that is held or has a duck with `from`, each takes about 17 kB more.

## Limits

- **Numbers.** There is no limit to groups, held groups, ducking rules and saved mixes. Each one takes a little time in every block. A group stays as long as the `Mixer`, so make one for a kind of sound and not for each object.
- **Ducking.** It is on or off. Very quiet speech counts as silence, and `Duck::above` sets from where.
- **Level.** A quiet file with loud peaks is only turned up until its peaks are at full level. A new level counts for sounds that start after it.
- **The limiter.** It holds the peaks of everything at -1 dBFS. `Config::ceiling` sets another level as a factor, and 0 turns the limiter off for an offline mix. Keep it on for speakers and headphones, because it protects them and the ears of the player.
- **A held group.** It is heard 2 ms later than the rest. Its echo goes down with it.
- **Other effects.** There is no equalizer or compressor for a group.

## When it fails

- **`The rule would also lower "speech"`.** The group to duck contains the one that is listened for. Duck `music`, not `all`.
- **`No mix of that name was saved`.** The message lists the names. Call `save` first.
- **`Config::ceiling is ...`.** The `Mixer` throws `std::invalid_argument` for a value outside of 0 to 1. Write `sound::decibels(-3)` for -3 dBFS.
- **Music does not go down.** Speech has to play in `groups::speech`, or in a group below it, and be louder than `Duck::above`.
- **Music pumps up and down.** Raise `hold`, so that it stays down in longer pauses.
- **The loudness reads -70.** Nothing was heard yet, or a volume is at 0.

[Compiled example](recipes/duck-the-music.md) · [How this was measured](progress.md#mix-music-speech-and-effects) · [How it works](engineering/how-it-works.md#mixing)
