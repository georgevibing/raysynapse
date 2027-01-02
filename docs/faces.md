# Faces that live

Give a character expressions, blinks and eyes that look at things, on top of whatever its body plays. Write `face->set("happy", .7f)` and the face does it, also in the middle of a run. Shape keys and eye joints are found by their names, so most models need no setup.

## Turn it on

The [stage](stage.md) keeps a face for each animated copy. The first call makes it, and from then on the character blinks and its eyes never stand quite still.

```cpp
auto* face = stage.face(hero);     // Null for a copy without joints.
face->set("happy", .7f);           // 70 percent, a quarter of a second to get there. It stays until you change it.
face->set("mouthSmile", .4f, 1);   // A shape key of the model, on both sides, over a second.
face->look(camera.eye);            // Every frame while the character looks at something.
```

Call `stage.update(seconds)` as before. In the [starter](../examples/starter/README.md) that is `world.animate(seconds)`.

- **`set(name, amount, seconds)`** shows an expression of the file or a shape key. Several can show at once. `clear()` takes them all back.
- **`look(place)`** turns the eyes first and then neck and head, as people do. `lookAhead()` lets go. A target behind the character is ignored until it comes round again.
- **`blink()`** blinks now, for a surprise or a nod.
- **`mouth(shapes)`** is for [speech](speech.md).
- **`names()`** lists what `set` knows.

In [TypeScript](typescript.md) the face is a part of the object: `hero.face.set('happy', 0.7)` and `hero.face.look(renderer.camera.position)`.

### Models that work at once

| Names in the model | What you get |
| --- | --- |
| The 52 shape keys of ARKit, such as `mouthSmileLeft` and `eyeBlinkRight` | Everything on this page and speech |
| A [`.vrm` avatar](import-support.md) | Its own expressions, such as `happy`, blinks, gaze with the limits of the file, and speech |
| The 15 mouth shapes `viseme_sil` to `viseme_ou` | Speech |
| Joints called `head`, `neck` and `leftEye`, `eye.L` or similar | Gaze, also without any shape key |

A model without clips stays posable when it has a skin and shape keys. To keep any other skeleton, set `GAME_KEEP_SKELETONS` to `ON` in the CMakeLists.txt of the starter, import with `--animated`, or load with `animated: true` in TypeScript.

### Change how it behaves

```cpp
face->blinking().every = 2.5f;                  // Seconds between two blinks on average. 0 is never.
face->gaze().share = 0;                         // Only the eyes move, for a guard who must not turn.
face->gaze().restless = 0;                      // A stare.
```

### Name the parts yourself

`findFace` reads the names. Change what it got wrong and give it to the stage once, before the first `face(hero)`.

```cpp
const auto& rig = *stage.rig(model);
auto setup = raysynapse::animation::findFace(rig);
setup.leftEye = rig.bone("Eye_01"), setup.rightEye = rig.bone("Eye_02");
setup.expressions.push_back({.name = "suspicious", .shapes = {{"BrowDown", .8f}, {"Squint", .5f}}, .blink = .5f});
stage.face(hero, setup);
```

`.blink`, `.gaze` and `.speech` of an expression say what is left of those while it shows. A wide laugh that shuts the eyes sets `.blink = 0`. In TypeScript the same is `hero.setFace({ leftEye: 'Eye_01', expressions: { suspicious: { BrowDown: 0.8, Squint: 0.5 } } })`.

### Without a stage

Make an `animation::Face` for each character. Call `face.apply(player, frame)` after its clip, graph and IK, and before the skin. A last touch of your own goes the same way: derive from `animation::Finish` and give it to `stage.finish(hero, touch)`. It runs before the face.

## Cost

- **Processor.** A few microseconds for each face. Nothing is allocated after the first call.
- **Upload.** With [GPU skinning](skinning.md) a face that changes sends the vertices that its shape keys can move, and nothing else. Keep the head a small part of the mesh and give shape keys to the face alone.
- **Distance.** Where the eyes of a character are less than 5 pixels apart, blinks, gaze and mouth stop and cost nothing. Expressions stay. `setup.pixels` sets that distance, and 0 never stops them. A hidden copy costs nothing.

## Limits

- **The model brings the shapes.** A model without shape keys can turn its eyes and head, and no more.
- **Wrinkles do not follow.** An expression moves vertices. It does not switch normal maps.
- **Eyes turn as joints or by shape keys.** Give eyes that are painted on the head neither, and only the head turns.
- **Both back ends draw the same face.** There is no fallback, because the work is done on the processor.

## When it fails

- **`set` throws and names the shapes there are.** The model has no such expression or shape key. Print `face->names()`.
- **The eyes look the wrong way.** The model faces another way than its eyes say, or left and right are mixed up. Set `setup.forward`, `leftEye` and `rightEye`.
- **It does not blink.** The lids are called something else. Fill `setup.blinkLeft` and `setup.blinkRight`.
- **The face never moves at all.** The clip that plays has keys for the same shapes. That is fine: the face adds to them. Check that `stage.update` runs and that the copy is visible.
- **`Stage::face` returns null.** The model was imported without joints. [Keep its skeleton](#models-that-work-at-once).

How it works inside is in the [engineering record](engineering/how-it-works.md#faces-that-live).
