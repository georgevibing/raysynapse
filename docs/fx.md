# A panel label and drifting sparks

Print a label onto a surface, paint glossy ink into a material and drift sparks through the air. Each returns ordinary geometry or a texture that you draw with your own materials. No GPU simulation or shader changes are required.

## Use it

**Particles need your emitter.** An unbounded burst can hide the scene and miss the frame deadline. No `raster.hpp` tier, Quality or Effects field or extra shader creates geometry. Start with `raysynapse::render::fx::EmitterSpec sparks; sparks.emitRate = 24;` in your scene code for 24 particles per second. Use the same setup and bounded update below in either loop. Omit the emitter to turn it off.

[fx.hpp](../raysynapse/render/fx.hpp) clips a mesh decal to a surface and generates billboards on the CPU. Both return indexed geometry with normals, tangent frames, UVs, linear RGBA tints and bounds. You choose how to submit the draws.

### Try a single frame

Use a panel centred at the origin facing +Z, an identity root node for effects and two materials with `blend = true`. Put the printed label and a soft spark on separate textures with straight alpha. Material emission controls the brightness of a spark. Build the geometry before constructing the renderer or adding a deformation range.

```cpp
#include <raysynapse/render/fx.hpp>

namespace render = raysynapse::render;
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

Look for an 80 × 40 cm label raised 2 mm above the panel. The sparks rise and drift right. The same timestamp and camera reproduce the same quads.

| Setting | Meaning | Default |
|---|---|---|
| `DecalSpec::surfaceOffset` | Metres along the surface normal, against depth conflicts. At most the budget and the box half-depth | 0.002 |
| `DecalSpec::minNormalDot` | Triangles facing further from the box normal than this are left out | 0.2 |
| `DecalSpec::edgeFade` | Fades toward both depth limits, 0 to 0.5 | 0 |
| `EmitterSpec::emitRate` | Particles per second. 0 for burst only, with `burstCount` | 20 |
| `EmitterSpec::duration` | Seconds of emission. 0 emits continuously | 0 |
| `EmitterSpec::minLifetime`, `maxLifetime` | Seconds a particle lives | 0.5, 1.5 |
| `EmitterSpec::gravity`, `wind` | m/s² | (0, −9.81, 0), 0 |
| `EmitterSpec::drag` | Linear drag, 1/s | 0 |
| `EmitterSpec::seed` | Seeds spawn position, velocity, lifetime, size and roll | 1 |
| `ParticleBudget::maxParticles` | Particle cap of one build. An overflow throws | 4096 |

### Animate safely

`evaluateParticles` samples an absolute time in seconds, and velocities are in m/s. The view sets billboard alignment and back-to-front order within one emitter.

Never append new draws each frame to a live [renderer](../raysynapse/render/README.md#ownership-and-validation). Keep topology fixed. For animation, use a host-managed dynamic buffer or reserve a fixed vertex tail and enough quads for peak occupancy. Bind the same quad index pattern once, update sorted vertices, set unused alpha to zero, use conservative bounds and advance `scene.deform.revision`. Keep `packedMotion` off for an alpha-only tail. For [mixed dust and skinning](fx-runtime.md), keep dust first and set `firstPackedDraw` to the start of the opaque rig.

### Paint roughness under a mask

Use [`applyRoughnessMask`](../raysynapse/render/roughness.hpp) before the material enters a scene. Supply the linear ORM texture you already use, one coverage byte per base texel and a roughness multiplier from zero to one.

```cpp
#include <raysynapse/render/roughness.hpp>

raysynapse::render::Texture printedSurface() {
    using namespace raysynapse::render;
    // Two pixels plus an authored 1x1 mip. Keep occlusion and metalness.
    Texture map{"Panel", 2, 1, 2, Format::rgba8,
                {240, 200, 0, 255, 244, 200, 0, 255, 242, 200, 0, 255}};
    const std::uint8_t ink[] = {255, 0};
    applyRoughnessMask(map, ink, .4f);
    return map;
}
```

The first green value becomes 102. The second stays 200. At half coverage the mip becomes 151. Bind the returned texture as `MeshBuilder::Maps::orm`. The material multiplies the sampled value by its roughness factor, so use 1 for a directly authored result. Call again to layer another mark. Copy the map first if other objects must retain the old finish.

Supply tight RGBA8 data, including any existing mip levels. Coverage runs left to right, then top to bottom. Zero preserves the existing value and 255 replaces it. Other channels are preserved.

[Try the glossy ticket](https://raysynapse.com/night-shift/?pipeline&varnish). Drop a parcel with **N**, look down, hold **Z** and move around it. Compare with [matte ink](https://raysynapse.com/night-shift/?pipeline). The [ticket](../examples/game/parcel-label.hpp) applies the mask before uploading its material.

### Keep the projection attached

The scene overload uses the receiver's cached world transform. For a rigid moving object, project its local vertices and draw index slice with the span overload, omit the world matrix, specify the box in local space and attach the result to the receiver node. For bending surfaces [bind the print once](#print-on-a-bending-mesh) and update after deformation. Use a shallow box and a positive `minNormalDot` to exclude neighbouring surfaces.

Try it in [Night Shift](../examples/game/README.md). Press **N**, look down, then hold **Z**. The printed ticket should stay on the paper between the bindings. The [parcel builder](../examples/game/props.hpp) clips once in local space and uses the same scene node for the wrapper and print.

### Print on a bending mesh

Use [DecalBinding](../raysynapse/render/decal-binding.hpp) for a label that should follow a skinned or morphed mesh. Define the box in the receiver's local rest pose, select only its front triangles and bind once. Each index must refer to the supplied vertex span.

```cpp
#include <raysynapse/render/decal-binding.hpp>

using namespace raysynapse::render;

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

1. **Bind.** Check `geometry().empty()`. Reserve the index and vertex ranges once. Keep the receiver's node. Assign a material to the print.
2. **Update after skinning.** Supply the same number and order of local vertices. Refresh the draw bounds and vertex data before publishing. Read the updated vertex span again after each call.
3. **Keep the old positions for motion vectors.** On first use, cuts and replacement set previous and current positions equal. Rebind on remeshing or reorder, even if the vertex count matches.

[Try the moving ticket](../examples/night-line/README.md#bend-the-ticket) in both players. Compare `ticket-stamp.stage` and `ticket.stage` at frame 38. The cancellation stripe should cross the same coupon as the paper curls.

### Move through the effect

The [model viewer example](../examples/model-viewer/scene-fx.hpp) puts an enamel number plate on a stationary case and drifts 256 soft, emissive motes past it. Keep one `model_viewer::SceneEffects effects` per scene. After `scene.updateWorld()`, call `effects.prepare(scene, plateCenter, dustCenter)` before binding materials, creating device resources or attaching the skinned model. Before each frame call `effects.update(scene, camera.eye, camera.forward, seconds)` with nonnegative absolute time.

## Cost

- **Particles.** Everything runs on the CPU. Keep the emitter budget proportional to visible particles, and reserve quads for peak occupancy.
- **Decals.** Each projector creates a separate surface draw. A rigid receiver is clipped once in local space. A bending print visits only its attached triangles on each update.
- **Roughness mask.** Work happens on the CPU, once per authored texture. It snapshots the mask and scans its footprint for each mip. Avoid calling it every frame.
- **GPU work.** CPU timings do not include blending. Check blending and motion in your player.

## Limits

- **One emitter at a time.** There is no cross-emitter sort, collision, depth fade, trail or curl field. For GPU depth ordering and contacts, see [GPU particles](gpu-particles.md) and [The Last Coal](../examples/last-coal/README.md).
- **Batches.** `appendDecal` and `appendParticles` can share a batch only when node and material match.
- **A decal is its own draw.** It does not write into the receiver's normal or roughness textures. Use [regular materials](../raysynapse/render/material.hpp) and inspect oblique views for depth conflicts.
- **The roughness mask follows the surface's UVs.** Repeated UVs repeat the edit. For local artwork, use a unique UV island or [project a separate patch](#keep-the-projection-attached). It changes one specular lobe and adds no clear coat or normal detail. It leaves the mesh below a patch alone.
- **A bending print keeps its UVs, tint and topology.** A closed triangle leaves no visible ink until it opens again. Layering a normal or roughness change into the receiver requires a separate material operation.

## When it fails

- **Invalid input or a full budget.** `appendDecal` and `appendParticles` need a separate source and destination, finite inputs and tint channels in [0, 1]. Otherwise they throw `std::invalid_argument` without replacing the existing batch. Narrow the source list, shorten lifetimes or lower the emission rate before raising the explicit geometry budgets.
- **The roughness mask is rejected.** A wrong mask size, malformed layout, compressed or sRGB texture, or invalid multiplier throws `std::invalid_argument` before editing. Unpack a linear working copy or keep the original material.
- **The decal is empty.** The box missed. Check the normal, depth and local origin.
- **A bending print update is rejected.** The last good geometry stays intact. Do not present an old print over a new pose. Keep the prior complete frame or hide the print.
- **The frame misses its deadline.** Use a lower live count.
- **Turn it off.** Omit the emitter, or remove both attachments and rebuild the scene. For the model viewer effect, load a fresh scene and skip preparation.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#decals-and-dust)
