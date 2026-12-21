# Baked static light

A street full of lamps can keep its soft bounce, dark doorways and lamp shadows for 12 bytes a vertex. Work the light out once in Blender or your own tool, store it per vertex and let characters pick it up as they walk. The sun, the sky and every lamp stay live.

## Turn it on

**Baked light is off by default** because the renderer cannot invent the values. In CMake, call `engine_stage_baked_light(game)` after the last camera, material and lobe call. In `raster.hpp` add `q.bakedLight = true;` after `q.shaders = looks::shaders;` in `prepared`. Fill `Scene::baked` before you create the pipeline. Remove both to return to live light alone.

### Give each vertex its light

`Scene::baked` follows the order of `Scene::vertices`. It may be shorter. Vertices past its end see all of the sky and every lamp, and receive no bounce.

```cpp
#include <engine/device/pipeline.hpp>

engine::gpu::Quality q{.photometric = true};
q.bakedLight = true;

scene.baked.resize(scene.vertices.size());
for (std::size_t i = 0; i < scene.vertices.size(); ++i)
    scene.baked[i] = engine::render::bakeLight(bounce[i], sky[i], lamps[i]);

engine::gpu::Pipeline pipeline(scene, config, q);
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
engine::render::lights::Light lamp;
lamp.position = {2, 3, 0};
lamp.range = 8;
lamp.intensity = {40, 28, 16};
lamp.bakedLamp = 0; // 0 to 3. The default -1 has no baked shadow.
pipeline.setLights(std::span(&lamp, 1));
```

Four channels do not limit you to four lamps. Lamps whose ranges never meet can share one. Give each new lamp the first channel that no overlapping lamp uses. You can still dim, colour or switch a lamp while you play. Move it and its shadow stays behind.

### Light what moves

Characters, doors and repeated copies take one value for the whole draw. Look it up where the object stands, from a grid of points your tool baked, and set it in your policy.

```cpp
struct Policy : engine::render::ScenePolicy {
    void configure(unsigned id, const engine::render::Material&, engine::render::DrawStyle& style) const {
        style.baked = placeLight(id); // Your lookup. Returns engine::render::BakedLight.
    }
};
pipeline.draw(view, light, fx, Policy{});
```

The draw's sky and lamp shares multiply those of its vertices. Its bounce adds to theirs where the vertex sees the sky. A copied model can therefore keep the shade under its own shelves and still follow the street around it.

### Change it while you play

Rewrite `Scene::baked` for the vertices you list in `render::SceneEdit::vertices`, then call `Pipeline::edit`. Appended models bring their own values through `render::appendStatic`.

## Cost

The stream takes 12 bytes per vertex on the card. Each camera program also gets one more variant to download or package. A marked lamp costs nothing on a pixel where its share is 0, so a closed room can draw faster than without the bake. Moving objects add no memory. The [measured times](engineering/how-it-works.md#baked-static-light) are in the engineering record.

## Limits

- **Detail follows the mesh.** A shadow edge is as sharp as the vertices are close. Cut a large wall or floor about once a metre, or finer where a shadow must read.
- **It does not follow changes.** A door that opens or a wall that falls keeps the old light until you edit it. Use [indirect light](indirect-light.md) for a small scene that changes and [room probes](local-probes.md) for sharp reflections of a room.
- **Glass, cloth and brushed metal** with [active lobes](meshes.md#glass-cloth-and-brushed-metal) use their vertices' values and ignore `DrawStyle::baked`.
- **Fog and shadow maps** do not read the bake. A lamp's fog still passes through walls that its baked shadow respects.
- **It works the same on Windows and in the browser.** There is no fallback to choose. Without the setting, the same scene draws with the full sky and unshadowed lamps, so check `Quality::bakedLight` before you judge a picture.

## When it fails

- **`Scene::baked needs Quality::bakedLight`.** The scene has values and the pipeline would ignore them. Turn the setting on or clear the array.
- **`Missing shader baked-...`.** Call `engine_stage_baked_light(game)` last, then rebuild and relink the player.
- **`Quality::bakedLight` is refused with another setting.** Turn off `diffuseGrid`, `indirectSurfaces`, `sampleCutouts`, `jointFiltering`, `differentialMotion` and `directionalRefinement`, and use `Tracing::raster`. See the [compatibility table](game-api.md#which-features-work-together).
- **`Baked bounce must lie in ...`** or a sky share is refused. The message names the value or the entry. Correct your tool's output and create the pipeline again. A refused edit keeps the last good frame.
- **Rooms look too bright.** Direct light is in `bounce`, or the sky share was left at 1.
- **Light leaks along a wall.** Its vertices sit inside the neighbouring wall. Move the sample points a centimetre along the normal in your tool.
