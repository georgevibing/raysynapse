# Follow, blend and cut cameras

Give your game a camera that trails the player, turns with the mouse or stick, stays out of walls and hands over to a cutscene without a jump. Each frame you offer the cameras that want the picture and the highest priority wins. Your own camera is one more offer, with the same blends and cuts.

## Turn it on

A new game has this in `views.hpp`. Drag, or move the right stick, to look around. `WASD` moves the player as the camera sees it, C picks a camera of the level and backtick flies. In your own loop link `RaySynapse::render` and include one header.

```cpp
#include <raysynapse/render/camera-director.hpp>
namespace cam = raysynapse::camera;

enum class View { play, aim, scene };
cam::Subject hero;
cam::Orbit follow{.distance = 4.6f, .settle = .3f};
cam::Orbit shoulder{.distance = 1.8f, .shoulder = {.5f, .2f, 0}, .settle = .1f};
cam::Director cameras;

// Once a frame, after the player has moved.
hero.move(player + glm::vec3(0, .85f, 0));
cameras.offer(View::play, follow.update(hero, look, seconds), {.name = "follow"});
if (aiming)
    cameras.offer(View::aim, shoulder.update(hero, look, seconds),
                  {.priority = 1, .enter = .25f, .leave = .35f, .name = "aim"});
cameras.step(seconds);

// For each picture.
const cam::Frame shot = cameras.frame(width, height);
const raysynapse::render::ViewInput view{.camera = shot.camera, .width = width, .height = height,
                                     .sampling = raysynapse::render::Sampling::temporal, .shot = shot.number};
```

Stop offering a camera to end it. Then the next best one takes over. Pass `shot.number` on, because a new number tells the renderer that the picture cut. Edges, shadows and exposure then start again together.

| Offer | Default | Effect |
|---|---|---|
| `priority` | 0 | The highest wins. Among equals the one that started last wins |
| `enter` | 0 | Seconds to blend in. 0 cuts |
| `leave` | 0 | Seconds to blend back when this camera ends. 0 cuts |
| `name` | none | What `why()` calls it |

A blend starts from the picture on screen, at the speed it has. So you can interrupt one with another at any time. Two cameras that look at the same subject curve around it.

### Use your own camera

Fill in a `cam::State`, aim one with `cam::look(eye, target)`, or convert the camera you already have with `cam::from(perspective)`. Offer it like the others. The director never moves a camera that you place, unless you set its `walls` and `pivot`.

```cpp
cameras.offer(View::scene, cam::look({3, 1.2f, 5}, door, {.focal = 50}), {.priority = 5, .enter = 1.2f, .name = "door"});
```

You can also leave all of this out and hand the renderer a [`Perspective`](cameras.md) yourself.

### Tune the follow camera

`settle` is the time in seconds until 99% of a gap is closed. 0 is rigid. It gives the same motion at every frame rate. Looking around never waits for it.

| Field of `Orbit` | Default | Effect |
|---|---|---|
| `distance` | 4.6 | Metres to the subject. 0 is a first-person view |
| `shoulder` | 0, 0, 0 | Moves the eye right, up and back, in metres |
| `settle` | .42 | How softly it trails the subject |
| `slack` | 1.5 | It never trails further than this, in metres |
| `lowest`, `highest` | -1.3, .14 | Limits of the pitch in radians. Use -1.5 and 1.5 in first person |
| `lens` | 30.5 mm | `.focal` in millimetres on a sensor 24 mm high. `Lens{}.fov(radians)` takes an angle |
| `walls` | true | Comes closer when something is in the way |

`lens.stop` and `lens.shutter` add [focus and motion blur](game-optics.md). `lens.frame` keeps a scene whole in a narrow window. With `.frame = 16.f / 9` the view opens up on a phone held upright until the full width shows.

### Keep several in the picture

Pass whoever belongs in the picture as the last argument. The camera moves back and to the side until all of them show, and eases back when you stop passing them.

```cpp
std::vector<cam::Body> company; // Fill it each frame: {.position = enemy, .radius = 1}.
cameras.offer(View::play, follow.update(hero, look, seconds, company), {.name = "fight"});
```

`hero.radius` is the room that the subject itself needs, 1 metre by default. For a vehicle or a giant take it from `stage.bounds`.

| Field of `Orbit` | Default | Effect |
|---|---|---|
| `farthest` | 20 | It never stands further back than this. Then the others drop out, never the subject |
| `gather` | 1.2 | How softly it makes room, as `settle` |
| `roam` | 0 | Metres the subject can move before the camera follows. Calms small steps and hops |
| `recentre` | 0 | Seconds without look input until it turns behind a walking subject. 0 never does |

Walls and focus count from the subject, not from the middle. [A recipe](recipes/keep-everyone-in-view.md) has a whole fight. Offer `recentre` as a setting, because players differ.

### Shake the picture, and let players turn it off

`cameras.shake(.3f)` is a heavy step and `cameras.shake(1)` an explosion beside the camera. It dies away within a second. `State::handheld` sways the picture all the time, like a camera on a shoulder. Both turn the view and never move it, and `cameras.shown()` leaves them out, so aiming stays steady.

`cameras.comfort` has `shake`, `motionBlur` and `focusBlur`, from 1 down to 0. Put them in your settings menu. Shaking and blurred pictures make some people ill.

### Stay out of walls

Tell the director what is in the way. It returns how far a ray gets. Leave out the player, or the camera sits in its back.

```cpp
cameras.walls = [&](const raysynapse::render::Ray& ray) {
    const auto hit = stage.pick(ray, [&](raysynapse::stage::Object o) { return o != player; });
    return hit ? hit->distance : ray.distance;
};
```

The [ray of a physics world](physics.md#ask-about-the-world) is faster and works the same way. The camera comes closer at once, waits `hold` seconds and eases back over `back` seconds. `room()` is the distance that is left. Fade the player when it is small.

### Teleport and respawn

Call `hero.teleport(place)` instead of `hero.move(place)`. The camera jumps along and the picture cuts.

## Cost

The cameras run on the CPU, without a buffer or a shader, in under a microsecond a frame. A wall check asks five rays a step. With `stage.pick` they read every triangle of an object they cross. In the starter's yard that takes a microsecond, over one ground of 10,000 triangles 0.2 ms, and ten times that for 100,000. Give a detailed level simple shapes to ask. [Measured times](progress.md#follow-blend-and-cut-cameras).

## Limits

- A camera with perspective and one without cannot blend. The picture cuts.
- The company fits a window at least as wide as `lens.frame`, or a square one without it.
- Walls push a camera towards its subject and nowhere else. It does not look for a better side.
- All cameras share `nearClip` and `farClip` of the director, so a blend cannot make shadows and fog jump.
- A blend goes straight or around the subject. It checks walls only for a camera with `walls` set.
- In [TypeScript](typescript.md#follow-blend-and-film) a page brings its own flying camera, and `Fly` is C++ only.

## When it fails

- **The wrong camera has the picture.** Print `cameras.why()`. It names the camera, its priority and the last cut or blend. `./dev shot --json` reports the same line as `camera.why`.
- **`Cut because of a sudden move`.** A camera moved too far for one frame. Call `teleport` on its subject, or raise `State::jumps` on your own camera.
- **`No camera was offered. The last view is kept`.** Offer at least one camera in every frame.
- **`Camera follow was offered twice in one frame`.** Each name takes one camera a frame. Use another value of your enum.
- **The camera stands far back all the time.** The list of others holds somebody far away. Pass only who counts now.
- **The camera sits inside the player.** The `walls` function reports the player. Leave it out, with everything it carries.
- **The player shakes against a still world.** Offer the camera after the player has moved, with the position that this frame draws.

[Compiled example](../examples/starter/template/views.hpp) · [How this was measured](progress.md#follow-blend-and-cut-cameras) · [How it works](engineering/how-it-works.md#game-cameras)
