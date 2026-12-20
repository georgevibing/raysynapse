# Grade a frame and inspect highlights

**Experimental** · [Hardware pipeline](../engine/device/README.md) · [Acceptance tests](qualification.md#image-checks)

In the [model viewer](../examples/model-viewer/README.md), press **Y** to enable Studio. Rotate a glossy surface through the light, then stop. Press **F** to [compare the two tone curves](controls.md#compare-just-the-tone-curve) with temporal sampling unchanged. Press **B** to compare the local glow around a bright highlight. Press **I** repeatedly to inspect the image and return to normal display. These controls affect the viewer session.

## Use the same controls in C++

On an existing `engine::gpu::Pipeline`, start with the regular camera and light setup. Keep exposure fixed for this comparison.

```cpp
engine::gpu::Effects effects{};
effects.finish.filmic = true;
effects.finish.temperature = .15f;
effects.finish.contrast = 1.08f;
effects.finish.saturation = 1.05f;
effects.finish.bloom = .12f;
pipeline.draw(view, lighting, effects);
```

Look for a warmer neutral surface, a smooth transition to white and a narrow glow. Set `effects.finish = {};` before the next draw to recover the original per-channel Reinhard and sRGB output. The single-pass forward `Device` keeps its own fixed output. Rebuild the C++ application and staged Slang shaders together after updating the pipeline uniforms.

| Field | Default | Accepted values and effect |
|---|---|---|
| `filmic` | false | Enable peak compression with gradual highlight desaturation |
| `temperature` | 0 | −1 to 1, cool to warm relative balance |
| `contrast` | 1 | 0.5 to 2, slope at 18% display-linear grey |
| `saturation` | 1 | 0 to 2, from grey to stronger colour within gamut |
| `bloom` | 0 | 0 to 1, glow strength. Zero turns bloom off with either filter |
| `bloomFilter` | `local` | `BloomFilter::local`, the original glow, or `BloomFilter::pyramid`, which keeps small moving lights steady. See [Bloom pyramid](#bloom-pyramid) |
| `debug` | 0 | Integer 0 to 8. Mode 8 requires the opt-in below. The model viewer exposes 0 to 7. |

Nonfinite or out-of-range values throw `std::invalid_argument` before submission. Correct the setting and draw again. Grading and modes 0–5 preserve temporal history. Switching into, between or out of modes 6 and 7 resets history. Camera cuts and changes to exposure or scene lighting retain their usual reset rules. Photometric measurement bypasses display processing in modes 0–5 and rejects modes 6 and 7.

## Diagnostic modes

| `debug` | What to look for |
|---|---|
| 0 | Regular display |
| 1 | Exposed linear luminance over −6 to +6 stops relative to unity. Black at zero, blue through green and yellow to red, white at 64 or above |
| 2 | Reprojection in pixels. Red and green encode horizontal and vertical displacement over ±16 px. Blue shows speed up to 16 px |
| 3 | View depth in metres. Logarithmic grey fades from white at the eye to black at 1,023 m |
| 4 | History contribution. Red means zero weight. Amber to green shows increasing reuse. Check a static light and moving camera before testing a cut |
| 5 | HDR headroom before grading. Yellow, orange and magenta begin at peak RGB values of 1, 4 and 16. Bright colours can still retain detail after tone mapping |
| 6 | [Shaded world normals](controls.md#check-a-shading-normal). Red, green and blue encode X, Y and Z from −1 to +1. A face pointing along +Z gives approximately (128, 128, 255) |
| 7 | [Albedo mip estimate](controls.md#check-texture-detail). Cyan 0, green 2, yellow 4, red 6, magenta 8+. Grey means one level |
| 8 | [Camera layers](night-shift.md#find-overlapping-geometry) after cutouts and before depth rejection, including transparent surfaces. Counts saturate at 64. Requires [Quality::layerInspection](../engine/device/README.md#inspect-raster-layers) with single-frame raster. |

For a raster `gpu::Pipeline`, set `effects.finish.debug = gpu::Finish::shadedNormals` and `view.sampling = render::Sampling::single`. The viewer switches automatically. This reads the normal after mapping, tangent handedness and face orientation. The result goes straight to the display over black, without exposure, bloom or temporal filtering. Single-frame sampling works at 1× and 4× MSAA. At edges and on transparent surfaces, the displayed colour mixes samples or layers. Read individual normals only on fully covered, opaque interiors. Disable ray tracing, meters, recentring, footprint and joint filtering before using this mode.

Set `effects.finish.debug = gpu::Finish::albedoMip` under the same restrictions to inspect the base-colour map. The shader takes the longer of the two screen derivatives of UV in texels, computes its base-two logarithm and clamps to the bound mip range. This estimates the footprint before anisotropy, bias or sampler clamps. It cannot identify resident bytes or describe normal, emission or roughness maps. The optional `Quality::sampleCutouts` path gathers albedo at level zero, so a masked surface with a chain stays cyan there. Ordinary viewer masks use the footprint estimate even at 4×. Read opaque interiors away from blended edges.

Pixels without usable geometry motion, including some mixed 4× sample boundaries, appear black in mode 2 and navy in modes 3 and 4.

## How the image is formed

The [resolve shader](../engine/device/shaders/resolve.slang) keeps the temporal buffer in linear units. Local bloom uses exposed scene values from the current frame before temporal filtering. It extracts bright energy per pixel with a soft knee from 0.5 to 1.5 and a smooth ceiling of 8. A 5×5 filter uses weights `[1, 4, 6, 4, 1] / 16` along each axis and mirrored edges. The filtered contribution is scaled by `0.25 × bloom` and added to the resolved colour. Setting bloom to zero skips the neighbour reads.

This is a two-pixel local glow. The separately integrated atmospheric sky contributes no bloom. The filter can still flicker on undersampled moving highlights. Four-sample rendering resolves each neighbour before extraction and can cost more. Wider glare and motion stability remain open checks.

## Bloom pyramid

Use the pyramid when bright things move: a lamp across the screen, a spark, a robot's eye. Its halo keeps the same brightness and shape at every sub-pixel position, it conserves light, and it leaves exposure metering and temporal history untouched. The [starter](../examples/starter/template/raster.hpp) uses it on Medium and High, and [District](../examples/district/main.cpp) uses it for its street.

```cpp
engine::gpu::Quality quality{.photometric = true, .outputPass = true};
quality.bloomPyramid = true; // Reserve it at creation. Stage engine_stage_bloom(game) in CMake.
engine::gpu::Pipeline pipeline(scene, config, quality);

effects.finish.bloom = .06f; // 0 to 1. The pyramid mixes in a quarter of this: 1.5% of the blurred light.
effects.finish.bloomFilter = engine::gpu::BloomFilter::pyramid;
pipeline.draw(view, lighting, effects);
```

Expect a soft, round, wide halo instead of the two-pixel local glow, and a faint veil over the whole frame (see [strength](#choose-the-pyramids-strength)). Set `bloom = 0` to turn it off, or `bloomFilter = local` for the original glow with the same pipeline. Both give the image they gave before the pyramid existed, byte for byte. Raw `Quality{}` and `Effects{}` draw what they always drew.

**What it does.** The output pass reads the exposed linear image (RGBA16F, before tone mapping and HDR encoding). A compute pass halves it with a 13-tap filter, five overlapping 4×4 boxes weighted ½ and ⅛ each, into up to six levels. The coarsest has a short side of 4 to 8 texels on small views and more on large ones: 12 at 1280×720, 15 at 1672×941. Each downsample tap is held below 65504/6, so the sum of six levels stays finite in RGBA16F; only pixels brighter than that, such as a sun disk, lose light to the bloom. A second pass walks back up, adding a 3×3 tent of each coarser level to the level below. The display pass reads the sum with one more tent and divides by the number of levels, so the blur has unit gain. It replaces `0.25 × bloom` of the pixel with the blur: `lerp(scene, blur, 0.25 × bloom)`. There is no threshold: everything glows in proportion to its light, as in a lens, the sky included. With the sun in view the sky round it brightens: in `kit-check --bloom` at `bloom = 0.5` the green channel rose by a mean of 7.4 codes over the frame. Edges are mirrored. This is the design of [Jimenez 2014, Next Generation Post Processing in Call of Duty: Advanced Warfare](https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare/), with the 13-tap downsample and 3×3 tent upsample that [Filament](https://github.com/google/filament/blob/main/filament/src/materials/bloom/bloomDownsample.mat) ships ([upsample](https://github.com/google/filament/blob/main/filament/src/materials/bloom/bloomUpsample.mat)).

**Exposure, HDR and history.** The blur runs on exposed light, so the halo scales with exposure and a manual and an automatic exposure at the same gain give the same halo. Automatic exposure meters the image before bloom, and the temporal history is written before bloom, so bloom never feeds back into either. With an HDR display the mix happens in scene light before the HDR encoding. A render target gets its own pyramid when it uses the output pass.

**Which sources stay steady.** The pyramid keeps whatever light the rasterizer gives it. A source at least one pixel across keeps its halo within 1% while it moves (1.4% for a 2 pixel square at 4×). A smaller source is missed by the samples at some positions and pulses however it is filtered: a 0.375 pixel square varies by 167% at 1× and 180% at 4×, a 0.5 pixel square by 100% and 108%, a 0.75 pixel square by 100% and 37%. For a light smaller than a pixel, draw it with the [filtered emitter](../engine/render/emitter.hpp), which spreads it over the pixels it touches: a sphere 0.4 pixels across drawn that way kept its halo within 1.75% at 1× and 4×. Or make the light at least a pixel across at the distance it is seen. Switching between the profiles of `Quality::alternateRaster` (1× and 4×) during a pan kept the halo within 0.61%.

**Cost.** Two compute programs at pipeline creation. Per view, two RGBA16F images per level from half the view size down, one for the coarsest: about 8.4 MB at 1672×941 and 4.9 MB at 1280×720, made on the first frame and again when the view size changes (on D3D12 this waits for the GPU). They are released with the view's linear image. [`targetStorage`](frame-stats.md#read-target-storage) counts neither. Each frame runs eleven dispatches and one more tent in the display pass. In one indicative reading on the RTX 4090 at 1672×941 with 4× samples, grading with the pyramid added 0.06 ms GPU p95 over the plain resolve, including the switch to the output pass, against 0.21 ms for the local filter. The pyramid needs `Quality::outputPass` and adds the linear image when nothing else needed it.

**Refused combinations** throw `std::invalid_argument` naming both settings: `bloomFilter = pyramid` without `Quality::bloomPyramid`; `Quality::bloomPyramid` without `Quality::outputPass`; the pyramid with `Finish::coverageBloom`, which belongs to the local filter; the pyramid with `Effects::measurement`, which bypasses the output pass. The last two are refused only while the pyramid is on: with `bloom = 0` or a debug mode they are allowed. Debug modes 1 to 8 show their diagnostic without bloom.

**Limits.** Firefly suppression (the Karis average of Jimenez 2014 on the first downsample) is not applied: at full strength it made a moving point pulse by 13%. Very bright single pixels therefore glow fully; temporal antialiasing is the place to tame them. A light near the border loses the part of its halo beyond the edge to the mirror, which moves the halo inward by up to a few pixels. Dark pixels lift across the whole frame, not only next to bright areas; see [strength](#choose-the-pyramids-strength). Black far from any light stays black. Tests: `kit-check --bloom` and the [schema-3 probe](finish-oracle.md#schema-3-the-bloom-pyramid).

### Choose the pyramid's strength

The pyramid spreads a little of every light over the whole frame, as glare does in a lens. Near-black pixels rise even far from the brightest areas. Measured on D3D12 against the same frame without bloom, counting pixels whose brightest channel is below code 40:

| `bloom` | Starter High, frame 50 | District, frame 150 | Whole-frame mean change |
|---|---|---|---|
| 0.15 | +4.4 codes mean, 12 largest | +4.3 mean, 18 largest | +0.07 and +0.49 codes |
| 0.06 | +1.8 mean, 5 largest | +1.8 mean, 8 largest | +0.04 and +0.20 codes |

The starter's Medium and High and District ship 0.06. Coming from the local filter, start at 0.4 times its strength (0.15 becomes 0.06): the lift scales with strength. At either strength the cyan eyes and antennas of the starter and District show no ring of their own in zoomed captures. They are only a little brighter than their surroundings, so what bloom adds there is the veil. For a visible halo make the source brighter, not the bloom stronger. The halo grows with the source's excess over its surroundings: at 0.06 a 2 pixel source 10 times as bright as a mid-grey surface around it adds no code at all, and one 100 times as bright adds a faint ring of 1 to 2 codes. Raise the material's emissive strength until the source is about 100 times its surroundings for a faint ring at the shipped strength. A weaker pyramid has a smaller halo, and 8-bit rounding does not shrink with it, so its frame-to-frame change is a larger share: in the starter's first 60 frames the largest step of the whole-frame halo was 7.8% at 0.06 against 3.2% at 0.15, about the same size in display light (9.8 and 9.7 units). Around the emitters it was 15.2% against 9.5% (1.4 and 2.0 units).

The [display shader](../engine/device/shaders/display.slang) applies white balance, tone mapping, contrast, saturation and a single sRGB conversion for SDR. The filmic curve maps peak `p` to `p(p + 0.15) / (p² + 0.7p + 0.25)`. Above unity, it gradually removes up to half of the highlight chroma. Contrast preserves black, the grey pivot and white. A common chroma scale keeps all channels in gamut without clipping them individually.
