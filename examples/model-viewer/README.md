# Model Viewer

Standalone Direct3D 12 and WebGPU model viewer on stock RaySynapse (`RaySynapse::device`, `RaySynapse::assets`) with optional Studio finishing and [Night Line](../night-line/README.md) stage playback. It opens on an original MIT procedural rangefinder camera (`example.pack`) facing `+Z` (`+Y` up, yaw `+0.3` rad, pitch `+0.17` rad) and auto-frames imported models from world-space bounds.

Build [Pocket Cosmos](../../docs/drawing.md) from C++ shapes with `--orrery` on Windows or append `?orrery` to the [web viewer](https://raysynapse.com/viewer/?orrery). Use `--orrery --single-draws` or `?orrery&single` to compare individual draws. Open the viewer without arguments to restore the rangefinder. A pack, stage or rig replaces the built-in scene and cannot be combined with this option.

## Windows D3D12

From the repository root in a Visual Studio x64 developer shell with CMake 3.28+, Ninja, Node 24, and `slangc` on `PATH`:

```sh
make viewer
out/viewer/player/model-viewer.exe
```

Or build directly with CMake:

```sh
cmake -S examples/model-viewer -B out/viewer -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/viewer
```

CLI options:

```sh
out/viewer/player/model-viewer.exe [model.pack|model.rig] [--capture path.png] [--quality low|standard|high|cinematic] [--benchmark] [--no-shadows] [--studio] [--tone neutral|filmic] [--debug 0..7] [--bloom 0..1] [--exposure EV] [--temperature T] [--contrast C] [--saturation S] [--stage scene.stage] [--rig actor.rig] [--shot-frame N] [--clip-time seconds] [--view yaw pitch zoom light]
```

- Positional `.pack` defaults to `example.pack` beside the executable. For offline compilation, install the pinned authoring tools with `pnpm install --frozen-lockfile`. Compile a `.glb` with `node raysynapse/assets/compile.mjs model.glb out/model.pack` ([Scene compilation](../../raysynapse/assets/README.md#compile-a-static-gltf-scene)).
- `--capture path.png` saves one offscreen frame and exits. Paired with `--benchmark`, it prints draw submission timing, not true GPU time.
- `--no-shadows` is a native-only control that disables shadows.

## Browser WebGPU

With Emscripten active, Node 24, and `slangc` on `PATH`:

```sh
make viewer-web
make serve
```

Or run `emcmake cmake -S examples/model-viewer -B out/viewer-web -G Ninja -DCMAKE_BUILD_TYPE=Release`, `cmake --build out/viewer-web`, and `node examples/model-viewer/serve.mjs out/viewer-web/player 8080`. Open the printed loopback URL in desktop Chromium with hardware WebGPU. Deploy the whole static `out/viewer-web/player` directory, including `quality.mjs`, `studio.mjs` and `import-report.mjs`. For `?stage` include `demo.pack` and `demo.stage`. For `?rig` include `demo.rig`.

## Printed materials

In [Night Line](../night-line/README.md#play-the-ten-second-take), add `--varnish` or `&varnish` to the staged player to inspect the luggage plate under light. The stage must include `fx`. The 512 × 256 ORM chain adds 699,052 bytes. Leave the switch off for the original enamel finish.

## Animation

Pass a compiled `.rig` alone or add `--rig actor.rig` to a staged pack. Try the [animated counter](../night-line/README.md#flip-the-counter-sign) for **M** to blend and **N** to cut. Use `?stage&rig` in the browser for the mixed scene. The browser uses a locally installed `demo.rig` with `?rig`. See [play a skeletal animation](../../docs/playback.md) for the two-second test, shortcuts and limitations. Dropped GLBs still use the static importer.

After recompiling, press **Shift+U** to [reload the same named action](../../docs/playback.md#reload-a-running-scene) at the same percentage through its motion, even if the clip order changed. The window title or browser inspector shows the selected action. During a blend, the viewer matches both actions by their unique names and continues the fade. If you pressed **M** twice in quick succession, let the interrupted blend finish before retrying. Press **U** to start the first clip instead.

To mark a moving surface, try the [stamped ticket](../night-line/README.md#bend-the-ticket). A stage can add one `rig-stamp` to a `rig-surface` draw with independent vertices. The box clips a solid strip of ink in the local rest pose. Its vertices follow the same triangles through each pose. The last line below specifies the centre, outward normal, three half extents, roll in radians, surface lift, linear RGB and roughness. Use metres and the same Y-up axes as the rig. The initial up direction is −Z, with a fallback for parallel faces.

```text
rig-surface 22
rig-stamp 0.057 0.01242 0.004  0 1 0  0.029 0.00185 0.0003  0.59 0.00009  0.46 0.018 0.012 0.36
```

Keep the box shallow enough to miss nearby faces. Lift must fit inside the box depth. If the projection misses, check the selected draw, local coordinates and face direction. Remove `rig-stamp` to restore the original surface. This adds a separate solid draw and leaves the receiver material unchanged.

During an active take on an animated rig, **Shift+U** [keeps the camera and frame](../../docs/playback.md#keep-the-camera-take-through-an-edit), including a hold in flight. Keep the same `cut` and `move` keys. A rejected reload leaves the current scene available. To accept an edited camera track, use **U** to restart in orbit and **T** to play it. Both shortcuts retain quality and colour settings. See [match a graded capture](../../docs/controls.md#match-a-graded-capture) for the Windows flags.

## Controls

Choose **Cinematic** to use the **Upscaling mode** and **Upscaling technique** menus, in the Windows menu bar or browser Quality Profile panel. Low, Standard and High keep their existing picture and explain that Cinematic is needed. The menus show what draws and its sizes; an unavailable choice gives a plain reason.

Try Quality, Native anti-aliasing and Off while moving in backtick free flight, first with the built-in camera model and then an animated rig. Turning Off restores the saved profile; changing quality or loading another model keeps the request. The first use prepares programs and can take time. The viewer keeps drawing while a change is pending, then stops with a retry message if it cannot finish. See [upscaling](../../docs/upscaling.md) for supported effects, cost and recovery.

Press **Y** to toggle Studio. While it is active, press **F** to [compare tone curves](../../docs/controls.md#compare-just-the-tone-curve) without changing exposure, sampling or bloom. **B** toggles bloom. **I** cycles luminance, motion, depth, history, HDR headroom, [shaded normals](../../docs/controls.md#check-a-shading-normal), Albedo mip estimate and off. **Shift+I** cycles backwards. **7** selects the estimate directly and **0** clears inspection.

For a raster view of albedo detail, press **7** or start the native viewer with `--debug 7`. Zoom away from a textured surface. Cyan indicates mip 0, green 2, yellow 4, red 6 and magenta 8 or higher. Grey indicates no mip chain. The estimate describes the texture footprint. Hardware filtering can combine several levels.

Editing a finish activates Studio. On Windows try `--studio --bloom 0.12 --debug 0` or `--view 0.3 0.17 1 0.68` for yaw, pitch, zoom and key azimuth. Angles are in radians. See [controls](../../docs/controls.md) and [lens settings](../../docs/optics.md). These changes require a source build.


| Action | Browser | Windows D3D12 |
|---|---|---|
| [Camera take](../night-line/README.md#play-the-ten-second-take) | **T** play or return, **P** pause, **J/L** step, **K** replay. Open `?stage&shot=97` to pause on a cut. | Same keys. Use `--stage scene.stage --shot-frame 97` without `--view`, `--clip-time` or `--benchmark`. |
| Orbit | Drag, 1-finger drag, or focused arrow keys | Left-drag |
| Zoom | Wheel, pinch, or focused `+`/`−` | Wheel |
| Key light | **Space** sweeps; slider/buttons stop sweep | **Space** sweeps; right-drag rotates |
| Free flight | `` ` `` toggles; mouse look, click pointer lock (**Esc** releases), **WASD**, **Q/E**, **Shift** fast, **C** slow, wheel speed | `` ` `` toggles; mouse look (**Tab** releases cursor), **WASD**, **E/Q**, **Shift** fast, **C/Ctrl** slow, wheel speed |
| [Preset](../../docs/engineering/quality-plan.md) | **1–4** switch quality, **5** shows Reference status | Same |
| Reset / UI | **R** resets; **?** shortcuts; **Esc** closes shortcuts or panel (`<960 px`) | **R** resets; **Esc** quits |

On viewports narrower than `1350 px`, the **Controls** panel starts collapsed; open it from the dock. `prefers-reduced-motion: reduce` stops an active light sweep.

## Check a model for a game

Games import a `.glb` with [raysynapse/animation/model.mjs](../../raysynapse/animation/model.mjs). Run the same import here to see the model as a game will show it, with its clips, glow and texture mapping.

```sh
pnpm install --frozen-lockfile
node raysynapse/animation/model.mjs hero.glb out/hero
out/viewer/player/model-viewer.exe out/hero.rig
```

The command prints what it kept, what it left out and what to fix, and writes `out/hero.rig` for a model with animation or `out/hero.pack` for a still one. Press **N** and **M** to step through the clips. The [starter guide](../starter/README.md#what-an-export-can-contain) lists what an export can contain.

A file dropped on the browser viewer is packed in the page as a still, which is quicker and leaves out animation, compression and glow textures. Its import report starts with **In a game** and the lines the importer above would print, so both places give the same answer about the file.

## Local GLB import and limits

In the web viewer, [use an exported perspective camera](../../docs/engineering/import-report.md#check-a-blender-camera) under **Controls → Camera**. The default opens in orbit. Camera metadata stays separate from the packed mesh.

Drop or pick a single self-contained `.glb` up to **32 MiB** (`web/pack-glb.mjs`). Packing stays local with no server upload. Expand the [import report](../../docs/engineering/import-report.md) below the asset name to see limitations or save the JSON. The viewer keeps the previous scene on a file validation error. Reload the page after device loss.

[Convert a glowing pixel sign](../../docs/engineering/import-report.md#keep-the-lettering-on-a-glowing-sign) when the report warns about lost emission maps. The static viewer warns when it discards extra UV sets and identifies the set it keeps. [Check a mirrored normal map](../../docs/engineering/import-report.md#check-a-normal-map) under a moving light and correct clamped material factors before shipping. [Build the Meridian plate](../../docs/engineering/import-report.md#try-the-meridian-plate) with Blender to compare supplied and generated tangents on the same surface.

- **Supported:** static triangles, `KHR_materials_emissive_strength`, `KHR_texture_transform`, `KHR_mesh_quantization`, `KHR_texture_basisu` (KTX2 ETC1S and UASTC), PNG/JPEG images (up to `4096×4096`).
- **Unsupported / differences from the game importer ([Import support matrix](../../docs/import-support.md)):** external `.gltf` and external URIs are rejected; in-page drop (`web/pack-glb.mjs`) rejects `KHR_draco_mesh_compression`, `EXT_meshopt_compression` and `EXT_texture_webp` by name (the game importer `raysynapse/animation/model.mjs` decodes all three); `SCENE002` keeps **one UV set per primitive** (bake the surface maps onto one UV set with the same transform before export); in-page drop warns on `emissiveTexture` and draws only the uniform `emissiveFactor` (the game importer packs the glow texture pattern into ORM alpha); other optional `KHR_*` extensions warn and fall back to standard PBR; animations, skins, and morphs preview in rest/bind pose (the game importer compiles animated `.rig` packs). The **In a game** section at the top of the viewer's import report always matches the game importer on every fixture.
- **Browser requirements:** secure context (`https://`, `localhost`, or `127.0.0.1`, not `file://`) and hardware WebGPU. Software fallback adapters are rejected; uncaptured errors or device loss show a reload curtain.

## Quality profiles and CMake

The default viewer uses a single-frame raster `Pipeline`. Studio adds temporal feedback and the [display finish](../../docs/finish.md). A [stage](../night-line/README.md) selects the experimental photometric path with 4x MSAA. The [live presets](../../docs/engineering/quality-plan.md) cap dimensions independently. Cinematic adds four photometric samples to ordinary models. It matches High on stages. Offline Reference is unavailable. In the browser, a [recovered resize](../../docs/engineering/quality-plan.md#when-a-window-resize-fails) keeps playing at the last working size. Resize again to retry. Pausing a camera take with **P** starts a fresh temporal sequence for a repeatable still.

| Profile | Flag / index | Max render edge | Shadow map |
|---|---|---:|---:|
| Performance | `low` / `0` | 960 px | 512 px |
| Balanced | `standard` / `1` | 1440 px | 1024 px |
| High | `high` / `2` | 2048 px | 2048 px |
| Cinematic | `cinematic` / `3` | 2048 px | 2048 px |

Cinematic draws [glass, cloth and brushed metal](../../docs/surfaces.md#glass-cloth-and-brushed-metal) with `Quality::lobes` when the model uses `KHR_materials_transmission`, `_volume`, `_ior`, `_sheen`, `_specular` or `_anisotropy` and the lobe programs are staged. The other profiles draw the stock surface. Set `MODEL_VIEWER_VALIDATION=1` to run the Windows viewer with the D3D12 debug layer.

CMake runs `node examples/model-viewer/model.mjs output.pack` from any cwd using `raysynapse/assets/pack.mjs`. For out-of-tree builds pass `-DRAYSYNAPSE_ROOT=/path/to/raysynapse`. See [Engine targets](../../raysynapse/README.md), [Device contract](../../raysynapse/device/README.md), and [MIT License](../../LICENSE).
