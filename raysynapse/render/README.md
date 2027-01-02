# Render a scene from C++

Build a [mesh](#draw-meshes), keep the resulting `Scene` alive and prepare one frame per camera. For objects that appear and disappear during play, start with [Stage](../../docs/stage.md). For CPU-only picking and known pool sizes, use [gameplay helpers](../../docs/gameplay.md).

Link [RaySynapse::render](../README.md#use-it-in-another-cmake-project). This header-only C++23 library takes a scene and a camera, prepares a frame and emits ordered indexed draws through your command encoder. It requires GLM. Pair it with [the optional hardware device](../device/README.md) for a complete forward pass, or supply your own command sink as shown below. [The asset reader](../assets/README.md) can populate a scene from a pack.

For a game, set a positive `Perspective::orthoHeight` for an [orthographic camera](../../docs/cameras.md) or project points to the screen. [Pool, pick and attach objects](../../docs/gameplay.md), [cull](../../docs/culling.md) and [swap levels of detail](../../docs/lod.md). [Skinning setup](../../docs/skinning.md) copies caller-owned rest vertices and weights. [Night Shift](../../examples/game/README.md) uses the camera, picking and attachment APIs in a player.

The renderer borrows the scene. The packet returned by `prepare` belongs to the renderer and is reused. Submit it or copy the data you need before preparing another view. See [the frame loop](../../docs/game-api.md#what-happens-every-frame) for update order.

## Draw meshes

[Build a planet](../../docs/drawing.md) with the header-only [MeshBuilder](mesh.hpp). Start with a [shape](../../docs/primitives.md), a [path or outline](../../docs/paths.md), or your own [triangle buffer](../../docs/meshes.md). Register materials and textures once, then call `mesh` for each placement. Call `finish()` before creating a renderer. Keep the returned scene alive and call `updateWorld()` after editing local transforms.

Set `scene.instanceRuns = true` before constructing the renderer and device to retain authored opaque order. This can save draw calls on repeated geometry at the cost of front-to-back sorting. Transparent sorting still runs. For a matched individual-draw comparison set `scene.preserveOpaqueOrder = true` in both scenes and change only `instanceRuns`. Both flags default to false. For a custom sink, [encodeInstances](encode.hpp) passes the original first draw ID, first index, index count and instance count. A gap in visible IDs, a different index range or a new material ends a run. Keep instance data in original draw order. Set the flag to false and recreate both objects to restore individual submissions.

For [live mesh replacement](../../docs/streaming.md), reserve `MeshStream` pages before binding the renderer. Use an optional [`MeshStream::Prefix`](../../docs/streaming.md#animate-vertices-while-pages-change) for fixed-topology animation before those pages. Keep the stream as the only writer and call `publishVertices` with a complete pose inside the original bounds. To inspect hit volumes or improve the order of overlapping glass, see [debug geometry and transparent sorting](../../docs/draw-tools.md).

To cull a second camera using the same padded world bounds, call `queue.retain(boxes, candidates, ordered)` before submitting any draws. Size `boxes` to the draw count and reserve that many IDs in a separate `candidates` vector. A short bounds array throws. After `finish()`, test only those IDs against the second frustum. Set `ordered` for indirect draws, instance runs or authored order. Otherwise the list starts with the camera's sorted runs and ends with offscreen draws. The [queue test](tests.cpp) exercises both paths.

### Edit surface roughness

Before upload, call [`applyRoughnessMask`](roughness.hpp) on a linear RGBA8 ORM texture with a base-resolution coverage span and a multiplier in [0, 1]. Each mip keeps its own green value outside the covered area. The other channels and geometry stay intact. The operation takes a CPU copy of the coverage and performs no uploads. Sharing a texture or UVs shares the edit. See [the two-pixel example](../../docs/fx.md#paint-roughness-under-a-mask) for application order, layout and error handling.

## Supply the width of a thin mesh

Use the optional `Scene::thin` stream for narrow opaque strips, rods and small planar lights. Supply it before constructing the photometric raster pipeline. Leave it empty for ordinary draws. A [running example](../../examples/kit-check/temporal.hpp) supplies exact widths for a rotating strip and a lamp.

```cpp
#include <raysynapse/render/thin.hpp>
// After building or loading the complete scene
const auto enabledVertices = raysynapse::render::deriveThinFeatures(scene);
raysynapse::render::validateThinFeatures(scene);
```

To supply the data yourself, resize `scene.thin` to `scene.vertices.size()`. Each 32-byte `ThinFeature` has two `vec4` fields. In `across`, give XYZ the local unit direction from the centre line to the vertex and W the **full** local width. For example, the edges of a strip spanning ±0.01 along Y use `{0,-1,0,.02f}` and `{0,1,0,.02f}`. A rectangular light may also use `secondary` along the other perpendicular axis. Leave an unused axis all zero. Enable each axis on every corner of a triangle or none. Split shared vertices where this changes. Validation throws on malformed data. Inspect each submitted range with `hasThinFeatures(scene, draw)`.

`appendStatic` preserves each stream and fills the other mesh with zero records if only one mesh supplies widths. To infer widths across an entire assembly, leave every input stream empty and call `deriveThinFeatures` after the last append. Derivation keeps an existing stream. For meshes without one, it joins triangle neighbours and coincident seams within each indexed range. It estimates the centre line from the ends, accepts straight strips and rods at least eight diameters long with little variation in radius, and recognises four-corner rectangular emitters. It skips ambiguous or unsupported parts, including CPU deformation, blended surfaces, cutouts, lobes and host programs. Inspect the result on curved or irregular geometry. Supply exact widths where inference misses the shape. Recreate the pipeline after topology or width edits.

For GPU skinning use `deriveThinFeatures(stage.scene(), stage.skinning())` and pass the same skinning object in `Quality::skinning`. A rigid part on one joint can use its bind-pose widths. Each corner of an enabled triangle needs the same joint at unit weight and an orthonormal tangent frame. The upload expresses the width axes in that frame. The vertex shader rotates them with the posed normals and tangents. Use rigid joint transforms without scale, shear or morphs. Previous widening uses the previous object transform and the current joint orientation, so a fast joint turn can leave a small motion error at the edges. Leave the stream empty on unsupported parts.

The shader follows [Persson’s phone-wire method](https://www.humus.name/Articles/Persson_GraphicsGemsForGames.pdf#page=27). It widens subpixel geometry to one scene pixel and scales coverage by the true projected width. This keeps small parts represented. Jagged edges and varying specular lighting can still shimmer. Keep the stream empty for a control.

## Keep small signals visible

Include `<raysynapse/render/emitter.hpp>` and give a photometric raster camera a single-sided opaque sphere, with uniform emission and no textures. In your draw policy retain the current `FrameView` from `begin`. Apply material and gameplay overrides first. Pass the fresh draw style, the current world-space centre and radius to the helper in `configure`.

```cpp
if (id == indicator && style.visible)
    raysynapse::render::filterEmissiveSphere(style, view, center, radius);
```

See [the per-camera policy](../../examples/game/game.hpp) for a working example. Only request this on normal colour views. Use a convex mesh like `sphere(radius, 16, 8)` with a uniform world scale. The radius argument includes that scale. Use the same length units as the camera. The helper uses the view height and projection, so match the camera aspect to the render size.

A projected radius of at most 1.5 pixels selects a square with the projected disc's on-axis area. Each pixel receives a tent-weighted fraction. This sets the draw to transparent, disables casting and indirect drawing, and reserves all of `style.detail`. Apply it last. A false return leaves the supplied style untouched. Start with a new style for each frame and view. Do not copy the adjusted style to another camera. Skip the call to restore ordinary rendering. Use full geometry for nearby lights and for materials whose texture, reflections or shadow must survive at this scale. See [device limits](../device/README.md#filter-a-distant-luminous-sphere).

## Physical lighting inputs

The [optional spot controls](../device/README.md#experimental-coverage-and-selection) extend the light upload. For an empty list keep the four zero words. Otherwise word 7 is the second grid's positive axial depth threshold as float bits, or zero. Both the threshold and the 256 depth slices use clip W for perspective. For [parallel views](../../docs/cameras.md#light-a-parallel-view), supply the matching eye in `FrameView::eyeTime.xyz` and standard 0–1 depth. Measure distance along the normalized spatial Z row of the view-projection matrix from the eye plane. Clip W stays one for XY projection.

The second grid's XY masks follow the ordinary grid and optional depth slices. Check primary overflow first. Choose the tighter mask only if *both* the centre and reconstructed receiver are beyond the split. Union the two depth masks before intersecting XY. Read source IDs in ascending order. The `references` and `maxOverlap` statistics describe the primary grid. `bytes` charges both grids. See the [independent readers](lights-tests.cpp).

Use [photometry](photometry.hpp) for manual gain, point and spot flux conversions and tints, [light selection](lights.hpp) for CPU lists and [shadow pages](shadow-pages.hpp) for bounded cache updates. These headers need only GLM and the standard library. The [hardware example](../device/README.md#meter-light-in-a-player) consumes all three. If you own submission, keep the borrowed arrays until the updates have been recorded, clear every dirty layer including empty ones, and reset the page set after a failed submission. Submit all updates before sampling the table. With fitted sun cascades pass `Readers::surfaces` or `Readers::view` as the last argument of `build` if only this view looks the sun up. Cascades that are redrawn often then [leave out casters](../../docs/engineering/how-it-works.md#casters-nobody-needs) whose shadow nobody sees. The default draws them all.

### Shadow resolution

A changed caster revision still invalidates its shadow when the bounds stay fixed. Motion, visibility and casting can change independently. A page that keeps a still layer must forget a moving caster even if it has stopped casting. After submission failure call `shadows::Set::reset()` before reuse. [Profile moving casters](../../docs/profiler.md#find-expensive-draw-or-shadow-work) with and without a still layer.

The optional `shadows::Options::directionalDivisions` sets the number of fine pages on each axis for successive sun cascades, nearest first. Use zero to inherit `divisions`, one for a single coarse map, or 2, 4 or 8 for finer detail. For selected local lights, leave `localDivisions` empty to inherit `divisions` or supply one entry per element of `lights` using the same values. For example, `lights = {7, 3}` with `localDivisions = {2, 0}` refines light 7 while light 3 inherits the global setting. Reorder the two arrays together. Every cube face of a selected source uses its setting. The separate legacy point light always uses `divisions`. Length mismatches and invalid grids throw `std::invalid_argument`. A subdivided face needs a root plus up to the square of its grid size in fine pages. A shadow set may change subdivision between frames without reusing stale demand counts. The [device instructions](../device/README.md#local-lights-and-shadow-pages) explain how to reserve capacity.

An extended frame packet can set `glm::uvec2 resumeOutput` to the preceding native viewport for one scheduled return to a smaller input on both axes. The caller must guarantee an unchanged output and compatible display history and clear the value on other frames. A mismatched previous viewport or explicit cut still resets the view. Ordinary packets retain their size check.

When trimming static casters, a bounded table skips repeated vertex visits within a piece. A change to alpha or cutoff refreshes the affected shadows while keeping the same world bounds for unchanged triangles. Sparse vertex reuse can cost more CPU time.

The independent [static caster experiment](../../docs/sun-shadows.md#trim-static-casters) sets `shadows::Options::trimSunCasters`. It defaults off. A fitted update can now supply `Update::ranges` even without detail levels. Consume each nonempty table by draw ID. Keep source vertex and index data authoritative, update revisions when geometry changes and rebuild all clients. Use complete ranges for off-view readers.

The first use builds bounds for groups of 1,024 triangles in large static draws. Busy pages can exclude whole groups at either end of the original index range. Check the [camera turn and relighting example](../../examples/sponza-gi/README.md#check-transparent-lighting-and-shadow-work). A page may need a redraw even with the same projection if previously excluded geometry can cast onto a new receiver. Off-view readers, moving or deformed geometry, custom vertex shaders, alternate geometry, wide maps and tiled shadows retain the ordinary selection.

Rebuild clients after the header change. Measure the first draw and CPU submission as well as GPU time. Set the flag back to `false` if setup or submission dominates, or if coverage differs. Leave grouping off to isolate this experiment.

For a moving camera, `shadows::Options::groupSunTexels` experimentally groups fitted sun page movement on 512 and 1024 pages. [Check the cascade boundaries](../../docs/sun-shadows.md#group-fitted-updates) and rebuild clients after updating the header. The new flag is appended and defaults to false.

For a constrained pool try `options.refineDirectional = true`. The built-in raster device requires `Quality::directionalRefinement` at creation and optional shader staging. The default is false. With directional shadows enabled, the experimental switch selects a covered position for the sun lookup on both raster APIs, including the `allPages` control. Only when demand exceeds capacity does the CPU project local draw bounds directly into the sun grid. This can rule out empty cells created by rotating a world-space box. The scheduler retains the original conservative counts, caster set, guard and roots. Dynamic, projective or non-finite projections can stop refinement. Requests and fallbacks count pages after refinement. Include deformation in `State::padding` or declare the draw dynamic. Custom consumers must use the same receiver rule as the [page pipeline](../device/README.md#local-lights-and-shadow-pages).

## First frame

This example takes a validated [Scene](scene.hpp) and a command sink. Construct the renderer once and call `draw` for each frame. The sink uploads the view and instances, starts a pass, binds materials and records indexed draws using the original instance ID.

```cpp
#include <raysynapse/render/renderer.hpp>
#include <raysynapse/render/encode.hpp>

namespace render = raysynapse::render;

struct Viewport {
    const render::Scene& scene;
    render::Renderer<> renderer;

    explicit Viewport(const render::Scene& source) : scene(source), renderer(scene) {}

    void draw(float seconds, auto& commands) {
        const auto& frame = renderer.prepare({
            .camera = {{0, 0, 0}, {0, 0, -1}, 1.f, 16.f / 9, .1f, 100.f},
            .width = 1280, .height = 720, .time = seconds
        });
        commands.upload(frame.view, frame.instances);
        auto pass = [&](const auto& ids, bool blend) {
            commands.begin(blend);
            render::encodeIndexed(scene.draws, ids,
                [&](unsigned, unsigned material) { commands.bind(material); },
                [&](unsigned id, unsigned first, unsigned count) {
                    commands.indexed(id, first, count);
                });
            commands.end();
        };
        pass(frame.opaque, false);
        pass(frame.transparent, true);
    }
};
```

In `configure`, set `style.castsShadowMap = false` on backgrounds that would be clipped by a bounded direct projection. This restricts the direct `ShadowView` queues only. Geometry stays visible to the camera. The device still honours `style.castsShadow` for the local page table and ray masks. Leave the new flag true for ordinary casters. Test all camera and light angles against [the frame tests](frame-tests.cpp).

The sink names above belong to the example. There is no device base class. For a runnable, windowless host see the [print studio test](frame-tests.cpp). It also uses two shadow views, animation, live material edits and independent cameras.

### Assemble static scenes

Use [appendStatic](append.hpp) at load time to mount independently authored scenes. Supply a host node index to attach every incoming root to that node. Omitting the parent keeps the incoming roots independent. The [studio](../sample/main.cpp) mounts both prints before constructing the material policy and device.

```cpp
#include <raysynapse/render/append.hpp>
#include <utility>

namespace render = raysynapse::render;

render::Scene makeStand(render::Scene prints) {
    render::Scene scene;
    scene.nodes.push_back({"Stand"});
    scene.nodes[0].local[3].z = -3.f;
    const auto cards = render::appendStatic(scene, std::move(prints), 0);
    for (unsigned i = 0; i < cards.materialCount; ++i)
        scene.materials[cards.firstMaterial + i].roughness = .6f;
    return scene;
}
```

The operation consumes the attachment, keeps the host's existing IDs and returns a [StaticRange](append.hpp). Each collection has a first index and count, such as `firstVertex` and `vertexCount`. Shared draw ranges stay shared. All worlds are recomputed from local transforms. Local visibility survives reparenting, and the next `updateVisibility` or `prepare` evaluates inherited visibility.

Imported detail levels and cluster meshes survive assembly. The renderer updates the draw and vertex references of each level, keeps shared cluster pages and marks unclustered draws with `clusters::NONE` when either scene has a cluster lookup. Invalid level ranges or cluster references throw `std::invalid_argument` before either scene changes.

Complete assembly before adding a deformation range or binding a renderer or editor. Appending can relocate scene storage. A `gpu::Pipeline` accepts static meshes appended later through [`Pipeline::edit`](../device/README.md#edit-a-scene-under-its-pipeline). Reserve geometry space in advance when loading a large host. Each call checks both scenes' topology, texture references, transforms and triangle ranges. Aliasing, invalid bindings or parents, and existing deformation state throw `std::invalid_argument` before consuming either scene. Validate vertex attributes and texture payloads in your loader.

Use [instanceStatic](../../docs/meshes.md#repeat-an-imported-assembly) before binding to repeat one of those ranges under many parents. Each result names the original bulk data and its own nodes and draws. The batch validates the scene once, keeps child relationships, and recomputes world transforms from locals. Append a separate mesh for independent vertex or baked light edits.

### Facing the camera

The [billboard basis](billboard.hpp) keeps particles independent of the renderer's camera ownership. Supply a vector from the centre toward the eye for spherical alignment, or the reverse view direction for parallel sprites. The matrix takes a unit quad spanning −1 to +1 in local XY, with its normal along +Z.

```cpp
#include <raysynapse/render/billboard.hpp>
using raysynapse::render::Billboard;
const auto quad = Billboard::facing(eye - centre).transform(centre, {.03f, .05f});
// Depth is positive along the camera forward vector. The field of view is in radians.
const float pixelRadius = depth * std::tan(verticalFov * .5f) / height;
const auto print = Billboard::footprint({.0002f, .0003f}, pixelRadius);
submit(Billboard::facing(-forward).transform(centre, print.extent), alpha * print.coverage);
if (auto streak = Billboard::axial(b - a, eye - a)) {
    const auto offset = .001f * streak->right;
    emit(a - offset, a + offset, b - offset, b + offset);
}
```

`footprint` widens each half-extent to at least the supplied radius. It returns an opacity multiplier equal to the original area divided by the filtered area. For additive light, apply the multiplier to radiance instead. Use a soft shape in local UVs to smooth motion at the pixel edge. Invalid extents, negative radii and non-finite inputs throw. Use positive forward depth for perspective sprites parallel to the image plane.

`facing` rejects zero and non-finite directions and chooses a stable alternate up axis near the poles. `axial` returns an empty optional if the segment collapses in projection. The returned vectors and transform are values. The host chooses how to submit and shade them. See [shot 4](../sample/main.cpp) for the independent translucent print.

## Ownership and validation

- Keep one [Renderer](renderer.hpp) per view and prepare it serially. The scene must outlive it. Keep node, draw, vertex, index and material topology stable. After appending to the scene call `Renderer::grow()`, and `restart(id)` for a draw that now shows another mesh. A [pipeline does both](../device/README.md#edit-a-scene-under-its-pipeline) in `Pipeline::edit`. Replace the renderer on any other topology change, even when counts match. Call `scene.updateWorld()` after updating local transforms. Values such as visibility and roughness can change between frames.
- Validate loaded data before use. Parents precede children, roots use `-1`, indices address the global vertex array, local bounds enclose the mesh and world transforms must be finite and invertible. Check texture references, vertex indices and buffer limits in the loader. Construction checks parent order, draw references and index ranges. Invalid views and detected topology changes throw `std::invalid_argument`.
- `prepare` returns a borrowed [frame packet](frame.hpp) valid until the next call or destruction. Copy uploads into storage protected by your GPU fences. Never retain references for asynchronous work. Output and scratch vectors reuse capacity. Sorting can use temporary storage.

## Camera and history

Supply a finite unit forward direction, nonparallel up axis, vertical FOV in radians, positive aspect ratio, ordered positive near and far distances, render dimensions in pixels and time in seconds. Use right-handed coordinates and depth from 0 to 1. `Perspective::ray` accepts top-left normalized coordinates and ignores jitter.

`Sampling::single` is the default. Temporal mode cycles through a nonzero `period` of Halton offsets, unless jitter is disabled. `ViewInput::jitterScale` multiplies each temporal offset in pixels. Use a finite value in (0, 1], default 1. Changing the scale resets the history. Set `jitter = false` for zero offset. To use a shorter cycle in motion, set `ViewInput::movingPeriod` to its length in frames. Zero keeps one sequence for all poses. A nonzero value starts with Halton and follows moving cameras with Halton. With `sobol` enabled, a stopped camera takes the longer Sobol sequence. After an explicit cut in an existing view, `FrameView::recovering` marks one motion cycle of coverage recovery. The previous projection and offset always describe the actual previous sample. Progressive mode uses consecutive samples while pose, lens and time are frozen. The host implements accumulation and resolve. `view.jitter` holds the current UV offset in xy and the change in zw.

On `view.reset` discard history. Previous matrices and time then equal current values. Resize, clip plane, aspect or sampling changes and jumps reset automatically. A jump is movement that the frames before do not explain, so speed, a roll and a zoom keep their history. [CutPolicy](frame.hpp) sets how far one frame may go beyond the last pace: translation in world units, direction as a cosine and FOV in radians. Set `input.cut` or call `reset()` on camera changes, teleports, changed lighting, scene edits and other discontinuities. Invalidate affected shadow maps separately.

## Passes and extensions

A derived packet may define `void classify(unsigned id, bool enabled, const Material&, const DrawStyle&)`. The renderer calls it once per draw after the policy has configured the draw, before camera and light culling. The enabled flag combines node hierarchy and policy visibility. Clear any per-draw participation for disabled entries. The [lighting pipeline](../device/pipeline.hpp) uses this callback to keep ray occluders and shaded hits independent. Ordinary packets pay no callback cost. A packet that keeps per-draw history may instead define the same function with a fifth `bool restart` argument. It is true on the first frame, after a cut and for a draw that came back. The Pipeline uses it to keep the previous parameters of [surfaces that move vertices](../../docs/shaders.md#move-the-surface).

- For `Renderer<N>` supply an array of `N` [ShadowView](frame.hpp) values. Each supplies a world-to-clip matrix and a refresh bit. Skip a cached layer when false. Clear a refreshed layer even with no casters. Off-camera draws can still shadow a light.
- Direct opaque draws sort front to back. Blends sort stably back to front. Request `gpuDriven` only with a matching GPU culler. Eligible opaque IDs can then include off-camera draws and remain in submission order. Handle any host exclusions in the backend too. Wireframe forces a direct frame. Read the resulting `frame.gpuDriven`.
- [encodeIndexed](encode.hpp) binds once per consecutive material run and emits every draw, preserving ID and order. Within a pass all draws sharing a material must share pipeline and resources. Put per-instance work in the emit callback. Split passes if a binding depends on another key.
- Derive a policy from `ScenePolicy` and pass it as the third argument of `prepare`. Override only the hooks you need. `begin` sees the view and frustum once. `world` returns a transform per draw. `configure` adjusts [DrawStyle](renderer.hpp) per draw, including visibility, caster and indirect eligibility, linear colour and nonnegative world-space bounds padding. Padding starts at `Material::displacement`, a mesh-space reach, times the largest stretch of the draw's world transform. Add to it rather than replacing it. Hidden parents suppress descendants. Hidden instances retain motion history. Unchanged world matrices reuse their inverse transpose until a cut or transform change.
- To carry custom uniforms, derive a packet from `FramePacket<N>` and use `Renderer<N, MyPacket>`. Only modify your extension fields and optional trailing instances through `output()`. Reserve those slots with the second constructor argument. Their uploads and passes are host-owned. Keep engine buffers, history and IDs intact.

## Shader contract

Only [Instance](frame.hpp) has a fixed 256-byte upload layout with 16-byte alignment. Matrix offsets are 0, 64 and 128 for world, inverse transpose and previous world. At 192, 208, 224 and 240 are linear base RGBA, emissive RGB with reflection factor, [surface factors](material.hpp) and detail. Surface channels are roughness, metallic, mapped normal scale and alpha cutoff. Detail defaults to zero with coat in z. While `Material::shader` selects a [host shader](../../docs/shaders.md), the fourth column of the inverse transpose carries `DrawStyle::parameters`. Match the layout assertions in consuming shaders. Pack `FrameView` into your own uniforms. Never upload the C++ packet as bytes.

## Local bend field

[`Bend`](bend.hpp) models small departures from a straight local Y axis. Supply `pivotScale` as a local anchor and metres per local unit under uniform scaling. `reach.xy` are reciprocal lengths in inverse metres, positive above and negative below the collar. `reach.zw` scale the vertical offset of each side between 0 and 1. `collar` is the fixed distance in metres on either side of the anchor.

Each end supplies X and Z turns in radians and two phase offsets. The bend weight varies smoothly from zero at the collar edge to one at the end of its reach. The phase contribution peaks at the midpoint and vanishes at both ends. Use finite, modest angles and a slender shape. Keep the deformation gradient nonsingular over the mesh. This linearized model does not handle folds or self-collision.

For contact at local bind point `p`, use `baseWorld * field.carrier() * glm::vec4(field.point(p), 1)`. The carrier accounts for the upper turn, so collar points stay fixed after composition. For a CPU reference, copy the bind vertices once to a separate destination, set `color.w` to `Bend::pack(glm::vec3(color))` there and call `field.apply(source, destination)` each frame. It keeps UVs and tangent sign, updates the normal by the inverse transpose and stores the previous position in `color.xyz`. This sacrifices vertex alpha. The [optional device pass](../device/README.md#bend-a-flexible-mesh) accepts the same field.

## Sample a moving collision mesh

Use the [CPU particle world](fx-runtime.hpp) to bounce particles against your own triangles. For a stationary mesh call `world.setCollider(mesh)`. For straight motion submit `world.setMovingCollider(before, after)` before each step. If a tip swings in an arc, sample the animation halfway through the tick as well. Averaging the endpoints loses the arc.

Include `<raysynapse/render/fx-runtime.hpp>`. In your host, create the world and emit once. Repeat the last three lines per tick.

```cpp
namespace fx = raysynapse::render::fx;
fx::World world({.particles = 256, .events = 512, .triangles = 128, .motionSegments = 2});
world.emit(myParticleSpec, myBurst);

world.setSampledCollider(before, middle, after, {.restitution = .5f, .friction = .2f});
world.step();
auto events = world.events();
```

Supply three spans of `fx::Triangle` in world metres. Keep triangle and vertex order identical. The world copies the poses. Read events before the next step. For each impact, `tickFraction` measures time across the full tick and `surfaceVelocity` gives the velocity in m/s of the point that was hit. Bounce and friction use relative velocity. Draw the resulting particles with your own geometry or [billboards](../../docs/fx.md).

Only the mesh motion subdivides. Forces and particle lifetimes still advance once at 60 Hz. The default `motionSegments = 1` accepts a pair of poses. Reserve up to 32 intervals and supply equally spaced poses including both endpoints. Reserve the triangle count once, up to 65,536. Extra samples increase storage and collision work. Check `fx::World::requiredBytes` before allocation.

If you skip the next update the mesh stays at its last pose. Use `setCollider(after)` for a cut or `setCollider({})` to remove it. Start outside the mesh and avoid collapsed faces. Check `world.stats().contactClamps` when a particle gets stuck after four contacts. Try a simpler mesh or more samples for a fast turn. Compare the [rotating tip](../../docs/fx-events.md#catch-a-rotating-tip) with [your own rig](../../docs/fx-events.md#check-an-imported-rig). For one pose pair per GPU step see [D3D12 and WebGPU](../device/README.md#bounce-particles-on-a-moving-mesh).

## Atmospheric scattering

The optional [atmosphere module](atmosphere.hpp) takes height in metres, scattering and extinction per metre, angles in radians and RGB energy in linear light. Bake the profile off the rendering thread with `auto data = raysynapse::render::atmosphere::bake();`. The current 512 × 256 RGBA16F layout occupies 1 MiB. `validate(data)` checks the version, physical ranges, dimensions, data and unused texels. `profile(data)` recovers the quantised parameters from a validated atlas. Treat the values as immutable after baking. Rebuild if the physical composition changes. Time of day, view and light energy can change without another bake.

See the [device example](../device/README.md#draw-a-physical-sky) for staging, atmospheric height and failure recovery. The lookup is terrestrial and uses a spherical ground surface. Preserve the eye's altitude when rebasing the local origin. Keep terrain shadowing, ground geometry and local weather under separate control.

## Fog and scattering controls

Use [volumes.hpp](volumes.hpp) for a homogeneous layer or a bounded density lattice. Work in metres and linear radiance. A segment stores added radiance and transmission. Compose near to far, then apply the remaining background once.

```cpp
#include "volumes-scatter.hpp"

glm::vec3 fog(glm::vec3 source, glm::vec3 background) {
    using namespace raysynapse::render::volumes;
    auto nearLayer = homogeneous(.42f, .5f, source);
    auto farLayer = homogeneous(.42f, 3.f, source);
    return compose(nearLayer, farLayer).over(background);
}

auto indirect() {
    using namespace raysynapse::render::volumes;
    std::vector<float> density(27);
    density[13] = 1.f;
    auto field = build({2, 2, 2}, glm::vec3(-1), glm::vec3(1), density);
    Medium medium{.extinction = .45f, .albedo = {.55f, .85f, .9f}, .asymmetry = .25f};
    return scatter(field, medium, {0, 1, 0});
}
```

Supply one density per grid node in X-fastest order and leave one empty node at every boundary for [offline scattering](volumes-scatter.hpp). Use a unit vector toward the illuminant. Rebuild the field when density changes. The per-cell maximum only bounds trilinear interpolation of the original samples. The 32 MiB logical payload bound covers density, cell maxima and the optional output moments. Budget temporary CPU storage separately. Lower the 16 MiB coefficient cache limit or set it to zero to recompute paths.

The [Slang functions](../device/shaders/volumes.slang) require a host to supply visibility, lighting and storage. These are experimental numerical controls. No cloud renderer or weather simulation runs by default.

## Outdoor lighting

[Outdoor utilities](outdoor.hpp) use GLM and the same distance units as the scene. The host chooses the colour space, solar or lunar intensity, shadow count, caster set, motion and weather. For example, take one light direction in a frame local to the camera.

```cpp
#include <raysynapse/render/outdoor.hpp>

auto keyLight(glm::vec3 centre, glm::vec3 toSun) {
    auto L = glm::normalize(toSun);
    auto throughAir = raysynapse::render::solarTransmittance(L.y);
    auto nearMap = raysynapse::render::directionalCascade(centre, L, 24.f, 2048, 2048.f);
    auto farMap = raysynapse::render::directionalCascade(centre, L, 320.f, 2048, 2048.f);
    // Keep source attenuation separate from the colour supplied by the host.
    struct Light {
        glm::vec3 transmission;
        raysynapse::render::DirectionalCascade nearField, farField;
    };
    return Light{throughAir, nearMap, farMap};
}
```

- Supply a finite, nonzero direction **toward** the source. Solar transmission expects the sine of the apparent elevation between −1 and 1 and nonnegative RGB vertical optical depths. It returns zero below the horizon. Use an independent model for moonlight. Invalid arguments throw.
- The projection covers a square of twice the radius. Translation is snapped along two light-plane axes. Use a fixed roll vector away from the pole of a moving source. Near parallel input falls back to another axis and can change roll suddenly. Keep receivers and casters in the same [local frame](../world/README.md). Extend the depth radius to include all intended blockers.
- Render to each layer of a conventional sampled depth array, clear to 1 and test less equal, independent of reverse camera depth. Use the same animated surfaces and cutouts as the colour pass. Cull in light space. Barrier the array before sampling. The [Slang receiver](../device/shaders/cascade.slang) takes the world texel size, reciprocal resolution and reciprocal **full** depth interval. Blend its coverage against the next layer or unshadowed result. The normal offset and four filtered comparisons are starting values. Verify contact on thin and grazing surfaces in the consuming renderer.
- [Column length](../device/shaders/air.slang) integrates a vertical exponential density along a segment. Give it a positive scale height, then use measured extinction coefficients per distance. [Local obscurance](../device/shaders/obscurance.slang) expects normalised radial distance in alpha and a scaled pinhole basis. Apply only where the depth representation is meaningful. It cannot see surfaces behind the first layer or outside the view.

To audit the contract, run the outdoor core tests. A device consumer can disable the passes entirely. When changing depth format, clip conventions, bias or layer resolution, compare to an unshadowed draw and a known occluder, then inspect silhouettes and contact in motion.

## Effects and contact

Use [surface bindings](../../docs/fx.md#print-on-a-bending-mesh) for projected geometry on a deforming triangle mesh. Use [decals and billboards](../../docs/fx.md) for stateless geometry or the [emitter pool](../../docs/fx-runtime.md) for fixed-tick positions, lifetimes and motion. The pool produces particle state. Your host chooses what to draw. Add [static and moving mesh contacts, event chains or lifetime curves](../../docs/fx-events.md), turn paths into [indexed ribbons](../../docs/trails.md) or compute [diffuse scattering and curved rays](../../docs/medium.md) for a custom volume pass.
