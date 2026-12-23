# Meridian

You are the caretaker robot of a mountain observatory. Cross the sunlit court, find the great lens in the hall and pull the lever that lights it. Two other robots keep the place: one sweeps the court, one polishes the brass. Every view goes through the public Pipeline.

| Windows · Direct3D 12 | Chromium · WebGPU |
|---|---|
| ![Windows player, a robot facing the domed observatory](windows.png) | ![Browser player, the same view](web.png) |

Both are High, 1280 × 720, after 90 frames. Wind is off. **Play on the web** · Site link pending. You can play locally now.

| Light the lens | Meet the keepers |
|---|---|
| ![The lit lens inside its brass rings throws beams through the dark hall](lens.jpg) | ![A teal robot with a broom sweeps the court](keeper.jpg) |
| **Raise the wind** | **Look out** |
| ![Red pennants with gold borders swing in the wind](wind.jpg) | ![Forest and snowy mountains beyond the terrace wall](mountains.jpg) |

## Build and play

Use the [starter prerequisites](../starter/README.md) and Blender 5.1. From the repository root in PowerShell, choose a **new folder outside this checkout**. The generator runs `dev new` once. Running it again on a marked Meridian project replaces the example's edited files. Keep your own changes in another project.

```powershell
$env:BLENDER = 'C:\Program Files\Blender Foundation\Blender 5.1\blender.exe'
node examples/meridian/create.mjs ../meridian
Set-Location ../meridian
./dev.cmd check --all --timeout 1200 --json
./dev.cmd
./dev.cmd --web
```

Close the first player before starting the next. In the browser open the loopback address the command prints. A WebGPU adapter is required. If a model is missing, rerun the generator from the repository root with the same destination. [Follow the changes in order](../../docs/meridian.md).

| Key | What it does |
|---|---|
| WASD, drag | Roll and turn |
| Space | Light or dim the lens within 6 m of it. On the brass ring in front of the console the robot pulls the lever itself. From further away it signals. |
| C | Five survey views, then back to the robot |
| Backtick | Free flight and back |
| 2 | Wind |
| 4, 5, 6 | Local motion filter, HDR output on a capable display, automatic exposure |
| F5, F6 to F8 | Auto, Low to High on Windows. The browser has a quality menu. |

## Match the image to the code

| What you see | What to use in your game |
|---|---|
| Columns, arch, domes, lanterns and five viewpoints | [level.py](level.py) with the shapes in [kit.py](kit.py), [Blender level](../../docs/levels.md), [camera](../../docs/cameras.md) |
| Near slopes with grass and rock | [Terrain layers](../../docs/terrain.md) in [scenery.hpp](scenery.hpp). Trees, shrubs and stones come from [land.py](land.py). |
| Mountains and clouds | Five pictures on a dome that follows the camera. The same sky lights the game. |
| Long shadows on the terrace | [Sun cascades](../../docs/sun-shadows.md) |
| A robot that leans, settles and reaches for a lever | [keeper.py](keeper.py) and [caretaker.hpp](caretaker.hpp) on [Stage](../../docs/stage.md) |
| Turning rings, lens and beams | [orrery.py](orrery.py) and [orrery.hpp](orrery.hpp) |
| Glass lens, velvet hangings, brushed brass | [Transmission, sheen and anisotropy](../../docs/surfaces.md#glass-cloth-and-brushed-metal) |
| Pennants moving in the wind | [Vertex hook](../../docs/shaders.md) in [silk.slang](silk.slang) |
| A dark hall that mirrors its own walls | [Local probes](../../docs/local-probes.md) in [hall.hpp](hall.hpp), [lights](../../docs/many-lights.md) and [exposure](../../docs/exposure.md) |
| Title and key prompt | [Text](../../docs/text.md) |

[sources.json](sources.json) lists where every picture in [textures](textures) comes from, with its licence. To make the mountains, sky, ground, brass and plants again from those addresses, run `python examples/meridian/author/pictures.py out/meridian-pictures` with Blender 5.1, NumPy and Pillow.

## Compare the tiers

The place is the same on every tier. High is sharpest: a see-through lens, all beams and lamps, and fine long shadows. Medium keeps all of that with shorter, coarser shadows. Low has one shadow map around the robot, half of the beams, fewer lamps, a lens you cannot see through, fixed exposure and no bloom.

The table shows the work of the processor on a PC with an RTX 4090. Each cell gives median / p99 for a 7,200-frame walk through court and hall, from the update to the submitted frame. The last column estimates the memory for the images of the renderer.

| Tier and shadows | Draw size | Windows (ms) | Chromium (ms) | Images |
|---|---|---|---|---|
| High, four 1024² pages to 94 m | 1672 × 941 | 2.40 / 4.19 | 2.4 / 4.2 | 205 MB |
| High | 1920 × 1080 | 2.35 / 4.04 | 2.4 / 4.4 | 263 MB |
| Medium, three 512² pages to 48 m | 1672 × 941 | 2.27 / 3.76 | 2.4 / 4.2 | 91 MB |
| Medium | 1920 × 1080 | 2.26 / 3.92 | 2.4 / 4.3 | 117 MB |
| Low, one sun map, 1672 request | 1280 × 720 | 2.25 / 4.21 | 2.4 / 4.3 | 39 MB |
| Low, 1920 request | 1280 × 720 | 2.20 / 3.96 | 2.4 / 4.4 | 39 MB |

The graphics card itself needs, at 3840 × 2160 on the court and in the hall with the lens lit: Medium 3.4 and 5.4 ms, High 3.5 and 5.4 ms. At that size High and Medium smooth edges the same way, so they cost nearly the same. Low needs 2.0 ms on the court.

The first frame takes about 0.1 s. The browser archive holds 15 MB. The main view draws under 500,000 triangles. No integrated GPU was measured.

From the renderer root after the build, set `PLAYWRIGHT_PATH` to your installed Playwright module if needed. Use new output paths for each run.

```sh
node examples/meridian/stations.mjs ../meridian out/views
node examples/meridian/replay.mjs ../meridian out/route-d3d windows
node examples/meridian/replay.mjs ../meridian out/route-web web
```

## Compare the lighting choices

From the repository root, run `node examples/meridian/create.mjs ../meridian mirror --reuse-level` to add [reflections](../../docs/reflections.md) to the glass scene. Run the same check in the game, select High and light the lens. Watch the floor below the keepers and look through the lens as you walk past it. Check `rendering.reflectionTechnique` in the captured state. Replace `mirror` with another choice to compare the same level. Restore `glass` when finished.

- `glass` is the pictured game and the default. The hall floor and the brass mirror a baked picture of the room, so a robot has no reflection in the floor.
- `mirror` adds floor reflections and keeps the lens, brushed brass, velvet and wind switch. Look for `planar` and `reflectionPlane: 0` on the hall floor. On the `screen` fallback, moving objects outside the view can disappear from the floor.
- `mist` adds [fog](../../docs/fog.md) and [occlusion](../../docs/ambient-occlusion.md). Look for soft beams while turning and late shade under the wheels.
- `return` adds [indirect light](../../docs/indirect-light.md) and occlusion to `mirror` with a small supplied surface set. The bright rectangle follows the lamp. Only supplied surfaces block the return.
- `off` tests a single map with the optional effects and wind disabled. Basic lighting, the host, animation and terrain remain.

Medium and High build each edge up over several frames, for the robot's view and for the survey cameras. Low and `off` draw plain pixels, so thin edges step there. The beams of the lens are flat cards that turn to the camera. There are no custom passes or particle simulation, and the plants do not move. [Measurements and remaining gaps](../../docs/progress.md#walk-through-meridian).
