# Draw a planet

[Open Pocket Cosmos](https://georgevibing.github.io/raysynapse/viewer/?orrery) in desktop Chromium. Drag the brass ring almost edge-on, then press **Space**. Watch the highlight slide over the blue enamel. Press **R** to reset. Backtick toggles free flight. Return to the rangefinder with the example button or open the viewer without a query string.

## Build the first two shapes

Start with the [planet function](../examples/first-frame/planet.cpp) from the [README](../README.md). Link `engine::render` using [CMake](build.md#integrate-with-cmake). No asset compiler is needed. With a C++23 toolchain, Node 24, Ninja, GNU Make and CMake 3.28 or later, run the CPU check from the source root.

```sh
make example
```

The check prepares a triangle, the two-shape planet and the [finished orrery](../examples/model-viewer/orrery.hpp). It also builds a path and hand-authored triangle. Expect `Opaque draws: 1` for the first frame and `Pocket Cosmos: 328 placements, 28 indexed calls` for the full assembly. These are command counts in a fixed CPU view. Device passes, shadows and culling can change the totals.

1. Choose a [primitive](primitives.md). The sphere is centred at the origin. A torus starts in the XY plane. The example rotates it about X, then tilts the system about Z. GLM matrices apply the rightmost transform first.
2. Choose a [material](meshes.md). The jade is a smooth dielectric. The brass has a warm base colour and a strong metallic response. Colours are linear. Set `roughness` to `.85f` on the jade to broaden its highlight. Set `.unlit = true` for base colour plus emission independent of the lights. Exposure and the display transform still apply. The flag is for in-memory C++ materials and defaults to false. Pack layouts are unchanged.
3. Place both with `mesh`. The builder computes local bounds and rebases indices. `finish()` hands you the scene. The full example adds colour bands by editing vertices **before** registering the sphere. The same 3D position receives the same colour on both sides of the UV seam.
4. To change the viewer, edit [orrery.hpp](../examples/model-viewer/orrery.hpp) and rebuild. For the two-shape exercise alone, replace everything from the decoration comment to the end of the function with `return b.finish();`. Restore the decoration before running the full example check. In your own app, keep the finished scene alive and [submit it to a device](../engine/device/README.md).

## See the pixels

For Windows, use an x64 Visual Studio developer shell with Slang on PATH. The second command opens the player. Close its window before taking the still.

```sh
make viewer
out/viewer/player/model-viewer.exe --orrery
out/viewer/player/model-viewer.exe --orrery --studio --quality high --capture out/cosmos.png
```

With the [web toolchain](../website/README.md#develop-locally), run the following and open [localhost](http://127.0.0.1:8080/?orrery). Use **Ctrl+C** to stop the server. With the [web ZIP](releases.md), extract it and run `node serve.mjs . 8080` instead.

```sh
make viewer-web
make serve
```

The viewer owns the lights, framing, shadows and camera controls. Windows uses Direct3D 12. Desktop Chromium needs WebGPU. If the device is unavailable, the CPU example and [the captured image](../examples/model-viewer/cosmos.png) still work. If the browser loads the old camera, check the query string and serve the freshly built directory. Rebuild shaders and C++ together.

## Make one mark, stamp it 144 times

```cpp
auto tick = b.geometry(box(.048f, .012f, .021f));
for (int i = 0; i < 144; ++i) {
    auto angle = glm::radians(2.5f * i);
    auto turn = glm::rotate(glm::mat4(1), angle, glm::vec3(0, 0, 1));
    b.mesh(tick, gold, glm::translate(turn, glm::vec3(1.4f, 0, 0)));
}
```

Put this before `finish()` in the small example. Set `scene.instanceRuns = true` on the result before constructing the renderer and device. One index range can then cover all visible consecutive marks. A hidden mark splits the run. The GPU still shades each visible copy. With no repeated geometry, keeping the default opaque depth sort can be faster. The example sets `preserveOpaqueOrder` in both modes to keep depth ties identical. Compare `--orrery --single-draws` on Windows or [the single-draw view](https://georgevibing.github.io/raysynapse/viewer/?orrery&single) on the web. See [instance ordering](../engine/render/README.md#draw-meshes).

## Coming from Three.js

This comparison covers drawing in the C++ core and stock players. These are workflow equivalents, with different types and limits. RaySynapse does not implement the Three.js JavaScript API.

| Three.js entry point | RaySynapse | Differences to plan for |
|---|---|---|
| [BoxGeometry](https://threejs.org/docs/pages/BoxGeometry.html), sphere, cone, cylinder, plane, ring, circle, torus, capsule and polyhedra | [Indexed factories](primitives.md) | Dimensions, axes, angular ranges and tessellation limits are explicit. |
| [ShapeGeometry](https://threejs.org/docs/pages/ShapeGeometry.html), extrusion, lathe, tube and knot | [Paths](paths.md), polygon holes, sweeps and sampled parametric surfaces | Sample curves into points. No built-in bevels or 3D font extrusion. Use [HUD text](text.md) for screen labels and font layout. |
| [BufferGeometry](https://threejs.org/docs/pages/BufferGeometry.html), groups and material arrays | [Geometry, triangles, recomputeFrames and mesh sections](meshes.md) | One fixed position, normal, UV, tangent and colour layout. Arbitrary attributes and live partial buffer edits require a custom path. |
| [Mesh](https://threejs.org/docs/pages/Mesh.html), Group and Raycaster | Parent-first nodes, visible subtrees, `updateWorld`, camera rays and `raycast` | CPU picking returns the nearest geometric triangle. Alpha masks and GPU-only displacement need separate hit tests. |
| [InstancedMesh](https://threejs.org/docs/pages/InstancedMesh.html) | Shared buffers and opt-in indexed instance runs on both APIs | Visibility is per draw. Only neighbouring IDs with identical material and index range merge. No global repacking or automatic multi-draw. |
| [Line](https://threejs.org/docs/pages/Line.html), LineLoop, LineSegments, Points, EdgesGeometry and WireframeGeometry | [Lines, markers and outlines](paths.md), material wireframe, [billboards](fx.md) | Thick strokes and markers use world-space triangle geometry. No dashed or constant-pixel-width line material. |
| [MeshStandardMaterial](https://threejs.org/docs/pages/MeshStandardMaterial.html), MeshBasicMaterial and [MeshPhysicalMaterial](https://threejs.org/docs/pages/MeshPhysicalMaterial.html) | Base tint, vertex colour, emission, metal, roughness, normal and packed ORM maps, coat, cutout, blending, two-sided surfaces and unlit output. [Transmission, volume, IOR, sheen, specular and anisotropy](meshes.md#glass-cloth-and-brushed-metal) as factors with `Quality::lobes` in a photometric Pipeline | No iridescence, dispersion, every map slot or the node-material graph. Lobe maps draw on the material's UV set. Glass refracts the opaque scene with one screen offset. |
| glTF, SkinnedMesh, morph targets and clips | [Import](engineering/import-report.md), [animation](playback.md) and [the viewer](../examples/model-viewer/README.md) | Compile animated assets as rigs. Browser GLB drop has separate static import limits. |
| Cameras, lighting and custom passes | [Perspective and scene policy](../engine/render/README.md), [hardware device](../engine/device/README.md), [custom WebGPU examples](../examples/worlds/README.md) | Custom pipelines belong to the host. A [parallel (orthographic) camera](cameras.md) is built in. There is no drop-in WebGL or Three.js add-on runtime. |

## Why batch consecutive IDs

[GPU Gems 2](https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-3-inside-geometry-instancing) describes the space and submission costs of static duplication and hardware instancing. [Godot MultiMesh](https://docs.godotengine.org/en/stable/tutorials/performance/using_multimesh.html) trades individual culling for large groups. Here each surviving ID already indexes current and previous transforms. A linear scan can merge consecutive IDs without another upload, a remap buffer or a sort. The cost is more calls when culling fragments a range. For scenes with heavy overdraw, compare front-to-back traversal and depth prepasses as discussed by [Wimmer and Bittner](https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-6-hardware-occlusion-queries-made-useful). [D3D12](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-drawindexedinstanced) starts the local instance ordinal at zero and the shader adds the draw root. [WebGPU](https://www.w3.org/TR/webgpu/#dom-gpurendercommandsmixin-drawindexed) receives the first draw ID as `firstInstance`. Compare the [tests](../engine/render/instancing-tests.cpp) for hidden draws, reordered IDs, changed materials, differing ranges and disabled batching.

## Cost

Group adjacent draws with the same state to reduce CPU work.

## Limits

Maintain draw order for overlapping shapes.

[Compiled example](../examples/orbit/main.cpp) · [How this was measured](progress.md)
