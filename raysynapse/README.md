# Use RaySynapse in your game

For a playable character use the [starter](../examples/starter/README.md). To bring your own game loop, [choose a rendering path](../docs/game-api.md).

## Choose modules

A native C++23 game can use [CMake directly](https://raysynapse.com/docs/overview/#integrate-with-cmake) without Node.js or Python. CPU frame preparation uses GLM. For hardware rendering, use a matching device SDK with staged shaders or provide Slang when building from source. The [game starter](https://raysynapse.com/docs/starter/), asset tools and WebGPU build have their own prerequisites.

For an [installed C++ SDK](../docs/distribution.md), use `find_package(RaySynapse CONFIG REQUIRED COMPONENTS render)` and link `RaySynapse::render`. The libraries in the table have the same names there. Use `RaySynapse_COMPONENTS` to see which modules were built. [First frame](../examples/first-frame/CMakeLists.txt) supports both modes. Keep the existing `raysynapse::` names when adding the engine as a subdirectory.

To produce an SDK, configure with `-DRAYSYNAPSE_INSTALL=ON -DBUILD_TESTING=OFF` and the desired module switches. Supply GLM via CMake, nlohmann/json 3.12 for JSON support and the stb_truetype header for text. Missing requested dependencies stop configuration. Build the default target before `cmake --install` so [stock shaders](device/README.md) are ready. Keep the entire prefix together and rebuild the package for each toolchain. Optional vendor upscaling headers stay local (`RAYSYNAPSE_ENABLE_STREAMLINE`, `RAYSYNAPSE_ENABLE_FSR_SIGNED`).

This directory builds independently with CMake 3.28 and a C++23 compiler. It reuses existing dependency targets or fetches pinned GLM and, for editing, nlohmann/json. Start with the layers your host needs. Optional renderer modules and the diagnostic studio default to off. A top-level CMake build enables tests through CTest. Pass `-DBUILD_TESTING=OFF -DRAYSYNAPSE_BUILD_SAMPLE=OFF` for a library-only build without generated studio fixtures.

The host supplies all content. Use [particle emitters](../docs/fx-runtime.md), [GPU particle operations](../docs/gpu-particles.md) and [grid transport](../docs/flow.md) with your own inputs. The example applications own their own meshes, shaders, effect design and sound files.

| Target | Enable | Role |
|---|---|---|
| [`RaySynapse::render`](render/README.md) | Always | Scene, camera, frame preparation, indexed passes and [heightfield terrain](../docs/terrain.md) with GLM only |
| [`RaySynapse::assets`](assets/README.md) | `RAYSYNAPSE_BUILD_ASSETS` | Read generated packs and static glTF converted offline |
| [`RaySynapse::assets-stream`](../docs/loading.md) | Assets, link explicitly | Load packs in the background where threads are available, and [the detail of models and images](../docs/virtual-geometry.md#read-the-detail-while-you-play) while you play. Cooperative decode can take a full frame |
| [`RaySynapse::device`](device/README.md) | `RAYSYNAPSE_BUILD_DEVICE` | Direct3D 12 on Windows, WebGPU in browsers or [native Vulkan](device/README.md#try-vulkan) with `RAYSYNAPSE_VULKAN` (legacy alias `RAYSYNAPSE_EXPERIMENTAL_VULKAN`), Slang shaders, lighting and presentation. |
| [`RaySynapse::text`](../docs/text.md) | `RAYSYNAPSE_BUILD_TEXT` | TrueType and OpenType text for the HUD. Unicode, fallback fonts and line wrapping |
| [`RaySynapse::shaping`](../docs/text.md#write-in-any-script) | `RAYSYNAPSE_BUILD_SHAPING` | Arabic, Hebrew, the scripts of India, Thai, Khmer and others for `RaySynapse::text`, with ligatures and accents |
| [`RaySynapse::input`](../docs/input.md) | `RAYSYNAPSE_BUILD_INPUT` | Actions from keyboard, mouse, gamepads and touch, with prompts and rumble, on Windows and in the browser |
| [`RaySynapse::save`](../docs/saving.md) | `RAYSYNAPSE_BUILD_SAVE` | Saved games and settings: your types in slots, with a list, autosaves and older versions, on Windows and in the browser |
| [`RaySynapse::navigation`](../docs/navigation.md) | `RAYSYNAPSE_BUILD_NAVIGATION` | Ground to walk on from the triangles of a level, the shortest way, doors, links and obstacles that change, and crowds that walk around each other. [Air and water](../docs/flying.md) for those who fly and swim |
| [`RaySynapse::physics`](../docs/physics.md) | `RAYSYNAPSE_BUILD_PHYSICS` | Bodies, joints, questions about the world, characters that [walk](../docs/walking.md) and [fall](../docs/ragdolls.md), [vehicles](../docs/vehicles.md), things that [break](../docs/breaking.md) and [float](../docs/floating.md), and [saves](../docs/physics-saves.md), with the same result on Windows and in the browser |
| [`RaySynapse::sound`](../docs/sound.md) | `RAYSYNAPSE_BUILD_SOUND` | Play, loop, fade, [place](../docs/sound-space.md) and [mix](../docs/sound-mix.md) [many](../docs/sound-voices.md) sound files with [echo and walls](../docs/sound-rooms.md) [music](../docs/music.md), [variation](../docs/sound-feel.md) and [tools](../docs/sound-tools.md) on Windows and in the browser |
| [`RaySynapse::animation`](animation/README.md) | `RAYSYNAPSE_BUILD_ANIMATION` | Clip playback, blending, morphs, skinning, optional pack reader with assets |
| [`RaySynapse::stage`](../docs/stage.md) | `RAYSYNAPSE_BUILD_ASSETS` and `RAYSYNAPSE_BUILD_ANIMATION` | Load, spawn, move, tint, animate and remove models during play, with handles and budgets |
| [`RaySynapse::materials`](materials/README.md) | `RAYSYNAPSE_BUILD_MATERIALS` | Inherited PBR definitions, texture binding, per-draw instances and glTF sidecars |
| [`RaySynapse::material-io`](materials/io.hpp) | Materials with `RAYSYNAPSE_MATERIAL_JSON` or editor | Scoped JSON libraries |
| [`RaySynapse::material-editor`](materials/editor.hpp) | Materials and editor | Development edit history, command adapter and browser panel |
| [`RaySynapse::upscale`](device/d3d12/upscale/README.md) | Windows device, optional `RAYSYNAPSE_ENABLE_STREAMLINE`, `RAYSYNAPSE_ENABLE_FSR_SIGNED` | D3D12 Super Resolution (DLSS and AMD signed upscaler) and Ray Reconstruction adapter with an SDK-free default |
| [`RaySynapse::editor`](#register-edits-in-code) | `RAYSYNAPSE_BUILD_EDITOR` | Development-only look bindings, history, validation and UI helpers |
| [`raysynapse-studio`](sample/main.cpp) | `RAYSYNAPSE_BUILD_SAMPLE` | Independent player with device, assets, animation and materials enabled automatically |

For a working hardware player follow [Build the studio](device/README.md#build-the-studio). For an application with its own passes, build on the [Direct3D 12](device/d3d12/README.md) or [WebGPU](device/webgpu/README.md) primitives. Tests and the sample generate disposable geometry. Leave `BUILD_TESTING` and `RAYSYNAPSE_BUILD_SAMPLE` off when packaging.

For render-thread texture edits, opt into [live material maps](device/README.md#replace-material-textures-between-frames) with `RAYSYNAPSE_MATERIAL_MAPS` and enable the desired renderer at construction. The default is off.

For cross-device compressed textures (`Format::uastc` / `Format::uastcsrgb`), opt into `RAYSYNAPSE_BASIS_TRANSCODER` (default `OFF`) so `RaySynapse::device` transcodes universal UASTC 4×4 packs at upload time to ASTC 4×4, BC7, ETC2 RGBA8 or RGBA8 based on the active GPU's capabilities. See [Compressed textures for every WebGPU device](assets/README.md#compressed-textures-for-every-webgpu-device).

Choose [Device](device/device.hpp) for a single forward pass or [Pipeline](device/pipeline.hpp) for dynamic shadows, single-bounce indirect light, optional inline DXR and temporal filtering. Stage the matching shaders. For a flexible mesh use the optional [analytic bend](device/README.md#bend-a-flexible-mesh) on the same vertices as rendering and ray tracing. The [lighting example](sample/lighting.hpp) connects a clip, a material library, a scene and a surface. The [material guide](materials/README.md) explains the optional development panel and JSON interchange.

## Try it without the game

From the renderer repository root, run these commands in a developer shell with CMake and Ninja on the path.

```sh
cmake -S raysynapse -B out/standalone-core -G Ninja -DBUILD_TESTING=ON
cmake --build out/standalone-core
ctest --test-dir out/standalone-core --output-on-failure
cmake -S raysynapse -B out/tools -G Ninja -DBUILD_TESTING=ON -DRAYSYNAPSE_BUILD_EDITOR=ON
cmake --build out/tools
ctest --test-dir out/tools --output-on-failure
```

Expect all CTest cases to pass. The second build also exercises the editor and world editor. Both run without a game pack, physics, window or GPU. The [studio fixture](editor/tests.cpp) edits two surfaces, reverses the order of every list, changes display labels and reloads by ID into a second host.

## Outdoor workloads

Use the [coordinate and residency guide](world/README.md) for a moving local frame, bounded scheduling and sparse edits. Optional [compute visibility](device/README.md) and [outdoor lighting](render/README.md#outdoor-lighting) work with application-owned passes.

## Game building blocks

Each guide below takes caller data. [Night Shift](../examples/game/README.md) combines the camera, actor, weather and display APIs. The separate probes exercise the optional GPU paths.

- [Gameplay helpers](../docs/gameplay.md) for pooled objects, picking, attachments and draw styles
- [Cameras](../docs/cameras.md) for orthographic views and projecting points to the screen with `RaySynapse::render`
- [Fog and flashlight](../docs/forward.md) and [render targets, HUD and vsync](../docs/display.md) with `RaySynapse::device`
- [Frame statistics](../docs/frame-stats.md) for CPU draw counters on the direct forward path
- [Level of detail](../docs/lod.md), [culling](../docs/culling.md), [weather](../docs/weather.md), [rain and snow](../docs/rain-and-snow.md) and [loading](../docs/loading.md)
- [Skinning](../docs/skinning.md) with caller-owned weights in `RaySynapse::render` and the device skinning pass
- [Skinned vertex ranges](../docs/skin-ranges.md) for smaller deformation uploads with `RaySynapse::animation`

## Use it in another CMake project

```cmake
# Define MY_DEV in the host. Leave it off for distribution.
option(MY_DEV "Enable local tools" OFF)
set(RAYSYNAPSE_BUILD_EDITOR ${MY_DEV})
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../raysynapse/raysynapse" renderer)
target_link_libraries(my_player PRIVATE RaySynapse::render)
if(MY_DEV)
    target_sources(my_player PRIVATE my_inspector.cpp)
    target_link_libraries(my_player PRIVATE RaySynapse::editor)
endif()
```

Keep the directory name `raysynapse` for includes such as `#include <raysynapse/render/scene.hpp>`. All targets share one material type. Give the developer build sole ownership of UI event handlers, storage, scripts and import/export entry points. Package the release explicitly.

## Supply a scene

Start with the [first frame example](render/README.md#first-frame). The [renderer](render/renderer.hpp) handles history, instance packing, culling and pass ordering. Use [encodeIndexed](render/encode.hpp) to record a pass. The [print studio fixture](render/frame-tests.cpp) exercises the complete path without a window or device.

- [Assemble static scenes](render/README.md#assemble-static-scenes) under a common parent with `appendStatic` before attaching rigs or binding a renderer. The returned ranges identify the new resources without changing existing IDs.
- Populate [Scene](render/scene.hpp) with validated, parent-first nodes and stable draw indices. Call `updateWorld()` after changing local transforms. Pass a reusable visibility vector to `updateVisibility()` to inherit hidden parents.
- Supply a [Perspective](render/camera.hpp) with unit forward direction, vertical FOV in radians, width over height, positive clip distances and a nonparallel up axis. The depth range is 0 to 1 in a right-handed view. Pass top-left normalized coordinates to `ray(u, v)` for a clipped, unjittered pick. The host chooses how to intersect meshes and which ones to allow.
- The [visibility helpers](render/visibility.hpp) transform local bounds and test them against a view or shadow frustum. For lower-level control, build a [DrawQueue](render/draw-queue.hpp) each frame with persistent output vectors, depth scratch sized for every draw ID and any active shadow targets. Submit visible scene draws, then call `finish()` to order opaque and transparent lists. Shadow casters outside the camera still reach their lights. The [forward device](device/README.md) provides the default shader layouts, lighting, texture residency and submission. A custom host can replace these per pass. [Render tests](render/tests.cpp) show the conventions.

## Register edits in code

The host owns the values. A [Document](editor/document.hpp) borrows them for a single scene and snapshots their initial values. For example, inside a development function with a real renderer, the following binds a continuous setting, a light with optional softness, and a material.

```cpp
#include <raysynapse/editor/document.hpp>

void example() {
    float bias = 0, width = 2;
    bool key = true, dirty = false;
    raysynapse::render::Material paper;
    raysynapse::editor::Document edits({
        .project = "print",
        .scene = "studio",
        .settings = {{{"bias", "Bias", -2, 2, .25f}, bias}},
        .lights = {{"key", "Key", key, &width}},
        .materials = {{"paper", paper}},
        .invalidate = [&] { dirty = true; },
        .migrate = {}
    });

    edits.begin();
    edits.setSetting(0, .5f);
    edits.setLight(0, false, 1.5f);
    edits.end();
    auto preset = edits.serialize();
    edits.undo();
    auto error = edits.load(preset);
    // An empty error means success. The host can redraw when dirty.
}
```

Use one UI thread. Keep each bound value at a stable address. Finish a drag on pointer up, cancellation or loss of focus. On scene unload dispose widgets and destroy the document before freeing the scene or reallocating its materials. Construct a new document after the next scene has loaded. Use an independent document and storage key per active scene. Keep `invalidate` cheap and nonthrowing. It can reset temporal history or request a frame.

`set`, `setSetting`, `setFactor` and `setLight` compare the clamped input with the live value. Repeating a value leaves the frame and undo history alone. A light change counts once even when both the switch and its bound softness change. Every real change during a drag still calls `invalidate` immediately. The outermost `end()` records the net change. Use `edit` for direct writes to the registered values. It explicitly invalidates even if the operation leaves the same values. For a camera cut or another independent redraw, call the host's reset or redraw function directly.

Choose permanent project and scene IDs of up to 80 lowercase ASCII characters, starting with a letter. Digits, hyphens, underscores and interior periods are allowed. Each group needs unique nonempty IDs. Labels can change. Omit `&width` for a toggle-only light. Omit unused groups. Keep each setting's default within its finite bounds and choose a positive step. A material uses the shared [linear colour and surface factors](render/material.hpp). Unregistered fields, texture handles, alpha and wireframe stay outside history.

## Connect a UI

- **Native** · Iterate `bindings().settings` and `bindings().lights`. Use [panel helpers](editor/panel.hpp) to page fixed-height lists and resolve a slider for a setting, selected material or light. Draw `slider.fraction()` and send `edits.set(slider, slider.at(pointerFraction))` on a drag. A missing binding hides its control. Use `setLight` for a switch and `restore` for a material. The host draws the panel and supplies selection, keyboard focus and file dialogs.
- **Browser** · Include [controls.js](editor/web/controls.js) in the development page. Call `RenderControls.mount(JSON.parse(edits.describe()), containers, callbacks)` through your host bridge. Supply DOM containers named `settings`, `lights`, `factors` and optionally `colour`. Provide `begin()`, `end()`, `setting(index, value)`, `light(index, on, softness)` and `factor(index, value)`. Route the last callback to the selected material. Call `refresh(JSON.parse(edits.serialize()))` and `refreshMaterial(i => edits.factor(selected, i))` after loading or changing selection. Dispose the returned controls on unmount. The host provides styling for the generated `.range` and `.source` rows.
- **Storage** · `render.look.v2` requires matching project, scene, settings and lights. Only changed materials are written. A load starts from the original material values, validates the entire file and then applies one undoable change. Limit files to 256 KiB. Use [the file reader](editor/file.hpp) or `load` on a bounded string. Include both scope IDs in slot paths or use `RenderControls.slotKey`. Handle a previous schema in the host's optional `migrate` callback. Preserve the old file until the user explicitly saves a new one.
