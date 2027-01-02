# Film a cutscene

Tell a moment of your game with real film shots. Set a few keys for the camera, its lens and its focus, put shots one after another with cuts between them, and glide back to the player at the end. The same code runs at every frame rate and can be skipped at any time.

## Use it

Link `RaySynapse::render` and include one header. The film plays through the [director](game-cameras.md), which cuts, blends and tells the renderer.

```cpp
#include <raysynapse/render/camera-shots.hpp>
namespace cam = raysynapse::camera;

const cam::Key arrive[] = {
    {.at = 0, .eye = {6, 1.2f, 8}, .target = {0, 1, 0}, .focal = 35},
    {.at = 4, .eye = {3, 1.4f, 5}, .target = {0, 1.3f, 0}, .focal = 35, .rest = true},
};
const cam::Key face[] = {
    {.at = 0, .eye = {1, 1.6f, 1.4f}, .target = {0, 1.6f, 0}, .focal = 85, .stop = 4},
};
const cam::Shot shots[] = {{.keys = arrive}, {.keys = face, .seconds = 3, .handheld = .5f}};
cam::Film intro{shots}; // Keep the keys alive as long as the film.

intro.play(); // Once, when it begins.

// Once a frame, before cameras.step(seconds).
intro.update(seconds);
if (intro.playing())
    cameras.offer(View::scene, intro.state(), {.priority = 10, .leave = .8f, .name = "intro"});
if (intro.passed(4.5f))
    speak("Who goes there?");
```

`intro.stop()` skips the rest. The follow camera then blends in over `leave` seconds. `intro.play(4)` goes to the fourth second and shows the same picture as playing up to it.

| Field of `Key` | Default | Effect |
|---|---|---|
| `at` | 0 | Seconds since the start of the shot |
| `eye`, `target` | | Where the camera is and what it looks at, in metres |
| `focal` | 35 | Focal length in millimetres. 24 is wide, 50 looks natural and 85 suits a face |
| `stop` | 0 | The f-number. 2 blurs the distance a lot and 8 a little. 0 keeps everything sharp |
| `focus` | the target | The point in the world that is sharp. Move it from key to key to lead the eye |
| `roll` | 0 | Leans the camera, in radians |
| `rest` | false | The camera comes to rest at this key |

| Field of `Shot` | Default | Effect |
|---|---|---|
| `seconds` | 0 | Length of the shot. 0 ends it with its last key |
| `shutter` | 180 | [Motion blur](game-optics.md) as the angle of a film shutter. 0 turns it off |
| `handheld` | 0 | 1 sways like a camera on a shoulder |
| `frame` | 16:9 | This much always shows, also in a narrow window |

The blur draws once you hand it to the renderer with `effects.finish.blur(shot.blur)`.

### Attach a shot to something

Write the keys around the origin and place them beside a door, a ship or a character. The matrix may turn and move.

```cpp
cameras.offer(View::scene, cam::within(shipInWorld, intro.state()), {.priority = 10});
```

### Slide along a rail

A `Rail` is a smooth path through points, measured in metres. This camera slides beside the player.

```cpp
const glm::vec3 points[] = {{-8, 2, 5}, {0, 2.5f, 6}, {8, 2, 4}};
const cam::Rail rail{points};
cameras.offer(View::scene, cam::look(rail.at(rail.nearest(player)), player), {.priority = 1, .enter = 1});
```

### Animate the camera in Blender

A [level](levels.md) brings its moving cameras as film shots. Give each shot its own camera. It may ride on another object, follow one with a constraint or zoom.

1. Bind each camera to a marker where its shot begins, with **Marker > Bind Camera to Markers**.
2. Run these lines in Blender's Python console. They write the cuts and the focus into custom properties, because glTF has no place for them.
3. Export as [the level guide](levels.md#export-settings) says, but with **Animation** on, **Animation Mode: Scene** and **Export Animation Pointer** on.

```python
import bpy
scene = bpy.context.scene
rate = scene.render.fps / scene.render.fps_base
cuts = sorted((m for m in scene.timeline_markers if m.camera), key=lambda m: m.frame)
for cut, end in zip(cuts, [m.frame for m in cuts[1:]] + [scene.frame_end + 1]):
    cut.camera["start"], cut.camera["seconds"] = cut.frame / rate, (end - cut.frame) / rate
for o in scene.objects:
    if o.type == "CAMERA" and o.data.dof.use_dof:
        o["stop"] = o.data.dof.aperture_fstop
        o["focus"] = o.data.dof.focus_object or o.data.dof.focus_distance
```

[This recipe](recipes/film-from-blender.md) plays the film, cut as in Blender:

```cpp
cam::Film scene = world->level->film();                    // All of them.
cam::Film ending = world->level->film({"Arrive", "Face"}); // Or these, by the name of the camera.
```

You can also write the properties by hand, in any tool:

| Property | Meaning |
|---|---|
| `start` | Where the shot begins on the timeline, in seconds. Without it, at the first key |
| `seconds` | Its length. Without it, up to the last key. A still camera needs it |
| `stop` | The f-number |
| `focus` | Metres, or the object that stays sharp, also while it moves |
| `handheld` | As in a shot |

### Use a single shot

`cam::sample(keys, seconds)` gives the camera at one moment without a film. It works without a director too: `cam::sample(keys, t).view(aspect)` is a [`Perspective`](cameras.md).

### Record it as a video

Save this as `film.json` beside the game. It presses Enter, which starts the film in [the recipe](recipes/cutscene.md), and keeps every frame.

```json
{ "fps": 24, "size": [1920, 1080], "steps": [{ "wait": 1 }, { "record": "intro", "steps": [{ "press": "enter" }, { "wait": 8 }] }] }
```

Then run `./dev shot --input film.json --out film`. The game moves by exactly 1/24 of a second a picture, however long a picture takes, so nothing stutters. The answer names the folder and the [ffmpeg](https://ffmpeg.org) command that makes an `.mp4` of it. For finer edges record at twice the size and add `-vf scale=iw/2:ih/2` to that command. Every other step is in the [script format](agent-json.md#input-script-format).

## Cost

A film runs on the CPU in under a microsecond a frame and allocates only when you make it. A recording at 1280 × 720 saves about 6 pictures a second in a browser on a MacBook Air. Focus and motion blur cost time on the graphics card, as [their guide](game-optics.md#cost) says.

## Limits

- Shots follow each other with a cut. For a move between two of them write one shot with more keys.
- The camera turns on the shortest way from target to target. Keep the target away from the eye.
- The film moves the camera only. Start animations, lights and speech with `passed(seconds)`.
- A recording has no sound and shows the HUD. Draw none while the film plays for a clean picture. Two runs of it look alike and may differ by 1 of 255 in single pixels.
- After a cut a recording calls `update` with a step of 0 seconds up to 16 times, so the first picture is as clean as the others. Do not divide by the step.
- From Blender comes one shot for each camera. Shutter, an animated f-stop and a second marker on the same camera stay behind.
- The film stays inside walls when its keys do. The director never moves an authored camera.

## When it fails

- **`Key 2 of a shot must come later than the key before it`.** Sort the keys by `at` and give each its own time.
- **`Shot 1 has no length. Set its seconds`.** A shot with one key does not know when to end.
- **`Key 1 of a shot needs a target away from its eye`.** Move the target of that key. The first key is 0.
- **The game camera has the picture.** The film needs the highest priority. Print `cameras.why()`.
- **`The level has no film shot "Face"`.** That camera stands still in the file. The report of `./dev` lists the shots it found, and says why a camera is not one.
- **Nothing is blurred.** Set `stop` on the keys and call `effects.finish.blur(shot.blur)`.
- **The moment never passes.** Call `intro.update` once in every frame, also while it does not play.

[Watch one live](https://raysynapse.com/?world=flats&variant=film) · [Compiled recipe](recipes/cutscene.md) · [How this was measured](progress.md#film-shots-lenses-and-shaking) · [How it works](engineering/how-it-works.md#film-shots)
