# Mix the fire

[Open The Last Coal](https://georgevibing.github.io/raysynapse/last-coal/) and press **M**. If the scene is paused, press **Play**. Scroll close to the bowl, trigger a gust and cut the fuel. Listen for the last dry pops after the flame dies. Press **M** again to hear the scene without music, then once more for silence.

## Follow the scene

Both players read the same [C++ controls](../sound.hpp) after the [scene update](../scene.hpp). A camera move changes the balance and brightness of the fire. Wind lifts the grass recording and lowers the music. The crackle follows the heat left in the coals. The music stays wide as you turn.

~~~cpp
shot.update(width, height, true);
const auto levels = coal::sound::mix(shot.frame);
~~~

Read `fire`, `embers`, `wind` and `score` as linear gains. Apply `pan` (−1 left, +1 right) and `cutoff` (Hz) to the first two layers. Smooth changes on your audio clock. Reading these values needs no GPU readback. The example owns this mix. The renderer has no audio dependency.

[Web Audio](../sound.mjs) and [XAudio2](../sound-win.cpp) play four seamless stereo loops at 48 kHz. Their different lengths keep the same crackle from landing on the same note every time. The two players use different filters and gain ramps. The mix follows the simulation, but individual pops are field recordings and do not track individual sparks.

| Layer | Length | CC0 recording |
| --- | --- | --- |
| Flame | 32 s | [Fireplace #4](https://bigsoundbank.com/fireplace-4-s2856.html) by Joseph Sardin |
| Embers | 23 s | [Fireplace #2](https://bigsoundbank.com/fireplace-2-s0031.html) by Joseph Sardin |
| Wind | 29 s | [Wind in Tall Grass](https://bigsoundbank.com/wind-in-tall-grass-s0908.html) by Joseph Sardin |
| Music | 52 s | [C Beams](https://freemusicarchive.org/music/John_Bartmann/100-ambient-atmospheric-soundtracks-straylight-drones-collection/c-beams-master/) by John Bartmann and [Ambient Guitar Atmosphere 2](https://freesound.org/people/Solar01/sounds/671836/) by Solar01 |

## If you hear nothing

The players start silent. The browser requests 2.60 MiB on the first click. Keep the tab visible or the Windows player in front. Press **R** to rewind all four tracks. If a track or playback device fails, the fire keeps running. Restore the four MP3s under `player/audio/`, check the output device and press **M** to retry. Windows needs Media Foundation and XAudio2. Native debug and capture runs stay silent. The [12-second recording](https://georgevibing.github.io/raysynapse/media/last-coal.mp4) has its own stereo mix and volume control.

## Rebuild the soundtrack

The [normal build](../README.md#run-from-source) includes the finished loops. For a new edit, start with the actual recordings. Use the five entries with an output in the [source register](sources.json). Save each download under its listed filename in `out/coal-audio/sources/`. The [mastering script](master.py) verifies their hashes before using them.

The following PowerShell 7 commands use a Windows developer shell, FFmpeg with libmp3lame, Python 3.13, NumPy 2.5.4 and SciPy 1.18.1. Write edits outside the checkout’s source folders. To mix the shipped tracks without fetching originals, skip the first Python command and set `$tracks` to `"$audio"` before the second.

~~~powershell
make coal
$audio = "examples/last-coal/audio"
$work = "out/coal-audio"
New-Item -ItemType Directory -Force $work | Out-Null
$tracks = "$work/loops"
python "$audio/master.py" --sources "$work/sources" --tracks "$tracks"
out/coal-native/sound-tests.exe --cues > "$work/cues.csv"
python "$audio/master.py" --tracks "$tracks" --cues "$work/cues.csv" --wave "$work/scene.wav"
ffmpeg -i website/media/last-coal.mp4 -i "$work/scene.wav" -map 0:v:0 -map 1:a:0 -c:v copy -c:a aac -b:a 224k -movflags +faststart "$work/audition.mp4"
~~~

The [cue export](../sound-tests.cpp) follows the camera, fuel and wind for 720 simulation ticks. The file mix interpolates those cues, fades both ends and targets −18 LUFS. Audition it at the same loudness as your previous mix. Check the first camera pullback, the gust and the transition to coals in stereo and mono before replacing any assets. See the [review](../../../docs/progress.md#the-last-coal--sound) for the comparison.
