# The Last Coal · Scanned surfaces

The [brazier mesh](../construction.md) supplies the contours, paving joints and billet splits. Two [ambientCG](https://ambientcg.com/) surface photogrammetry sets supply the dry surface detail. Both were published by [Lennart Demes](https://docs.ambientcg.com/legal/) under [CC0 1.0](https://docs.ambientcg.com/license/). The [source register](sources.json) lists the original and resolved download URLs, retrieval date and SHA-256 digests of the ZIPs, ten PNG inputs and the [finished pack](coal.bin).

- [Rock 043 S](https://ambientcg.com/view?id=Rock043S) covers approximately 0.9 × 0.9 m. The single rock face keeps the grain independent of the joints between the modelled stones. Inspect the pale patches and fissures where a stone meets the water.
- [Bark 014](https://ambientcg.com/view?id=Bark014) covers approximately 1.2 × 1.2 m. The furrows of the fir bark run along V. Follow them along the billet towards the cut end. The source shows intact bark. Wetness, charring and emitted light are separate scene treatments.

## Read the pack

Both players can upload the same 5,592,400 bytes directly. Each plane is ten square RGBA8 images in order from 512 × 512 through 1 × 1, tightly packed with no header, row padding or alignment gaps. Each chain occupies 1,398,100 bytes. Use a repeating sampler. Convert only the RGB of plane A from sRGB to linear. Its alpha carries perceptual roughness. Plane B carries DirectX tangent-space normal X and Y in RG, normalised displacement in B and ambient occlusion in A. Remap RG from [0, 1] to [−1, 1] and reconstruct positive Z. Height has no calibrated depth in metres.

| Plane | Byte offset | First RGBA texel | Final 1 × 1 |
| --- | ---: | --- | --- |
| Stone A | 0 | 102, 102, 100, 168 | 148, 145, 136, 165 |
| Stone B | 1,398,100 | 90, 139, 138, 248 | 128, 128, 156, 242 |
| Bark A | 2,796,200 | 135, 107, 82, 187 | 124, 104, 83, 160 |
| Bark B | 4,194,300 | 121, 158, 167, 237 | 127, 128, 157, 233 |

Measured ranges at 512 × 512 in unsigned bytes are below. The bark height range is narrower than the stone height range.

| Material | Encoded X | Encoded Y | Height | Roughness | Occlusion |
| --- | ---: | ---: | ---: | ---: | ---: |
| Stone | 3–252 | 6–252 | 3–254 | 65–244 | 53–255 |
| Bark | 43–229 | 41–231 | 110–213 | 88–233 | 82–255 |

## Verify or rebuild

The example ships the pack. Check its digest, layout, normal reconstruction and orientation against the height gradient offline from the repository root with Node 24.

~~~sh
node --test examples/last-coal/surfaces/surfaces.test.mjs
~~~

For a source comparison install the pinned `pngjs` dependency with `pnpm install --frozen-lockfile`. Download the [stone ZIP](https://ambientcg.com/get?file=Rock043S_1K-PNG.zip) and [bark ZIP](https://ambientcg.com/get?file=Bark014_1K-PNG.zip) into `out/coal-surface-sources/`, retaining their original names. The [builder](build.mjs) reads individual PNGs with Windows `tar.exe` or `unzip` on Linux and macOS. Run

~~~sh
node examples/last-coal/surfaces/build.mjs out/coal-surface-sources --check
~~~

The builder verifies the original bytes before decoding. It uses the [asset compiler's filters](../../../raysynapse/assets/textures.mjs) to reduce opaque colour in linear light and average normal vectors, squared roughness, height and occlusion from 1024 × 1024. It renormalises normals and takes the square root of the mean squared roughness at each output level. The check compares all output bytes with the committed pack.

Replace `--check` with a fresh file path such as `out/coal-candidate.bin` to write a separate copy. An existing file is never overwritten. If a provider updates an archive, use the recorded version to reproduce this build. Keep the checked-in pack until a replacement has its own source hashes and review.
