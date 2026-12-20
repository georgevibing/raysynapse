# A panel label and drifting sparks

**Particles need your emitter.** An unbounded burst can hide the scene and miss the frame deadline. No `raster.hpp` tier, Quality or Effects field or extra shader creates geometry. Start with `engine::render::fx::EmitterSpec sparks; sparks.emitRate = 24;` in your scene code for 24 particles per second. Use the same setup and bounded update below in either loop. Omit the emitter to turn it off.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

Use [fx.hpp](../engine/render/fx.hpp) with `engine::render` to clip a mesh decal to a surface and generate billboards on the CPU. Both return indexed geometry with normals, tangent frames, UVs, linear RGBA tints and bounds. The caller supplies materials and chooses how to submit the draws. No GPU simulation or shader changes are required.

## Try a single frame

Use a panel centred at the origin facing +Z, an identity root node for effects and two materials with `blend = true`. Put the printed label and a soft spark on separate textures with straight alpha. Material emission controls the brightness of a spark. Build the geometry before constructing the renderer or adding a deformation range.

```cpp
#include <engine/render/fx.hpp>

namespace render = engine::render;
namespace fx = render::fx;

void attach(render::Scene& scene, const render::Perspective& camera, float seconds,
            std::uint32_t panelDraw, std::uint32_t root,
            std::uint32_t labelMaterial, std::uint32_t sparkMaterial) {
    scene.updateWorld();
    fx::DecalSpec label;
    label.box = fx::DecalBox::fromNormal({0, .1f, 0}, {0, 0, 1}, {.4f, .2f, .05f});
    label.material = labelMaterial;
    label.node = root;
    label.uvMin.y = 1; // Image origin at the top left
    label.uvMax.y = 0;
    (void)fx::appendToScene(scene, fx::projectDecal(scene, panelDraw, label));

    fx::EmitterSpec sparks;
    sparks.origin = {0, -.3f, .15f};
    sparks.spawnExtent = {.35f, .05f, .05f};
    sparks.velocityMin = {-.25f, .35f, -.05f};
    sparks.velocityMax = {.25f, .9f, .15f};
    sparks.gravity = {0, -.4f, 0};
    sparks.wind = {.35f, .05f, 0};
    sparks.emitRate = 24;
    sparks.startColor = {1, .75f, .25f, 1};
    sparks.endColor = {1, .2f, .05f, 0};
    sparks.seed = 2026;
    sparks.material = sparkMaterial;
    sparks.node = root;
    const auto view = fx::ParticleView::fromCamera(camera);
    (void)fx::appendToScene(scene, fx::buildParticles(sparks, seconds, view));
}
```

Look for an 80 × 40 cm label raised 2 mm above the panel. The sparks rise and drift right. Change the time, then return to the same timestamp and camera to reproduce the same quads. Remove both attachments and rebuild the scene to disable the effect.

## Paint roughness under a mask

Use [`applyRoughnessMask`](../engine/render/roughness.hpp) before the material enters a scene. Supply the linear ORM texture you already use, one coverage byte per base texel and a roughness multiplier from zero to one.

```cpp
#include <engine/render/roughness.hpp>

engine::render::Texture printedSurface() {
    using namespace engine::render;
    // Two pixels plus an authored 1x1 mip. Keep occlusion and metalness.
    Texture map{"Panel", 2, 1, 2, Format::rgba8,
                {240, 200, 0, 255, 244, 200, 0, 255, 242, 200, 0, 255}};
    const std::uint8_t ink[] = {255, 0};
    applyRoughnessMask(map, ink, .4f);
    return map;
}
```

The first green value becomes 102. The second stays 200. At half coverage the mip becomes 151. Bind the returned texture as `MeshBuilder::Maps::orm`. The material multiplies the sampled value by its roughness factor, so use 1 for a directly authored result. Call again to layer another mark. Copy the map first if other objects must retain the old finish.

- Supply tight RGBA8 data, including any existing mip levels. Coverage runs left to right, then top to bottom. Zero preserves the existing value and 255 replaces it. The helper averages coverage separately over each mip footprint and preserves other channels. It changes one specular lobe. It adds no clear coat or normal detail.
- A wrong mask size, malformed layout, compressed or sRGB texture, or invalid multiplier throws `std::invalid_argument` before editing. Unpack a linear working copy or keep the original material. Work happens on the CPU, once per authored texture. It snapshots the mask and scans its footprint for each mip. Avoid calling it every frame.
- The mask follows the surface's UVs. Repeated UVs repeat the edit. For local artwork, use a unique UV island or [project a separate patch](#keep-the-projection-attached). The helper leaves the mesh below a patch alone.

[Try the glossy ticket](https://georgevibing.github.io/raysynapse/night-shift/?pipeline&varnish). Drop a parcel with **N**, look down, hold **Z** and move around it. Compare with [matte ink](https://georgevibing.github.io/raysynapse/night-shift/?pipeline). The [ticket](../examples/game/parcel-label.hpp) applies the mask before uploading its material. The [enamel case](../examples/model-viewer/scene-fx.hpp) uses subpixel coverage around curved letters. [Measure the game](../examples/game/measure/README.md#compare-printed-finishes) or [inspect the case](../examples/night-line/README.md#play-the-ten-second-take).

## Keep the projection attached

The scene overload uses the receiver’s cached world transform. For a rigid moving object, project its local vertices and draw index slice with the span overload, omit the world matrix, specify the box in local space and attach the result to the receiver node. For bending surfaces [bind the print once](#print-on-a-bending-mesh) and update after deformation. Use a shallow box and a positive `minNormalDot` to exclude neighbouring surfaces. An optional `edgeFade` in [0, 0.5] fades toward both depth limits. Corners are clipped against six planes and winding accounts for mirrored source transforms.

Try it in [Night Shift](../examples/game/README.md). Press **N**, look down, then hold **Z**. The printed ticket should stay on the paper between the bindings. Press **X**, turn and press **N** again. The old ticket should disappear with its box. The [parcel builder](../examples/game/props.hpp) clips once in local space and uses the same scene node for the wrapper and print. The narrow projector depth and facing test exclude the sides and bottom.

The projector creates a separate surface draw. It does not write into the receiver’s normal or roughness textures. Use [regular materials](../engine/render/material.hpp) and inspect oblique views for depth conflicts. Keep `surfaceOffset` within both the budget and the box half-depth.

## Print on a bending mesh

See [Tidal Relay](../examples/orbit/README.md#bend-the-wings) for two overlapping markings on a moving fin while the surrounding reef streams in. Its [finite vertex range](streaming.md#animate-vertices-while-pages-change) uses ordinary colours and a camera without temporal history.

Use [DecalBinding](../engine/render/decal-binding.hpp) for a label that should follow a skinned or morphed mesh. Define the box in the receiver's local rest pose, select only its front triangles and bind once. Each index must refer to the supplied vertex span.

```cpp
#include <engine/render/decal-binding.hpp>

using namespace engine::render;

fx::DecalBinding makePrint(std::span<const Vertex> rest,
                           std::span<const std::uint32_t> face,
                           fx::DecalSpec mark) {
    fx::DecalBinding print;
    print.bind(rest, face, mark);
    return print;
}

const fx::Geometry& followPose(fx::DecalBinding& print,
                              std::span<const Vertex> skinned) {
    print.update(skinned);
    return print.geometry();
}
```

1. Check `geometry().empty()`. If the box missed, check the normal, depth and local origin. Reserve the index and vertex ranges once. Keep the receiver's node. Assign a material to the print.
2. After skinning, supply the same number and order of local vertices. The binding only visits attached triangles. Refresh the draw bounds and vertex data before publishing. Read the updated vertex span again after each call. UVs, tint and topology stay fixed. A closed triangle leaves no visible ink until it opens again.
3. Keep the old positions for motion vectors. On first use, cuts and replacement set previous and current positions equal. Rebind on remeshing or reorder, even if the vertex count matches. A rejected update leaves the last good geometry intact. Do not present an old print over a new pose. Keep the prior complete frame or hide the print.

[Try the moving ticket](../examples/night-line/README.md#bend-the-ticket) in both players. Compare `ticket-stamp.stage` and `ticket.stage` at frame 38. The cancellation stripe should cross the same coupon as the paper curls. The [viewer implementation](../examples/model-viewer/rig-stamp.hpp) packs the previous position into each opaque vertex and includes the mark in the actor upload. This example uses one solid material. Layering a normal or roughness change into the receiver requires a separate material operation.

## Animate safely

`evaluateParticles` samples an absolute time in seconds. Velocities are in m/s, gravity and wind in m/s², optional linear drag in 1/s. Set `emitRate = 0` for burst-only emission. Seeded IDs control spawn position, velocity, lifetime, size and roll. The view determines billboard alignment and back-to-front order within one emitter. This helper has no cross-emitter sort, collision, depth fade, trail or curl field. For GPU depth ordering and contacts, see [GPU particles](gpu-particles.md) and [The Last Coal](../examples/last-coal/README.md).

Never append new draws each frame to a live [renderer](../engine/render/README.md#ownership-and-validation). Keep topology fixed. For animation, use a host-managed dynamic buffer or reserve a fixed vertex tail and enough quads for peak occupancy. Bind the same quad index pattern once, update sorted vertices, set unused alpha to zero, use conservative bounds and advance `scene.deform.revision`. Keep `packedMotion` off for an alpha-only tail. For [mixed dust and skinning](fx-runtime.md), keep dust first and set `firstPackedDraw` to the start of the opaque rig.

## Move through the effect

The [model viewer example](../examples/model-viewer/scene-fx.hpp) puts an enamel number plate on a stationary case and drifts 256 soft, emissive motes through a 4 × 2.6 × 1.5 m volume. Both textures and their mip chains come from the example itself. The plate needs one visible opaque draw that covers a flat 17 × 9 cm patch facing +Z within 4 mm of the specified centre.

Keep one `model_viewer::SceneEffects effects` per scene. After `scene.updateWorld()`, call `effects.prepare(scene, plateCenter, dustCenter)` before binding materials or creating device resources. Pass both centres in world metres. Before each frame call `effects.update(scene, camera.eye, camera.forward, seconds)` with nonnegative absolute time. Try moving through the motes, reversing the view, then returning to the same time and pose. The plate should stay on its receiver and the motes should reproduce their earlier positions.

The example reserves its own dynamic span. Prepare it before attaching the skinned model. The two spans share a single upload and revision while preserving particle alpha. To disable the effect, load a fresh scene and skip preparation. The [example tests](../examples/model-viewer/scene-fx-tests.cpp) check projection, texture bindings, sort order, bounds, unchanged indices and exact replay through the CPU frame builder.

## Test and recover

[CPU tests](../engine/render/fx-tests.cpp) cover the projection, reversal, lifetime, drag, bounds, 65,536 particles, renderer submission and rollback. To check an edge after a projector change, run `ctest --test-dir out/core -R engine-fx-tests --output-on-failure` after the core build. The [receiver check](progress.md#check-the-panel-receiver) compares each clipped face and its UVs to an independent construction. If it fails, inspect the reported transform and the source winding before changing the offset. The printed timings measure one CPU workload. Check actual GPU blending and motion in your player separately.

`appendDecal` and `appendParticles` can share a batch only when node and material match. Give each a separate source and destination, finite inputs and tint channels in [0, 1]. Invalid inputs and budget overflows throw `std::invalid_argument` without replacing the existing batch. Narrow the source list, shorten lifetimes or lower the emission rate before raising the explicit geometry budgets.

## Cost

Keep the emitter budget proportional to visible particles.

## Limits

Use a lower live count if the frame misses its deadline.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md)
