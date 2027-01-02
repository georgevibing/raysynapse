# Baked static light

A street full of lamps can keep its soft bounce, dark doorways and lamp shadows for 12 bytes a vertex. Work the light out once in Blender or your own tool, store it per vertex and let characters pick it up as they walk. The sun, the sky and every lamp stay live.

## Turn it on

**Baked light is off by default** because the renderer cannot invent the values. In CMake, call `raysynapse_stage_baked_light(game)` after the last camera, material and lobe call. In `raster.hpp` add `q.bakedLight = true;` after `q.shaders = looks::shaders;` in `prepared`. Set `bounceLight` to `false` there and remove `raysynapse_stage_diffuse_grid` from CMakeLists.txt, because a pipeline takes one of the two. Fill `Scene::baked` before you create the pipeline. Remove both to return to live light alone.

### Give each vertex its light

`Scene::baked` follows the order of `Scene::vertices`. It may be shorter. Vertices past its end see all of the sky and every lamp, and receive no bounce.

```cpp
#include <raysynapse/device/pipeline.hpp>

raysynapse::gpu::Quality q{.photometric = true};
q.bakedLight = true;

scene.baked.resize(scene.vertices.size());
for (std::size_t i = 0; i < scene.vertices.size(); ++i)
    scene.baked[i] = raysynapse::render::bakeLight(bounce[i], sky[i], lamps[i]);

raysynapse::gpu::Pipeline pipeline(scene, config, q);
```

`bounce`, `sky` and `lamps` are your own arrays, read from the file your tool wrote.

| Value | Range | What to store |
| --- | --- | --- |
| `bounce` | 0 to 65,408 per channel | Light that arrives after its first hit, as linear RGB radiance of a white surface. Same units as `Lighting::ambient`, before exposure |
| `sky` | 0 to 1 | The open share of the ambient and environment light. 0 in a closed room, 1 on a roof |
| `lamps` | 0 to 1, four channels | The share of each marked lamp that reaches the point. 0 in its shadow |

Leave direct light out of `bounce`. The renderer still draws the sun and the lamps, so their light would count twice.

### Give a lamp baked shadows

Set the channel on the light. The renderer multiplies that lamp by the stored share.

```cpp
raysynapse::render::lights::Light lamp;
lamp.position = {2, 3, 0};
lamp.range = 8;
lamp.intensity = {40, 28, 16};
lamp.bakedLamp = 0; // 0 to 3. The default -1 has no baked shadow.
pipeline.setLights(std::span(&lamp, 1));
```

Four channels do not limit you to four lamps. Lamps whose ranges never meet can share one. Give each new lamp the first channel that no overlapping lamp uses. You can still dim, colour or switch a lamp while you play. Move it and its shadow stays behind.

### Light what moves

Characters, doors and repeated copies take one value for the whole draw. Look it up where the object stands, from a grid of points your tool baked, and set it in your policy. The value also says which side the light comes from, so a head under an open sky is bright on top and a face turns warm towards a shop window.

```cpp
struct Policy : raysynapse::render::ScenePolicy {
    std::vector<raysynapse::render::BakedSides> places; // One per draw. Fill it before you draw.
    void configure(unsigned id, const raysynapse::render::Material&, raysynapse::render::DrawStyle& style) const {
        style.baked = places[id].light;
        style.bakedLean = places[id].lean; // Leave it out to light every side alike.
    }
};
// At each point your tool measures a small white surface that faces +x, -x, +y, -y, +z and -z.
policy.places[id] = raysynapse::render::bakeSides(bounce, sky, lamps); // std::array of six, six, and vec4
pipeline.draw(view, light, fx, policy);
```

Blend the six readings of the nearest points as the object moves, then call `bakeSides`. The directions are world axes and stay put when the object turns.

The draw's sky and lamp shares multiply those of its vertices. Its bounce adds to theirs where the vertex sees the sky. A copied model can therefore keep the shade under its own shelves and still follow the street around it.

### Switch the lights off

A lamp you dim still leaves its stored bounce on the walls. Dim that in the [surface shader](shaders.md) of the room. `baked` starts at 1 and scales the bounce of the vertices and of the draw. The sky and the live lamps stay as they are.

```hlsl
// parameters.x: 1 when the power is on, 0 when it is out.
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.baked = lerp(0.05, 1.0, i.parameters.x); // A little light still comes in from the street.
    s.emissive *= i.parameters.x;
}
```

Compute the value from `i.position` to let the light spread along a street. Scale `Light::intensity` by the same amount in your loop.

### Change it while you play

Rewrite `Scene::baked` for the vertices you list in `render::SceneEdit::vertices`, then call `Pipeline::edit`. Appended models bring their own values through `render::appendStatic`.

### Keep the CPU copy compact

After you finish adding geometry, call `scene.compactBaked()`. It returns true when the scene uses packed rows. It leaves the original vector in place if packing would not save space. Stop using old pointers and spans after a successful conversion. For example, a viewer can keep a large static floor compact and still change a row under a door.

```cpp
scene.compactBaked();
if (vertex < scene.bakedCount()) {
    auto light = scene.bakedAt(vertex);
    light.lamps[0] = 0;
    scene.setBaked(vertex, light);
}
```

Send the same vertex edit to the pipeline as for a change to the vector. The accessors work in either layout. Call `scene.expandBaked()` before resizing, appending static geometry or using `scene.baked` directly again. Keep the scene for device recreation. Do not populate both stores.

## Cost

Packed storage keeps one value for each uniform block of up to 4,096 vertices. Other blocks use eight bytes per row with all lamps open and twelve otherwise, plus the page table. An edit can expand one block. `scene.packedBaked.storageBytes()` reports the packed allocation sizes. Conversion temporarily holds both copies. Uploads read the same values through bounded scratch storage.

On the CPU, `appendStatic` leaves a missing tail implicit. It fills a gap only when another mesh brings baked values. WebGPU and Vulkan unpack in blocks and fill gaps with neutral rows. Neither needs a second full CPU copy. The [paired controls](../raysynapse/device/tests/pictures/baked-tests.cpp) edit a visible quad across a page boundary and check the neutral tail.

The stream takes 12 bytes per vertex. On Direct3D 12 and on Vulkan with `VK_EXT_extended_dynamic_state`, a mesh collection with at least 65,536 vertices and all four lamp channels fully open uses 8 bytes per vertex plus one shared value. The first edit that shades a lamp allocates and fills the remaining 4 bytes per vertex. Each camera program also gets one more variant to download or package. A marked lamp costs nothing on a pixel where its share is 0, so a closed room can draw faster than without the bake. Moving objects and the side their light comes from add no memory. The [measured times](engineering/how-it-works.md#baked-static-light) are in the engineering record.

## Limits

- **Detail follows the mesh.** A shadow edge is as sharp as the vertices are close. Cut a large wall or floor about once a metre, or finer where a shadow must read.
- **It does not follow changes.** A door that opens or a wall that falls keeps the old light until you edit it. Use [indirect light](indirect-light.md) for a small scene that changes and [room probes](local-probes.md) for sharp reflections of a room.
- **One value lights the whole object.** A long vehicle half in a tunnel is lit alike at both ends. Split it into draws. The light leans to one side and cannot hold two bright sides with a dark front.
- **Models with values for their vertices keep their triangles.** [Virtual geometry](virtual-geometry.md) cannot show those values yet, so detail levels draw them. Everything else can come from its pieces: characters and copies that take one value for the draw, and models whose vertices are all neutral. An edit that adds or removes values changes that at once. `pipeline.virtualGeometry().reason` counts the models that kept their triangles.
- **Glass, cloth and brushed metal** with [active lobes](surfaces.md#glass-cloth-and-brushed-metal) use their vertices' values and ignore `DrawStyle::baked` and `bakedLean`.
- **Fog and shadow maps** do not read the bake. A lamp's fog still passes through walls that its baked shadow respects.
- **It works the same on Windows and in the browser.** There is no fallback to choose. Without the setting, the same scene draws with the full sky and unshadowed lamps, so check `Quality::bakedLight` before you judge a picture.

## When it fails

An out-of-range row throws before a write. If allocation fails during conversion or a row change, the previous data remains available. Keep drawing that version and retry when there is space.

- **`Scene::baked needs Quality::bakedLight`.** The scene has values and the pipeline would ignore them. Turn the setting on or clear the array.
- **`Missing shader baked-...`.** Call `raysynapse_stage_baked_light(game)` last, then rebuild and relink the player.
- **`Quality::bakedLight` is refused with another setting.** Turn off `diffuseGrid`, `indirectSurfaces`, `sampleCutouts`, `jointFiltering`, `differentialMotion` and `directionalRefinement`, and use `Tracing::raster`. See the [compatibility table](game-api.md#which-features-work-together).
- **`Baked bounce must lie in ...`** or a sky share is refused. The message names the value or the entry. Correct your tool's output and create the pipeline again. A refused edit keeps the last good frame.
- **`Baked sky share must lie in [0, 1]` from `bakeSides`.** Divide each reading by what the same surface gets from the whole sky, and clamp the noise above 1.
- **Rooms look too bright.** Direct light is in `bounce`, or the sky share was left at 1.
- **Light leaks along a wall.** Its vertices sit inside the neighbouring wall. Move the sample points a centimetre along the normal in your tool.
