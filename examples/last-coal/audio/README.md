# Mix the fire

[Open The Last Coal](https://raysynapse.com/last-coal/) and press **M**. If the scene is paused, press **Play**. Scroll close to the bowl, trigger a gust and cut the fuel. Listen for the last dry pops after the flame dies. Press **M** again to hear the scene without music, then once more for silence.

## Follow the scene

Both players read the same [C++ controls](../sound.hpp) after the [scene update](../scene.hpp). A camera move changes the balance and brightness of the fire. Wind lifts the grass recording and lowers the music. The crackle follows the heat left in the coals. The music stays wide as you turn.

~~~cpp
shot.update(width, height, true);
const auto levels = coal::sound::mix(shot.frame);
sounds.volume(fire, levels.fire, .08f); // Over 0.08 seconds.
sounds.treble(fire, levels.cutoff, .08f);
~~~

Read `fire`, `embers`, `wind` and `score` as linear gains and `cutoff` in hertz. Reading these values needs no GPU readback. The example owns this mix.

[One file](../playback.hpp) plays four seamless stereo loops with the [sound module](../../../docs/sound.md), the same on Windows and in the browser. The flame and the embers have a [place in the world](../../../docs/sound-space.md), the bowl, so they move across the speakers as you turn and sound from in front or behind with headphones on Windows. The different lengths of the loops keep the same crackle from landing on the same note every time. The mix follows the simulation, but individual pops are field recordings and do not track individual sparks.

In the browser [the button](../sound.mjs) downloads the tracks after the first click and hands them over with `load(name, bytes)`. Copy it when your page should start small.

| Layer | Length | CC0 recording |
| --- | --- | --- |
| Flame | 32 s | [Fireplace #4](https://bigsoundbank.com/fireplace-4-s2856.html) by Joseph Sardin |
| Embers | 23 s | [Fireplace #2](https://bigsoundbank.com/fireplace-2-s0031.html) by Joseph Sardin |
| Wind | 29 s | [Wind in Tall Grass](https://bigsoundbank.com/wind-in-tall-grass-s0908.html) by Joseph Sardin |
| Music | 52 s | [C Beams](https://freemusicarchive.org/music/John_Bartmann/100-ambient-atmospheric-soundtracks-straylight-drones-collection/c-beams-master/) by John Bartmann and [Ambient Guitar Atmosphere 2](https://freesound.org/people/Solar01/sounds/671836/) by Solar01 |

## If you hear nothing

The players start silent. The browser requests 2.60 MiB on the first click. Keep the tab visible or the Windows player in front. Press **R** to rewind all four tracks. If a track fails, the fire keeps running. Restore the four MP3s under `player/audio/` and press **M** to retry. Speakers that you plug in later are used by themselves. In the browser console, `inspectSound()` says what plays and what does not. Native debug and capture runs stay silent. The [18-second film](https://raysynapse.com/media/last-coal.mp4) has its own stereo mix and volume control.

## Rebuild the soundtrack

For the film, use the four MP3s already in this checkout. From the repository root, run these commands with FFmpeg, FFprobe, Python 3.13, NumPy 2.5.4 and SciPy 1.18.1. Choose a new output folder for each edit.

~~~sh
python -B examples/last-coal/audio/film.py out/film-audio
python -B examples/last-coal/audio/film.py --check website/media/last-coal.mp4
~~~

[The film mix](film.py) checks the source hashes and writes a 24-bit `mix.wav` and an AAC-LC `mix.m4a`. Both are 48 kHz stereo. To pair the music with your own silent 540-frame edit at 30 fps, copy both streams and check the result.

~~~sh
ffmpeg -n -i out/picture.mp4 -i out/film-audio/mix.m4a -map 0:v:0 -map 1:a:0 -c copy -movflags +faststart out/film.mp4
python -B examples/last-coal/audio/film.py --check out/film.mp4
~~~

The bass rises as the camera moves from water to hot wood at 5.25 s. Listen for the wind changing direction around 13.2 s, then for the crackle above the receding fire after 15.5 s. Three passages of the flame recording overlap to avoid metallic knocks. The guitar and drone play continuously.

The check decodes the first audio track, verifies 18 seconds from time zero and measures the fades, peaks and mono balance. This edit targets −16 LUFS within 0.3 LU, at most −2 dBTP and no more than 2 LU of loss in mono. These are mix choices. If the duration changes after muxing, check the video frame count and audio start time. Use `mix.wav` for further editing and copy the AAC stream for delivery.

## Rebuild the player loops

The [normal build](../README.md#run-from-source) includes the finished loops. To regenerate them from the original recordings, use the five entries with an output in the [source register](sources.json). Save each download under its listed filename in `out/coal-audio/sources/`. The [mastering script](master.py) verifies their hashes before using them.

The following PowerShell 7 commands use a Windows developer shell and FFmpeg with libmp3lame. Write edits outside the checkout’s source folders.

~~~powershell
make coal
$audio = "examples/last-coal/audio"
$work = "out/coal-audio"
New-Item -ItemType Directory -Force $work | Out-Null
$tracks = "$work/loops"
python "$audio/master.py" --sources "$work/sources" --tracks "$tracks"
out/coal-native/sound-tests.exe --cues > "$work/cues.csv"
python "$audio/master.py" --tracks "$tracks" --cues "$work/cues.csv" --wave "$work/scene.wav"
~~~

The last two commands reproduce the earlier 12-second study. The [cue export](../sound-tests.cpp) follows the camera, fuel and wind for 720 simulation ticks. The file mix interpolates those cues, fades both ends and targets −18 LUFS. Check the first camera pullback, the gust and the transition to coals in stereo and mono before replacing any assets. See the [review](../../../docs/progress.md#the-last-coal--sound) for the comparison.
