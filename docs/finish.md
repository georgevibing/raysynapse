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
| `bloom` | 0 | 0 to 1, local glow strength |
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

The [display shader](../engine/device/shaders/display.slang) applies white balance, tone mapping, contrast, saturation and a single sRGB conversion for SDR. The filmic curve maps peak `p` to `p(p + 0.15) / (p² + 0.7p + 0.25)`. Above unity, it gradually removes up to half of the highlight chroma. Contrast preserves black, the grey pivot and white. A common chroma scale keeps all channels in gamut without clipping them individually.
