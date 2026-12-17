# Blue Meridian

Open [Blue Meridian](https://georgevibing.github.io/raysynapse/?world=meridian) and watch the inlet below the red mast. A blue trail moves under the ice. A luminous whale breaks the surface, rolls in the air and dives back into the fjord.

| Time | What to look for |
| --- | --- |
| 0–5 s | Look for the spinning wind turbine and the red mast above the pier. Green and violet curtains move above the glacier. |
| 6.6 s | Spray divides around the rising animal. Look for its reflection between the floes. |
| 8.35 s | The flippers spread and the tail bends behind the body. |
| 9.25–12 s | The far flipper skims the water. The head plunges in and the near flipper throws up another plume. |
| 12–18 s | The camera climbs as glowing rings spread across the inlet. |

Drag the timeline to **8.35 s** to pause at the top of the leap. Press **backtick** to fly around the animal. Use **WASD** and the mouse to approach the eye or look along the flippers. Press **backtick** again to return to the route. **Space** resumes playback. **R** resets the flight.

## Change the shot

The [camera module](meridian.mjs) exports the continuous 18-second route and two extra poses for filming. To try a shot, start [the local site](README.md#run-locally), open its home page and run this in the browser console before entering a flight.

```js
const { createWorld } = await import("./worlds/render.mjs")
const { shot } = await import("./worlds/meridian.mjs")
const canvas = document.createElement("canvas")
canvas.width = 1280
canvas.height = 720
canvas.style.cssText = "position:fixed;inset:0;margin:auto;max-width:100%;z-index:9999"
document.body.append(canvas)
const scene = await createWorld(canvas, "meridian")
scene.draw(7.23, shot(7.23, 16 / 9, 1))
```

- Use **1** from 6.84 to 8.05 seconds to follow the head and move toward the eye as it blinks.
- Use **2** at 8.15 seconds for a wide view from the shore.
- Omit the pose argument to return to the default route. Run `scene.close()` and `canvas.remove()` when finished.

## How it works

The [WebGPU shader](meridian.wgsl) defines the landscape and animal as mathematical surfaces. The animal has its own moving coordinate system. The spine bends, the flippers sweep at different times and the tail flexes through the turn. The throat pleats, eyelids, fin ridges and bumps along the jaw change the surface itself. Small luminous spots follow the skin.

The station’s railings, trusses, ladder, turbine and radio mast are built from solid beams and panels. Tilted slabs and smaller broken plates form the glacier front. Each drifting floe has a raised ridge, cut edges and a low shelf at the waterline.

Six timed bursts drive the spray and travelling waves. The shader samples the spray along each view ray up to the nearest solid surface. Earlier poses supply the droplets that trail the animal. A second ray traces the reflection of the whale, spray, station, terrain and sky.

The water stays flat. Moving normals bend the reflection, and the spray and ice motion are scripted. Floes do not collide or appear in reflections. The terrain trace stops at 390 scene units. Thin edges and droplets can shimmer at low resolutions. Free flight has no collision detection.

The code is original to this example and covered by the [repository license](../../LICENSE). A GPT Image study guided the composition. The player generates the geometry, textures and lighting in real time.
