# Paint pictures that surfaces read

Let the ground remember what happened on it. Your game paints a picture while it runs, and your [surface shader](shaders.md) reads it: footprints in snow, tyre marks, scorched earth, wet spots, a fog of war. Thousands of marks cost the same as one, and they stay until you paint over them.

## Turn it on

**Painted pictures are off** until you say how large they are. In `prepared()` of `raster.hpp` add `q.hostPictures = {{.width = 1024, .height = 1024}};` after `q.shaders = looks::shaders;`. In your loop set the same field before creating the Pipeline. Then call `pipeline->paint` with the part that changed, between two frames. Remove the field to give the memory back.

### Read and paint

Reserve up to two pictures beside your shader. They start as zeros.

In TypeScript use `createRenderer({ canvas, shaders: './shaders.json', pictures: [{ width: 1024, height: 1024 }] })` and paint with `renderer.paint(0, pixels, { x, y, width, height })`.

```cpp
quality.shaders = {"snow"};
quality.hostPictures = {{.width = 1024, .height = 1024}}; // Four bytes a texel, or .format = gpu::Picture::r8 for one.
```

Read them in `materialSurface` or `materialColor` as `hostPicture0` and `hostPicture1`. You decide what the numbers mean and where the picture lies. This one covers 40 metres of ground:

```hlsl
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float2 uv = saturate(i.position.xz / 40. + .5);
    float pressed = hostPicture0.Sample(wrap, uv).r;
    s.color = lerp(s.color, float3(.35, .4, .5), pressed);
    s.roughness = lerp(s.roughness, .35, pressed);
}
```

Paint any part of it between two frames, as often as you like:

```cpp
pipeline->paint(0, {.x = 300, .y = 512, .width = 48, .height = 48}, pixels); // Rows from the first, tightly packed.
```

The next frame shows it. A byte of 0 to 255 arrives in the shader as 0 to 1, without a colour curve. A picture of one byte a texel has red alone.

### Paint out of a larger array

Most games keep the whole picture and change a part. Pass the first byte of that part and the texels from one row to the next:

```cpp
const auto first = std::size_t(y) * 1024 + x; // Picture::r8, so a texel is a byte.
pipeline->paint(0, {x, y, 48, 48}, std::span(ground).subspan(first), 1024);
```

The [recipe](recipes/leave-marks.md) lets the robot of a new game leave a trail.

### Change it smoothly

A mark that is painted at once pops in. Paint it a little stronger in each frame, or paint the time at which it starts and let the shader fade it in with `parameters`.

## Cost

Painting copies the part you give. On the processor a part of 64 × 64 texels takes about 0.01 ms in the frame and a whole picture of 1024 × 1024 about 0.3. A frame without new paint does no work. The shader pays one texture read. A picture of 1024 × 1024 takes 4 MB on the graphics card, or 1 MB as `Picture::r8`, and on Direct3D 12 as much again in memory. Without `hostPictures` nothing changes. [Measured times](progress.md#paint-pictures-that-surfaces-read).

## Limits

- **Your own surface shaders only.** Stock surfaces, the [terrain layers](terrain.md#layers) and `materialVertex` cannot read them. To paint on stock terrain use [`paintTerrainLayers`](terrain.md#layers).
- **Two pictures, 8192 texels a side.** Put several things in the four channels. For a large world move the picture along with the player: `wrap` repeats it, so only the edge that comes into view needs new paint.
- **One level.** Far away, where many texels fall on a pixel, fine detail can shimmer. Give a texel at least the size of a pixel in your usual view.
- **Seen from one side.** A picture laid over the ground from above stretches on walls. Use the second one, or `i.uv`, for those.
- **Cached shadows do not follow it.** To cut holes with a picture, also change a number in `Material::parameters` when you paint. That draws the shadow again.
- **A new `Pipeline` starts with zeros.** Keep your array and paint it whole after a rebuild, for example after a change of quality.

It works the same on Direct3D 12 and WebGPU, with every option that surface shaders allow.

## When it fails

| Message | What to do |
| --- | --- |
| "Host shader ... reads hostPicture0. List 1 picture" | Add it to `Quality::hostPictures`, or remove it from the shader |
| "Quality::hostPictures requires Quality::shaders" | Name the shader that reads them |
| "Pipeline::paint rectangle ... lies outside picture 0" | Cut the mark at the edge of the picture before you paint |
| "Pipeline::paint got ... bytes for a rectangle that takes ..." | Give 4 bytes a texel, or 1 for `Picture::r8` |
| "Paint pictures between frames" | Call it before the frame starts, not from the draw policy |

- **The browser says "textureSample must only be called from uniform control flow".** Inside an `if`, read with `hostPicture0.SampleLevel(wrap, uv, 0)`. The result is the same.
- **Nothing shows.** The picture covers another place. Return `hostPicture0.Sample(wrap, uv)` as the colour to see where it lies.
- **It shows upside down.** The first row lies at `uv.y = 0`.
- **A mark at one edge also shows at the other.** `wrap` repeats the picture and filters across its edges. Leave the outer texels empty.

[How it works](engineering/how-it-works.md#painted-pictures)
