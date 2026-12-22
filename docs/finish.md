# Grade a frame and inspect highlights

Bright lights spread a soft glow, and a filmic curve, white balance, contrast and saturation set the final look of the frame. The bloom pyramid keeps the glow of small moving lights steady, and sharpening brings back fine detail. Diagnostic views show light, motion, depth, history, normals and texture detail.

## Use it

In the [model viewer](../examples/model-viewer/README.md), press **Y** to enable Studio. Rotate a glossy surface through the light, then stop. Press **F** to [compare the two tone curves](controls.md#compare-just-the-tone-curve) with temporal sampling unchanged. Press **B** to compare the local glow around a bright highlight. Press **I** repeatedly to inspect the image and return to normal display.

### Grade in C++

On an existing `engine::gpu::Pipeline`, start with the regular camera and light setup. Keep exposure fixed while you compare.

```cpp
engine::gpu::Effects effects{};
effects.finish.filmic = true;
effects.finish.temperature = .15f;
effects.finish.contrast = 1.08f;
effects.finish.saturation = 1.05f;
effects.finish.bloom = .12f;
pipeline.draw(view, lighting, effects);
```

Look for a warmer neutral surface, a smooth transition to white and a narrow glow. Set `effects.finish = {};` before the next draw to recover the original per-channel Reinhard and sRGB output. Rebuild the C++ application and staged Slang shaders together after updating the pipeline uniforms.

| `Finish` | Default | Accepted values and effect |
|---|---|---|
| `filmic` | false | Enable peak compression with gradual highlight desaturation |
| `temperature` | 0 | −1 to 1, cool to warm relative balance |
| `contrast` | 1 | 0.5 to 2, slope at 18% display-linear grey |
| `saturation` | 1 | 0 to 2, from grey to stronger colour within gamut |
| `bloom` | 0 | 0 to 1, glow strength. Zero turns bloom off with either filter |
| `bloomFilter` | `local` | `BloomFilter::local`, the original two-pixel glow, or `BloomFilter::pyramid`, which keeps small moving lights steady |
| `sharpen` | 0 | 0 to 1, contrast of fine detail. Needs `Quality::outputPass` |
| `debug` | 0 | Integer 0 to 8. Mode 8 requires the opt-in below. The model viewer exposes 0 to 7 |

Grading and debug modes 0 to 5 keep temporal history. Switching into, between or out of modes 6 and 7 resets it. Camera cuts and changes to exposure or scene lighting keep their usual reset rules.

### Bloom pyramid

Use the pyramid when bright things move: a lamp across the screen, a spark, a robot's eye. Its halo keeps the same brightness and shape at every sub-pixel position, and it leaves exposure metering and temporal history untouched. The [starter](../examples/starter/template/raster.hpp) uses it on Medium and High, and [District](../examples/district/main.cpp) uses it for its street.

```cpp
engine::gpu::Quality quality{.photometric = true, .outputPass = true};
quality.bloomPyramid = true; // Reserve it at creation. Stage engine_stage_bloom(game) in CMake.
engine::gpu::Pipeline pipeline(scene, config, quality);

effects.finish.bloom = .06f; // 0 to 1. The pyramid mixes in a quarter of this: 1.5% of the blurred light.
effects.finish.bloomFilter = engine::gpu::BloomFilter::pyramid;
pipeline.draw(view, lighting, effects);
```

Expect a soft, circular, wide halo instead of the two-pixel local glow, and a faint veil over the whole frame. Set `bloom = 0` to turn it off, or `bloomFilter = local` for the original glow with the same pipeline. Both, and default `Quality{}` and `Effects{}`, draw exactly what they drew before the pyramid existed.

- **Exposure.** The halo scales with exposure. A manual and an automatic exposure at the same gain give the same halo.
- **HDR.** With an HDR display the glow mixes in scene light before the HDR encoding.
- **Render targets.** A target gets its own pyramid when it uses the output pass.
- **Small lights.** A source at least one pixel across keeps a steady halo while it moves. A smaller one pulses, because the raster misses it at some positions. Draw it with the [filtered emitter](../engine/render/emitter.hpp), which spreads it over the pixels it touches, or make it at least a pixel across at the distance it is seen.

### Choose the pyramid's strength

Use 0.06 on Medium and High. Coming from the local filter, start at 0.4 times its strength: 0.15 becomes 0.06. Larger values lift the whole sky and brighten dark areas, because the pyramid spreads a little of every light over the whole frame. For a visible halo, make the source brighter rather than the bloom stronger. At 0.06, raise the material's emissive strength until the source is about 100 times as bright as its surroundings for a faint ring.

### Sharpen the picture

Temporal antialiasing and a lower render scale soften cloth, faces and stone joints. Sharpening raises the contrast of each pixel against its four neighbours. Edges that are already strong get less, so they gain no bright or dark rim.

```cpp
engine::gpu::Quality quality{.photometric = true, .outputPass = true};
engine::gpu::Pipeline pipeline(scene, config, quality);

effects.finish.sharpen = .5f; // 0 to 1. Zero turns it off.
pipeline.draw(view, lighting, effects);
```

**Sharpening is off by default** because it also raises grain. In `raster.hpp`, after the line that starts with `fx.finish =` in `frame`, add `fx.finish.sharpen = .5f;`. The starter already sets `q.outputPass = true;`. No shader needs staging. Set it to zero to stop.

Start at 0.5 and compare with 0 in motion. You can change it every frame without a cut. It works the same on both backends, with either exposure mode, in HDR and in a render target. Bloom and the HUD stay as they are.

### Diagnostic modes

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

**Normals.** For a raster `gpu::Pipeline`, set `effects.finish.debug = gpu::Finish::shadedNormals` and `view.sampling = render::Sampling::single`. The viewer switches automatically. It shows the normal after mapping, tangent handedness and face orientation, over black and without exposure, bloom or temporal filtering. Single-frame sampling works at 1× and 4× MSAA. Disable ray tracing, meters, recentring, footprint and joint filtering first.

**Texture detail.** Set `effects.finish.debug = gpu::Finish::albedoMip` under the same restrictions to inspect the base-colour map. It estimates the footprint before anisotropy, bias or sampler clamps. It cannot identify resident bytes or describe normal, emission or roughness maps.

Read both on fully covered, opaque interiors. At edges and on transparent surfaces the colour mixes samples or layers. Debug modes 1 to 8 show their view without bloom.

## Cost

- **Local glow.** A 5×5 filter around each pixel. Bloom of zero skips the neighbour reads. Four-sample rendering resolves each neighbour before extraction and can cost more.
- **Pyramid at creation.** Two compute programs. It needs `Quality::outputPass` and adds the output pass's linear image when nothing else needed it.
- **Pyramid memory.** Per view, two RGBA16F images per level from half the view size down, one for the coarsest: about 8.4 MB at 1672 × 941 and 4.9 MB at 1280 × 720. They are made on the first frame and again when the view size changes, which on D3D12 waits for the GPU. They are released with the view's linear image. [`targetStorage`](frame-stats.md#read-target-storage) counts neither.
- **Pyramid per frame.** Eleven dispatches and one more tent filter in the display pass. In one reading it cost less GPU time than the local filter.

- **Sharpening.** Four more reads per pixel and no memory of its own. In one reading on an RTX 4090 it added 0.01 ms at 2560 × 1440 and 0.03 ms at 3840 × 2160. It turns on the output pass's linear image when nothing else needed it.

## Limits

- **Experimental.** The forward `Device` keeps its own fixed output.
- **The local glow is two pixels wide.** It can flicker on undersampled moving highlights, and the atmospheric sky adds no bloom to it.
- **The pyramid has no threshold.** Everything glows in proportion to its light, the sky included, so the sky around a visible sun brightens. Dark pixels lift across the whole frame, not only next to bright areas. Black far from any light stays black.
- **No firefly filter.** Very bright single pixels glow fully. Temporal antialiasing is the place to tame them. Pixels brighter than 65504/6 in exposed light, such as a sun disk, lose some light to the bloom.
- **Sharpening adds no detail.** It also raises grain and stair steps that are already in the picture. Lower it when wet floors or thin wires shimmer.
- **Screen edges.** A light near the border loses the part of its halo beyond the edge, which moves the halo inward by up to a few pixels.
- **Lights smaller than a pixel still pulse.** Disable bloom to inspect source coverage.
- **Measurement.** Photometric measurement bypasses display processing in modes 0 to 5 and rejects modes 6 and 7.

## When it fails

- **A value is rejected.** Non-finite or out-of-range values throw `std::invalid_argument` before submission. Correct the setting and draw again.
- **A combination is refused.** These throw `std::invalid_argument` naming both settings: `bloomFilter = pyramid` without `Quality::bloomPyramid`, `Quality::bloomPyramid` without `Quality::outputPass`, the pyramid with `Finish::coverageBloom`, which belongs to the local filter, and the pyramid with `Effects::measurement`, which bypasses the output pass. The last two are refused only while the pyramid is on: with `bloom = 0` or a debug mode they are allowed.
- **Sharpening is refused.** `sharpen` above zero throws `std::invalid_argument` without `Quality::outputPass` or together with `Effects::measurement`. Set the first at creation, or set `sharpen = 0` while you measure. A debug mode ignores it.
- **Dark areas look washed out.** Lower `bloom` toward 0.06.
- **Modes 2 to 4 show black or navy.** Those pixels have no usable geometry motion, including some mixed 4× sample boundaries. They appear black in mode 2 and navy in modes 3 and 4.
- **A masked surface stays cyan in mode 7.** The optional `Quality::sampleCutouts` path gathers albedo at level zero. Ordinary viewer masks use the footprint estimate even at 4×.
- **Turn it off.** Set `effects.finish = {};` for the original output, or `bloom = 0` for no glow.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#finish-89) · [How it works](engineering/how-it-works.md#bloom-and-colour)
