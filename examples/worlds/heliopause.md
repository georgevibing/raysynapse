# Heliopause

[Enter the desert](https://raysynapse.com/?world=heliopause). A machine ring stands in red dunes. In 18 seconds the sun goes dark inside it, the ring opens onto a black hole, and the evening comes back.

| Time | What to watch |
| --- | --- |
| 0–5 s | Low sun shines through the ring and lights a strip of sand. Thin sheets of sand blow over the crests. A dark disc touches the sun and the drive starts to turn. |
| 5–8 s | The land falls to blue and violet. The inner rail heats up, lamps take over, arcs jump between the hubs. Sand creeps towards the ring and single grains hop. The disc covers the sun. |
| 8–8.6 s | A flash runs up the clamps and the ring opens from its rim inwards, until it swallows the dark sun. A wave of sand runs out. |
| 8.6–13 s | A black hole stands behind the ring. Its thin disc of gas turns, bent over and under the shadow. The side that comes nearer is brighter. The hole pulls at the sand: streams bend over the dunes and spiral into it, grains and small stones hang above the ground. |
| 13–18 s | The way closes, the stones fall and the light comes back. A weaker wave follows and dies out among the dunes at the gate. The sand settles, the rail cools and the camera returns. |

The ring opens with a bright flash at 8 seconds. Pause and move to 9 seconds to skip it. With reduced motion you see a still picture.

## Look closer

Press **Space** to pause and **backtick** to fly. Good places are the rover on its tracks, the walkways inside the ring, the pistons above the foundations and the tower at the left. Press **R** to return. There is no collision detection.

Two more cameras belong to the scene. In the [player](main.cpp), `--variant clutch` looks at the drive while it couples, best from 2.8 to 5.4 seconds. `--variant dune` flies low over the sand from 0 to 2.6 seconds.

## How it is made

- **The ring** is a kit of about 40 parts. [gate.py](heliopause/author/gate.py) models them in Blender and places them. Six sectors of the drive differ, so a quarter turn closes the loop.
- **The dunes** come from a [simulation of blowing sand](heliopause/author/dunes.py). [land.py](heliopause/author/land.py) shapes the crests that the camera sees and lets wind and rain work on the rest. The slip faces stand at the angle of dry sand, about 33 degrees.
- **The ripples** grew in a small simulation in [textures.py](heliopause/author/textures.py): grains hop with the wind and pile up, so the ripples fork, merge and fade as real ones do. [The shader of the ground](heliopause/shaders/sand.slang) bends them round rocks and wrecks and turns them into furrows while the ring pulls. It keeps single grains about as large as a pixel at every distance, so they stay sharp.
- **The rocks, the rover and the wreckage** come from [props.py](heliopause/author/props.py). The boulders start from free scans, the towers and the walls of the mesas are modelled.
- **The sky** is a [dome with its own shader](heliopause/shaders/sky.slang). It lights two painted pictures of clouds for the day and for the eclipse.
- **The black hole** is part of the same shader, drawn on a disc in the ring. A [formula for light near a black hole](https://arxiv.org/abs/astro-ph/0201117) gives the place where each bent ray meets the gas, so there is no loop over ray steps. The far sky uses a simple lens.
- **Flying sand** follows [paths chosen at the start](heliopause/flight.hpp). Streams are soft strips along the ground. Most grains are blended points. The few that shine and the stones are solid, because blended points fade in motion.
- **Dust, sand, sparks, arcs and cables** are still geometry. [Their shaders](heliopause/shaders) work out the place of each piece from the time alone, so you can scrub.

The scene draws with the ordinary Stage and Pipeline of the renderer, on Direct3D 12 and WebGPU. It adds six surface shaders and no pass of its own.

## Quality

| Setting | What you get |
| --- | --- |
| High | Volumetric dust with light shafts, four shadow cascades, a small light at every lamp and about 22,000 flying grains |
| Medium | Coarser dust, three cascades, a light at the larger lamps and two thirds of the pixels on each side, filled in over time. About 6,500 grains |
| Low | As Medium, with two cascades, simpler shapes far away, no volumetric dust, no lamp lights and about 4,000 grains. The streams, the haze over the land and the rays in the ring stay |

The player picks a setting by itself and reports it. [The sources](heliopause/sources.json) name every downloaded and generated file with its licence. The rest is original work under the [MIT license](../../LICENSE).
