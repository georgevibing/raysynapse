# Meridian

Find the solar chamber on a mountain terrace, light its lens and cross the pass. The two-minute route goes through the hall and back past two keepers. The architecture, banners, lights, cameras and distant peaks come from [one Blender script](level.py). The player and keepers use the starter robot. Every view goes through the public Pipeline.

| Windows · Direct3D 12 | Chromium · WebGPU |
|---|---|
| ![Windows player facing the observatory](windows.png) | ![Browser player facing the observatory](web.png) |

Both are High, 1280 × 720, after 90 frames. Wind is off. **Play on the web** · Site link pending. You can play locally now.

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

Close the first player before starting the next. In the browser open the loopback address the command prints. A WebGPU adapter is required. If the level is missing, rerun the generator from the repository root with the same destination. [Follow the changes in order](../../docs/meridian.md).

Walk with WASD. Drag to turn. Follow the inlaid rails and press Space when the prompt changes. Go around either side of the rings. C cycles five survey views and returns to follow. Backtick toggles free flight. Press 2 for wind, 4 for the local motion filter, 5 for HDR output on a capable display and 6 for automatic exposure. F5 selects Auto and F6–F8 select Low to High on Windows. The browser has a quality menu.

## Match the image to the code

| What you see | What to use in your game |
|---|---|
| Gate, columns, lights and five viewpoints | [Blender level](../../docs/levels.md), [camera](../../docs/cameras.md) |
| Rolling foothills beneath the faceted passes | [Heightfield terrain](../../docs/terrain.md). The far peaks are meshes. |
| Wheel shadows and the long terrace | [Sun cascades](../../docs/sun-shadows.md) |
| Three patrolling and turning robots | [Animation graph](../../docs/animation-graph.md) and [Stage](../../docs/stage.md) |
| Glass lens, velvet hangings, brushed brass | [Transmission, sheen and anisotropy](../../docs/meshes.md#glass-cloth-and-brushed-metal) |
| Hanger moving in the wind | [Vertex hook](../../docs/shaders.md) in [silk.slang](silk.slang), optional on plain fabric |
| Lamp light in the hall and the bright exit | [Lights](../../docs/many-lights.md), [exposure](../../docs/exposure.md) and [display](../../docs/hdr-display.md) |
| Glowing inlay, legible objective | [Bloom](../../docs/finish.md#bloom-pyramid) and [text](../../docs/text.md) |

## Compare the tiers

Indicative RTX 4090, one 7,200-frame circuit each, fixed 60 Hz simulation. Each cell gives median / p99 update through draw submission in ms after 60 frames. This includes CPU waits. Presentation, browser startup and GPU completion can add time. Storage is the Pipeline raster estimate in bytes. Shared reserves keep Medium and High equal at a given size. The High web player files total about 19.6 MB uncompressed.

| Tier and shadows | Draw size | Windows | Chromium | First update and draw, Windows / web (ms) | Raster bytes |
|---|---|---|---|---|---|
| High, four 1024² pages to 94 m | 1672 × 941 | 1.56 / 2.31 | 1.9 / 3.6 | 62.7 / 39 | 157303968 |
| High | 1920 × 1080 | 1.85 / 2.85 | 2.0 / 3.7 | 62.1 / 30 | 175312896 |
| Medium, three 512² pages to 48 m | 1672 × 941 | 1.50 / 2.26 | 1.9 / 3.1 | 65.6 / 33 | 157303968 |
| Medium | 1920 × 1080 | 1.79 / 2.80 | 2.0 / 3.5 | 80.0 / 31.6 | 175312896 |
| Low, one sun map, 1672 request | 1280 × 720 | 1.03 / 1.66 | 1.2 / 2.2 | 76.7 / 27.1 | 133840896 |
| Low, 1920 request | 1280 × 720 | 1.04 / 1.68 | 1.3 / 2.3 | 65.1 / 27.2 | 133840896 |

Medium and High meter the view and use the bloom pyramid. Low uses fixed exposure, opaque enamel and no bloom. Choosing a tier reuses the prepared Pipeline. A change in dimensions can allocate view storage. No integrated GPU result is implied.

From the renderer root after the build, set `PLAYWRIGHT_PATH` to your installed Playwright module if needed. Use new output paths for each run.

```sh
node examples/meridian/stations.mjs ../meridian out/views
node examples/meridian/replay.mjs ../meridian out/route-d3d windows
node examples/meridian/replay.mjs ../meridian out/route-web web
```

## Compare the lighting choices

From the repository root, run `node examples/meridian/create.mjs ../meridian mirror --reuse-level` to add [reflections](../../docs/reflections.md) to the glass scene. Run the same check in the game, select High and light the lens. Watch the floor below the keepers and look through the lens as you walk past it. Check `rendering.reflectionTechnique` in the captured state. Replace `mirror` with another choice to compare the same level. Restore `glass` when finished.

- `glass` is the pictured game and the default. The floor shows specular highlights. Direct lamps and environment light fill the interior. Contact can look light under a keeper.
- `mirror` adds floor reflections and keeps the lens, brushed brass, velvet and wind switch. The lens still transmits light from the core and can pick up bright reflections. Look for `planar` and `reflectionPlane: 0` on the obsidian floor. On the `screen` fallback, moving objects outside the view can disappear from the floor.
- `mist` adds [fog](../../docs/fog.md) and [occlusion](../../docs/ambient-occlusion.md). Look for soft beams while turning and late shade under the wheels.
- `return` adds [indirect light](../../docs/indirect-light.md) and occlusion to `mirror` with a small supplied surface set. The bright rectangle follows the lamp. Only supplied surfaces block the return. Press 2 to move the pennants.
- `off` tests a single map with the optional effects and wind disabled. Basic lighting, the host, animation and terrain remain.

The survey cameras use a single unjittered sample in `glass` and `off`. Thin ring edges step at this scale. The characters continue moving. Follow uses temporal sampling. There are no custom passes, particle simulation, water or vegetation. [Measurements and remaining gaps](../../docs/progress.md#walk-through-meridian).
