# Model Viewer

Standalone Direct3D 12 and WebGPU model viewer on stock RaySynapse (`engine::device`, `engine::assets`) with no engine edits. It opens on an original MIT procedural rangefinder camera (`example.pack`) facing `+Z` (`+Y` up, yaw `+0.3` rad, pitch `+0.17` rad) and auto-frames imported models from world-space bounds.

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
out/viewer/player/model-viewer.exe [optional.pack] [--capture path.png] [--quality low|standard|high] [--benchmark] [--no-shadows]
```

- Positional `.pack` defaults to `example.pack` beside the executable. For offline compilation, install the pinned authoring tools with `pnpm install --frozen-lockfile`. Compile a `.glb` with `node engine/assets/compile.mjs model.glb out/model.pack` ([Scene compilation](../../engine/assets/README.md#compile-a-static-gltf-scene)).
- `--capture path.png` saves one offscreen frame and exits. Paired with `--benchmark`, it prints draw submission timing, not true GPU time.
- `--no-shadows` is a native-only control that disables shadows.

## Browser WebGPU

With Emscripten active, Node 24, and `slangc` on `PATH`:

```sh
make viewer-web
make serve
```

Or run `emcmake cmake -S examples/model-viewer -B out/viewer-web -G Ninja -DCMAKE_BUILD_TYPE=Release`, `cmake --build out/viewer-web`, and `node examples/model-viewer/serve.mjs out/viewer-web/player 8080`. Open the printed loopback URL in desktop Chromium with hardware WebGPU. `out/viewer-web/player` is a static directory (`index.html`, `viewer.js`, `viewer.wasm`, `viewer.data`, `viewer-ui.mjs`, `camera.mjs`, `pack-glb.mjs`, `styles.css`).

## Controls

| Action | Browser | Windows D3D12 |
|---|---|---|
| Orbit | Drag, 1-finger drag, or focused arrow keys | Left-drag |
| Zoom | Wheel, pinch, or focused `+`/`−` | Wheel |
| Key light | **Space** sweeps; slider/buttons stop sweep | **Space** sweeps; right-drag rotates |
| Free flight | `` ` `` toggles; mouse look, click pointer lock (**Esc** releases), **WASD**, **Q/E**, **Shift** fast, **C** slow, wheel speed | `` ` `` toggles; mouse look (**Tab** releases cursor), **WASD**, **E/Q**, **Shift** fast, **C/Ctrl** slow, wheel speed |
| Reset / UI | **R** resets; **?** shortcuts; **Esc** closes shortcuts or panel (`<960 px`) | **R** resets; **Esc** quits |

On viewports narrower than `1350 px`, the **Controls** panel starts collapsed; open it from the dock. `prefers-reduced-motion: reduce` stops an active light sweep.

## Local GLB import and limits

Drop or pick a single self-contained `.glb` up to **32 MiB** (`web/pack-glb.mjs`). Packing stays local with no server upload. The viewer keeps the previous scene on a file validation error. Reload the page after device loss.

- **Supported:** static triangles, `KHR_materials_emissive_strength`, `KHR_texture_transform`, `KHR_mesh_quantization`, PNG/JPEG images (up to `4096×4096`).
- **Unsupported / fallbacks:** external `.gltf` and external URIs are rejected; `KHR_draco_mesh_compression` and `EXT_meshopt_compression` are rejected; `SCENE001` keeps **one UV set per primitive** (bake the surface maps onto one UV set with the same transform before export); the viewer warns on `emissiveTexture` and uses the RGB `emissiveFactor`; other optional `KHR_*` extensions warn and fall back to standard PBR; animations, skins, and morphs import rest/bind pose.
- **Browser requirements:** secure context (`https://`, `localhost`, or `127.0.0.1`, not `file://`) and hardware WebGPU. Software fallback adapters are rejected; uncaptured errors or device loss show a reload curtain.

## Quality profiles and CMake

Uses the stock raster `Pipeline` with single-frame rendering (no temporal history feedback or experimental photometric lighting), safe resize, and no per-frame device recreation.

| Profile | Flag / index | Max render edge | Shadow map |
|---|---|---:|---:|
| Low | `low` / `0` | 960 px | 512 px |
| Standard | `standard` / `1` | 1440 px | 1024 px |
| High | `high` / `2` | 2048 px | 2048 px |

CMake runs `node examples/model-viewer/model.mjs output.pack` from any cwd using `engine/assets/pack.mjs`. For out-of-tree builds pass `-DRAYSYNAPSE_ROOT=/path/to/raysynapse`. See [Engine targets](../../engine/README.md), [Device contract](../../engine/device/README.md), and [MIT License](../../LICENSE).
