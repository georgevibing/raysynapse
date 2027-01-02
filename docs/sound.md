# Play sounds

Play `.wav`, `.ogg` and `.mp3` files from a folder, by name. Sounds start, stop, repeat without a gap, fade and change pitch, and the mix never clips. The same calls work on Windows and in the browser. The module is optional. A game that does not link it pays nothing and can bring its own audio.

## Use it

New games have it. Put a file in `sounds/` and play it from `main.cpp`:

```cpp
sounds.play("jump"); // sounds/jump.wav, .ogg or .mp3
```

An older game or your own host links the module and makes one `Mixer`:

```cmake
set(RAYSYNAPSE_BUILD_SOUND ON)          # Before adding the engine
target_link_libraries(my_player PRIVATE RaySynapse::sound)
```

```cpp
#include <raysynapse/sound/sound.hpp>

raysynapse::sound::Mixer sounds(content / "sounds");

sounds.play("jump");
sounds.update(seconds); // Once a frame.
```

Copy `sounds/` beside the player and [preload it](../examples/starter/template/CMakeLists.txt) for the browser, as the starter does.

### Change a sound while it plays

`play` returns a `Voice`. Keep it for a sound you want to change or stop:

```cpp
motor = sounds.play("motor", {.volume = 0, .loop = true});

sounds.volume(motor, .35f * speed, .12f); // Over 0.12 seconds, so nothing clicks.
sounds.pitch(motor, .7f + .4f * speed, .2f);
sounds.stop(motor, .5f);                  // Fade out for half a second.
```

A voice that has ended ignores these calls and they return false. It never touches another sound. For steps, shots and engines see [sounds that feel alive](sound-feel.md).

| `Play` option | Meaning | Default |
|---|---|---|
| `volume` | Factor. `decibels(-6)` gives 0.5 | 1 |
| `pitch` | Speed, 1/16 to 8. 2 is an octave higher | 1 |
| `pan` | -1 is left, 1 is right | 0 |
| `treble` | Highest tone in hertz. 800 is behind a wall | 24000 |
| `at` | A [place in the world](sound-space.md) | At the player |
| `loop` | Repeat between the loop points of the file, or all of it | false |
| `fade`, `delay`, `from` | Seconds to fade in, to wait and to skip | 0 |
| `paused` | Start with `resume` | false |
| `when` | Start on a [beat of the music](music.md#follow-the-beat) | `now` |
| `group` | What it is turned down with | `groups::effects` |

### Set the volume of music, effects and speech

Every sound belongs to a group. Turn one down in your settings menu, or pause it:

```cpp
sounds.volume(sound::groups::music, .4f);
sounds.pause(sound::groups::effects); // The menu is open. Music plays on.
```

The groups are `all`, `music`, `effects`, `speech` and `menus`. Make your own with `sounds.group("engines")`. [Mixing](sound-mix.md) turns music down under speech, and [music](music.md) has calls of its own.

### Move a mouth with a voice

`sounds.mouth(voice)` gives the shape of the mouth at this moment, read from the sound itself. `stage.face(object)->mouth(…)` shows it. See [speech](speech.md).

### Load before the first use

A file is read when it is first played, in the background, and starts a moment later. Call `sounds.load("jump")` while the level loads and it starts at once. `load(name, bytes)` takes a file from memory, and replaces the sound of that name while the game runs. [The Last Coal](../examples/last-coal/audio/README.md) downloads its tracks this way, after the player asks for sound. A page in [TypeScript](typescript.md#play-sound) loads all of its sounds by name.

### Tell the player when sound is blocked

Browsers play nothing until the player clicks, taps or presses a key. The `Mixer` waits for that by itself. Loops then start where they would be, and short sounds that are over stay silent. Show a hint while it waits:

```cpp
if (sounds.state().status == sound::Status::blocked)
    hud.text("Click, tap or press a key for sound", {34, 195}, 18);
```

`sounds.why("jump")` says why [a sound is silent](sound-tools.md). `state()` also gives the reason in words, the speakers, the delay and the memory. `json()` gives the same to [tools and agents](agents.md).

## Cost

- **Processor.** The mix runs beside the game, never in your frame. 64 sounds take less than 0.1 ms of every 21 ms, or 0.15 ms with changed pitch. The browser takes up to a half more.
- **Memory.** A second of stereo takes 192 kB, whatever the size of the file. Files over 20 seconds stay compressed and are [read while they play](music.md#cost). `Config::memory` allows 128 MB, and a file of any length can stay in memory within it.
- **Delay.** About 20 to 30 ms from `play` to the speakers, and one frame.
- **Download.** About 130 kB in the browser. A game that [moves mouths](speech.md) downloads 40 kB more.

## Limits

- **Formats.** WAV with 8 to 32 bits, Ogg Vorbis and MP3. No Opus, FLAC or AAC. Surround files fold down to stereo.
- **Loops.** WAV and Ogg Vorbis repeat exactly. An MP3 does when its encoder wrote how much silence it added, as LAME does.
- **Voices.** 512 sounds at once, or as many as `Config::voices` says. The [64 most important](sound-voices.md) are heard.
- **Length.** 22,369 seconds for one file, a little over six hours.
- **The game stops.** The mix fades out when `update` has not been called for a second, for example in a hidden tab, and goes on afterwards. `Config::keepPlaying` turns that off.
- **iPhone.** The silent switch mutes the page.
- **Without speakers.** The game runs as always. The state says `silent`, and speakers that are plugged in later are used.

## When it fails

Nothing here throws while you play. Only the constructor of `Mixer` does, for an option of `Config` that is out of range. Each problem is printed once and kept in `problems()`:

- **There is no such file.** The message names the folder and the closest name.
- **This is not a sound file**, or it is empty or compressed. Export it as WAV, Ogg Vorbis or MP3.
- **Several files have this name.** `jump.wav` and `jump.ogg` are both there. Play `"jump.wav"`.
- **It was still loading half a second after it was played.** Call `load` earlier.
- **All 512 voices are in use.** A loop that starts every frame is the usual cause.
- **Its samples exceed `Config::memory`.** Raise it, or lower `Config::stream` so that the file is read while it plays.
- **No sound at all.** Read `state().status` and `state().reason`. Pages need `https` or `localhost`.
- **A phone lost the sound after a call.** `restart()` opens the speakers again. Put it in your settings.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md#play-sounds) · [How it works](engineering/how-it-works.md#sound)
