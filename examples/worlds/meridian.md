# Blue Meridian

[Enter the fjord](https://raysynapse.com/?world=meridian). It is night in an inlet below a glacier, under northern lights and a planet with rings. In 18 seconds a humpback whale dives, leaps out of the water beside you and swims away.

| Time | What to watch |
| --- | --- |
| 0–3 s | The tail stands before the glacier and slides under. Look for the lamps of the station, their gold strips on the water and the boat. |
| 6.6 s | The head breaks the surface. The water rises over it first, then tears into a ring. |
| 8.35 s | The top of the leap. Two thirds of the whale are out of the water, and strands run off the belly and the flippers. |
| 9.7–11 s | It rolls and falls. White water leaves to both sides, then the hole closes and throws up a second burst. The floes ride on the waves. |
| 13.7 s | It breathes out. The back passes, then the tail rises for the next dive. |

## Look closer

Press **Space** to pause and **backtick** to fly. Good places are the head at 8 seconds, the walkway of the station, the caves of the glacier and the ice floes from just above the water. Press **R** to return. There is no collision detection.

Two more cameras belong to the scene. In the [player](main.cpp), `--variant head` stays beside the eye from 6.8 to 9 seconds. `--variant shore` watches the leap from the snow.

## How it is made

- **The whale** is 14 metres long. [whale.py](fjord/author/whale.py) builds it from curves, with grooves, knobs, barnacles, scars and 19 joints. [timeline.hpp](fjord/timeline.hpp) moves it like [measured humpbacks](https://elifesciences.org/articles/51760): it leaves the water with 8 metres a second. A test checks the speed, the fall and the loop.
- **The water** follows formulas for waves that spread from a blow. The surface, the floes and the boat ride on the same ones.
- **The spray** is geometry. [spray.hpp](fjord/spray.hpp) gives each clump of drops and each sheet its birth and speed once. The [shader](fjord/shaders/spray.slang) flies it from there, so you can scrub. Thrown water is cut out of its pictures instead of blended. That lets the renderer follow every clump, so it stays sharp in motion.
- **The land** comes from [real heights of the Teton Range](fjord/author/land.py), turned into two shores and a far range. Scanned rock and snow cover it.
- **The ice** comes from [ice.py](fjord/author/ice.py): a front with towers, caves and fallen parts, bergs, plates and pancakes.
- **The station and the boat** come from [station.py](fjord/author/station.py).
- **The reflections** of sky, mountains and glacier come from a small panorama that is [baked from the scene](fjord/author/surroundings.py). [light.hpp](fjord/light.hpp) stores the result, so the page has nothing to bake when it starts.

The scene draws with the ordinary Stage and Pipeline of the renderer, on Direct3D 12 and WebGPU. It adds five surface shaders and no pass of its own. Surfaces that need nearly the same work share a shader, because a browser compiles each of them on the first visit.

## Quality

| Setting | What you get |
| --- | --- |
| High | Every pixel drawn, fine reflections of near things, contact shade, three shadow cascades |
| Medium | Two thirds of the pixels in each direction, coarser reflections of near things, three cascades |
| Low | Two thirds of the pixels in each direction, reflections from the panorama only, two cascades |

The player picks a setting by itself and reports it. [The sources](fjord/sources.json) name every downloaded file with its licence. The rest is original work under the [MIT license](../../LICENSE).
