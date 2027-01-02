# Local GLB Compatibility Report

The browser model viewer packs local `.glb` files on the client via [pack-glb.mjs](../../examples/model-viewer/web/pack-glb.mjs) and builds a bounded compatibility report via [import-report.mjs](../../examples/model-viewer/web/import-report.mjs). All inspection stays local in memory with zero network access and zero pixel decoding during preflight.

In the source viewer, drop a self-contained GLB and expand **Import report** below the asset name. The report starts with **In a game**, the lines the [shared model import](../../examples/model-viewer/README.md#check-a-model-for-a-game) prints for the same file. That import plays clips, reads Draco, Meshopt, WebP and KTX2 and keeps glow patterns. See the [automated glTF 2.0 import support matrix](../import-support.md) for the exact fixture-verified table shared by the viewer and the game. The rest of the report describes the quicker still preview on this page. Check warnings before deciding to use the result. Save the JSON to keep the file summary and any load error together. Fix the export and try the same file again. Choosing the built-in example clears the report. The report is a metadata estimate. Packing and device upload can still fail.

For foliage, use `MASK` and start with `alphaCutoff` set to 0.5. If the leaf vanishes, check the exported base colour alpha and the threshold. A cutoff above one is legal and hides the entire surface. Use a boolean for `doubleSided` to show both sides. A name such as `CUTOUT` is not a supported alpha mode.

## Keep the right UV map

A mesh can have a lightmap on its first UV set and the printed design on its second. In Blender, add a **UV Map** node to the material and choose the map with the design. Feed that node into the **Vector** input of each image texture used by the material. Use the same UV map for the **Normal Map** node. Export the GLB with normals and tangents.

Open it in the viewer. Check an asymmetric detail such as lettering. The import report can warn about unused UV sets. The [mesh](../../raysynapse/assets/README.md#compile-a-static-gltf-scene) and [rig](../playback.md) compilers now keep the material’s common set even when it is `TEXCOORD_1`. The output still has one UV pair per vertex.

If colour, normal or packed surface maps select different UV sets, bake them onto one common layout in Blender. Include occlusion in the red channel of the metallic-roughness map and select that same set. Bake any mapping transforms before ordinary compilation. [See the matched ticket and rejected export](../progress.md#keep-the-selected-uv-set).

## Import a JPEG from Blender

For an opaque colour photo, keep Blender’s image setting on **Automatic**. Export a GLB. Open it in the viewer for a static preview, then [pack the mesh](../../raysynapse/assets/README.md#compile-a-static-gltf-scene) or [compile the rig](../playback.md) for movement. The compilers decode JPEG before generating mip levels. The original lossy compression remains visible. Keep masks, normal and roughness maps as PNG.

If conversion reports a truncated image or an oversized working set, re-export the source within 16,384 pixels per side and 16,777,216 total pixels. For browser preview use at most 4096 × 4096. Check the [tested scope](../progress.md#compile-blender-jpeg-maps).

## Import KTX2 textures and read texture costs

Self-contained GLBs using `KHR_texture_basisu` (KTX2 with Basis ETC1S or UASTC) — including files that declare `KHR_texture_basisu` in `extensionsRequired` without a PNG or JPEG fallback — import directly in both the browser viewer and the CLI compilers (`raysynapse/assets/compile.mjs`, `raysynapse/animation/compile.mjs` and `raysynapse/animation/model.mjs`). No extra CLI argument is needed; the pinned Basis Universal `v1_50_0_2` Wasm transcoder is staged with the browser viewer (`basis_transcoder.js` / `basis_transcoder.wasm`) and cached offline under `out/tools/basis-1.50.0.2/` (verified by SHA-256).

Both the browser **Import report** and the game model importer print a shared **Textures** cost block listing each texture's dimensions, mip count, source format (`png`, `jpeg`, `webp`, `ktx2 (etc1s)` or `ktx2 (uastc)`), stored format(s), stored bytes and estimated GPU bytes on BC7, ASTC 4×4 and uncompressed devices, followed by totals:

```text
Textures (1):
  albedo (256x256, 9 mips): source=ktx2 (uastc), stored=uastcsrgb (85.4 KiB), GPU BC=85.4 KiB, ASTC=85.4 KiB, uncompressed=341.3 KiB
  Total: stored=85.4 KiB, GPU BC=85.4 KiB, ASTC=85.4 KiB, uncompressed=341.3 KiB
```

## Keep a fallback texture

For static workflows that want to avoid any compressed decoder, or for surface filtering (`--surface-filtering`), export an embedded PNG or JPEG in the glTF texture’s core `source` alongside any optional WebP or KTX2 alternative. With an optional alternative and no explicit `basisDirectory`, the ordinary static compiler uses the core image. Passing an explicit legacy `basisDirectory` still transcodes KTX2 directly to BC7; pass `--basis` to `raysynapse/materials/from-gltf.mjs` to preserve the same image IDs.

```sh
node raysynapse/assets/compile.mjs models/plate.glb out/plate.pack
node raysynapse/materials/from-gltf.mjs models/plate.glb out/plate.materials.json rail plate --png
```

The `--png` switch selects the core image even if it is JPEG. For surface filtering, export ordinary PNG or JPEG maps without compression extensions.

## Check several exports

Before packing, check the exact files you intend to use. From a source checkout with Node 24, pass local GLBs one at a time on the same command line.

```sh
node examples/model-viewer/batch-report.mjs --strict models/door.glb models/key.glb
```

For a known example, [export the Night Line ticket](../../examples/night-line/README.md#bend-the-ticket) and try `out/ticket/arc/ticket.glb` alone. Look under `files[0].report.features.approximated`. The static viewer warns about animation, skinning and morphs. For motion, use the rig compiler in the ticket walkthrough. For a static preview, export a baked copy and check it again.

The [batch tool](../../examples/model-viewer/batch-report.mjs) writes JSON to standard output. Use the ordinal and SHA-256 to distinguish identical basenames. Read the exit status before accepting an export.

| Exit | Meaning |
| --- | --- |
| 0 | All inputs passed metadata checks. Without `--strict`, warnings are allowed. |
| 1 | Check the arguments with `--help`. |
| 2 | Strict mode found warnings and no rejections. |
| 3 | At least one rejection. Inspect that file's error or fix. |

Use stable local files. URLs, network paths, links, parent traversal and directory walks are unsupported. Limits are 128 files, 32 MiB each and 128 MiB of inspected input. A 2 MiB response limit can shorten reports. Rerun a file alone if `reportTruncated` is set. The tool uses basenames, but metadata inside the file can contain sensitive text. Review it before sharing. Check decoded textures and the packed model separately.

## Check a normal map

Export a panel with a mirrored UV island from Blender. Include the normal map and export tangents where available. [Check the GLB](#check-several-exports), drop it into the browser viewer and press **Space** to sweep the light. Check both sides of the seam. If one side looks flat or inverted, verify the UV map and tangent space used for the bake.

Without supplied tangents the viewer separates shared vertices at mirrored UV boundaries when it generates a normal map basis. An exported tangent takes precedence. The split can increase the packed vertex count above the metadata estimate. If the packed model exceeds the limit, split the mesh into smaller exports. For exact agreement with a particular baker, supply its tangents.

Check the material name in the report before editing the mesh. The viewer stores normal scale from 0 to 8. A scale of 12 gives a warning and draws at 8. A negative scale blocks import. Occlusion strength, base color, roughness and metallic factors clamp to 0–1 with a warning. Emission after the strength multiplier caps at 65,504 per channel. Fix malformed numbers or color arrays in the exporter and rerun the report. An invalid replacement leaves the previous model available.

## Keep the lettering on a glowing sign

A single material with an `emissiveTexture` can turn an OPEN sign into a solid bright panel in the browser preview. The browser report flags `material.emissive_texture`, and its **In a game** lines say what the [shared model import](../../raysynapse/animation/README.md#import-a-model-for-play) does instead. That import keeps the pattern and glows in one colour, so a sign with a single lettering colour needs no conversion. The steps below are for a sign with several colours, or for `raysynapse/assets/compile.mjs`, which warns and keeps uniform emission. Stop before replacing a good pack if strict preflight exits 2.

For flat pixel artwork, make a standalone panel with one material per colour. From the repository root with Node 24 and the pinned dependencies, choose a new output name.

```sh
pnpm install --frozen-lockfile
node examples/model-viewer/light-panel.mjs --example open.glb --strength 4
node examples/model-viewer/batch-report.mjs --strict open.glb
node raysynapse/assets/compile.mjs open.glb out/open.pack
```

Drop `open.glb` in the source browser viewer or open `out/viewer/player/model-viewer.exe out/open.pack` on Windows. The source has warm lettering, a cyan outline and zero emission between them. The face points along +Z, with the origin at the bottom centre. Replace `--example` with `sign.png` and add `--width 1.5` for a 1.5 m panel. Use a separate output file. Reapply the sign transform in your scene.

The [converter](../../examples/model-viewer/light-panel.mjs) reads an opaque non-interlaced 8-bit PNG as sRGB (2 MiB, 512 × 512 maximum). Flatten layers and convert the profile to sRGB first. Use up to 32 solid colours and 4096 merged rectangles. If the tool rejects noisy edges, export the original flat design without dithering. Width is 0.01–100 m and linear strength is 0–1000. Both default to 1. This creates a new mesh with black base colour. There is no texture filtering or light source. Keep the original file for gradients, animation, tint, curved surfaces and distant mipmapped signs.

## Try the Meridian plate

Make two tangent controls and a framed copy of the same railway sign with Blender 5.1. Use a new output directory. The [Blender script](../../examples/model-viewer/meridian.py) creates an editable `Meridian.blend`, a wave normal map and three self-contained models. The right half of the brass pattern mirrors the left.

```sh
blender -b --factory-startup --python-exit-code 1 --python examples/model-viewer/meridian.py -- out/meridian
node examples/model-viewer/batch-report.mjs --strict out/meridian/authored.glb out/meridian/generated.glb
```

Open [the viewer](../../examples/model-viewer/README.md#browser-webgpu), drop **authored.glb** and set the light to 120°. Look at the raised bands above and below the numbers. Drop **generated.glb** and restore the same angle. The highlights should stay on the same ridges. Sweep with **Space** and watch both halves. Blender supplies the first file’s tangents. The viewer generates them for the second using the glTF normal map convention. Leave the green channel as exported.

For the offline path, [build the Windows viewer](../../examples/model-viewer/README.md#windows-d3d12) and run these commands from the repository root with its Node dependencies installed. Repeat with `generated` in both paths.

```sh
node raysynapse/assets/compile.mjs out/meridian/authored.glb out/meridian/authored.pack
out/viewer/player/model-viewer.exe out/meridian/authored.pack
```

Compare the two files **within each player**. The browser currently preserves more detail at glancing angles on this prop. If you previously saved a browser-generated pack with inverted relief, import the original GLB again. Keep your original Blender bake and exported tangents.

## Check a Blender camera

1. Export a self-contained glTF Binary with cameras enabled, below 32 MiB. Use a static perspective camera with zero lens shift. For a known input, [build the Meridian plate](#try-the-meridian-plate) and open `framed.glb`.
2. Drop the GLB in [Studio](https://raysynapse.com/studio/) or a [local source build](../../examples/model-viewer/README.md#browser-webgpu). The pinned alpha viewer opens in orbit only. Start in orbit. In **Controls → Camera**, choose **Use file camera**. Expect the slightly rolled close-up of the brass plate. Resize the window. The viewer keeps the whole authored frame, revealing more of the model on the longer axis.
3. Press backtick to fly from the shot. Press it again to return. The file lens controls the framing until **Return to orbit** restores your earlier inspection angle and Studio lens controls. **R** restores the starting orbit and light. For animated shots use a [stage take](../optics.md#stage-camera-takes).

The first usable static perspective camera in active-scene traversal order wins. The label shows its name and vertical field of view. If the file has no cameras, the button stays hidden. Orthographic, reflected, sheared or animated views can stay in orbit with an explanation. A missing projection, invalid reference or impossible near/far range produces `scene.invalid_camera`. The current model stays visible. Check the named node, fix the file and retry. The [glTF projection](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#camera) has no Blender shift or focus controls.

For your own web host, request camera metadata separately from geometry.

```js
import { packGlb } from './pack-glb.mjs'
const { bytes, camera, cameraHint } = await packGlb(await file.arrayBuffer(), { camera: true })
if (camera) console.log(camera.eye, camera.forward, camera.up, camera.yfov)
else console.log(cameraHint)
```

The pose uses world metres, local −Z forward and +Y up, including parent transforms and roll. The vertical field of view is in radians. A missing aspect uses the viewport. For an omitted far plane the viewer chooses a finite distance covering the model bounds. The binary pack still contains only the original scene data. The `scene.cameras_omitted` report counts active camera references excluded from that pack. Desktop pack loads keep the normal orbit view.

To replay the shot with Playwright, build the WebGPU viewer and set `VIEWER_PLAYWRIGHT` to an installed Playwright module if needed. Use a new directory for the captures.

```sh
node examples/model-viewer/review/file-camera.mjs --player out/viewer-web/player --file out/meridian/framed.glb --out out/camera-run
```

Compare the plate in `file.png`, `flight.png` and `return.png`. The framing should stay still as the controls change. Check that the portrait view shows the whole frame.

## UI wiring and API

Import helpers from either [import-report.mjs](../../examples/model-viewer/web/import-report.mjs) or [pack-glb.mjs](../../examples/model-viewer/web/pack-glb.mjs):

```js
import {
  packGlb,
  inspectGlb,
  buildImportReportFromError,
  formatImportSummary,
  formatImportReportText,
} from './pack-glb.mjs';
```

### Signatures

- `inspectGlb(input, options?) -> ImportReport`
  - Synchronously checks metadata without decoding image pixels. A clean result means the declared features look compatible. Packing still validates binary data, image payloads, memory use and transforms.
  - `input`: `ArrayBuffer | ArrayBufferView | null | undefined`.
  - `options`: `{ fileName?: string, fileBytes?: number, packWarnings?: string[], packError?: Error | string | null, packStats?: { vertices, triangles, materials } | null }`.
- `packGlb(arrayBuffer, options?) -> Promise<{ bytes, stats, warnings, report }>`
  - Packs a `.glb` to `SCENE001` and reuses the parsed container for the report. Call this directly for import. Running a separate preview first parses the file twice.
  - The returned triangle count includes each visible instance. A shared mesh normally stores its vertices once. Mirrored copies may need additional vertices. Use packed counts for final budgets.
  - On rejection, throws the validation `Error` with `err.report` attached. The browser never uploads a local asset or fetches a missing external image.
- `buildImportReportFromError(input, error, options?) -> ImportReport`
  - Convenience wrapper for UI `catch` blocks when an error occurs before or during packing.
- `formatImportSummary(report, options?) -> ImportSummary`
  - Returns `{ status, ok, badge, toastTone, headline, counts, lines, topFix, text }` bounded to `maxLines` (default `6`, cap `12`) and `2000` chars.
  - `status`: `'compatible' | 'compatible_with_warnings' | 'rejected'`.
  - `badge`: `'Ready' | 'Warnings' | 'Rejected'`; `toastTone`: `'info' | 'warn' | 'error'`.
- `formatImportReportText(report, options?) -> string`
  - Returns a bounded multi-line plain-text summary (cap `8000` chars) for inspector panels or clipboard copy.

### Minimal UI pattern

```js
try {
  const { bytes, stats, warnings, report } = await packGlb(buffer, { fileName: file.name });
  const summary = formatImportSummary(report);
  // Display summary.badge / summary.headline / summary.lines and load `bytes`.
} catch (err) {
  const report = err?.report ?? buildImportReportFromError(buffer, err, { fileName: file.name });
  const summary = formatImportSummary(report);
  // Keep the previous scene; show summary.headline and summary.topFix.
}
```

## Short Blender export tutorial

To export a `.glb` that loads cleanly in the RaySynapse browser viewer:

1. **Apply transforms and pose:** Select your meshes and run **Ctrl+A → All Transforms** (avoid zero-scale objects). If the model uses an Armature or Shape Keys and you want a posed preview rather than bind pose, duplicate the mesh and run **Object → Convert → Mesh**.
2. **[Choose the material’s UV map](#keep-the-right-uv-map).** All maps on one material need a common layout. Other materials can use different sets.
3. **Stick to Principled BSDF core sockets:** Connect **Base Color**, **Metallic**, **Roughness**, **Normal**, **Alpha**, and optional **Occlusion** (glTF Settings node). Avoid **Emission** image textures if you need exact color—use a uniform **Emission Color** + **Emission Strength** on a dedicated material slot instead.
4. **Export as uncompressed GLB:** Open **File → Export → glTF 2.0 (.glb/.gltf)** and set:
   - **Format:** `glTF Binary (.glb)`
   - **Include:** enable `Visible Objects` (or `Selected Objects`)
   - **Data → Mesh → Compression:** **unchecked** (Draco is rejected)
   - **Data → Material → Images:** `Automatic` or `JPEG` (do not export WebP or KTX2; keep each image `≤ 4096×4096`, `2048×2048` recommended)
5. **Check the file size:** Confirm the exported `.glb` is `≤ 32 MiB`, then drop it onto the viewer viewport.

## Blender & glTF 2.0 support table

| Feature | Status | Viewer behavior | Author fix |
| --- | --- | --- | --- |
| Binary `.glb` (`≤ 32 MiB`) | Supported | Packed locally to `SCENE001` | — |
| External `.gltf` / external URIs | Rejected | Previous scene preserved | Export as single self-contained `.glb` |
| Static triangle meshes (`TRIANGLES`, `STRIP`, `FAN`) | Supported | Indexed or flat-normal triangles | — |
| `POINTS` / `LINES` primitives | Approximated | Skipped (rejected if no triangles remain) | Convert curves/wireframes to triangle meshes |
| `KHR_mesh_quantization` | Supported | Decoded cleanly | — |
| `KHR_draco_mesh_compression` | Rejected | Import blocked | Uncheck **Mesh → Compression** in Blender |
| `EXT_meshopt_compression` | Rejected | Import blocked | Disable meshopt compression on export |
| Metallic-roughness PBR + `OPAQUE` / `MASK` / `BLEND` / `doubleSided` | Supported | Full PBR with mipmaps and ORM packing | — |
| `KHR_materials_emissive_strength` | Supported | Multiplies `emissiveFactor` | — |
| `emissiveTexture` | Approximated | Ignored; falls back to `emissiveFactor` | Split glowing parts by material or [convert a pixel sign](#keep-the-lettering-on-a-glowing-sign) |
| Transmission, volume, IOR, sheen, specular, anisotropy (`KHR_materials_*`) factors | Supported | Listed as "Material lobe (…)". Drawn at Cinematic with [`Quality::lobes`](../surfaces.md#glass-cloth-and-brushed-metal); other profiles draw the stock surface. Differences from the glTF definitions: sheen is divided by the larger of 1 and its albedo at the view and light angles, so it never adds energy; `ior` 0 draws as 5 and an `ior` above 5 is drawn as 5; `specularColorFactor` times F0 is capped at 1; the sheen terminator is softened (Estevez and Kulla). Other viewers can show these assets slightly differently | — |
| Transmission, sheen colour and roughness, specular, specular colour and anisotropy textures | Supported on the material's UV set and texture transform | Drawn at Cinematic. A map on another UV set or transform is listed as `material.lobe_texture` and its factor draws | Put the map on the base colour's UV set |
| `thicknessTexture`, and lobe textures on another UV set or with a texture transform | Approximated | `material.lobe_texture`; the factor draws without the map | Bake the map into the factor or split the material |
| Clearcoat, unlit (`KHR_materials_*`) | Approximated | Ignored; falls back to standard PBR | Tune Principled BSDF Base Color, Metallic, Roughness, Normal, Alpha |
| Embedded PNG / JPEG (`≤ 4096×4096`, `≤ 256 MiB` total mipmapped) | Supported | Decoded locally; ORM auto-packed | — |
| KTX2 (`KHR_texture_basisu`) / WebP (`EXT_texture_webp`) | Optional fallback only | An optional texture needs a valid PNG or JPEG in its core `source`. A required extension or missing fallback blocks import. | Export PNG or JPEG images in Blender |
| Single UV set + shared `KHR_texture_transform` | Supported | Baked into vertex UVs | — |
| Extra UV sets | Approximated | A warning identifies which set the primitive keeps, including a texture transform override | Check the selected mapping in Blender |
| Active camera | Approximated | Viewer supplies framing | Export geometry alone or set up a stage take |
| Different UV sets or transforms across Base Color / Normal / Metallic-Roughness | Rejected | Import blocked | Bake all material maps onto one UV set with matching transforms |
| `occlusionTexture` on different UV set or missing UV | Approximated | Optional AO skipped or UVs defaulted | Bake AO onto the primary UV set (or ORM red channel) |
| Invalid alpha mode, mask cutoff or double-sided flag | Rejected | Active material cannot be packed | Use `OPAQUE`, `MASK` or `BLEND`. For `MASK`, choose a finite nonnegative cutoff. Set `doubleSided` to true or false. |
| Invalid sampler on an active texture | Rejected | `texture.invalid_sampler` | Check the sampler index, record, wrap and filter values. Omit the sampler for defaults. |
| Non-default sampler wrap/filter (`CLAMP_TO_EDGE`, `NEAREST`) | Approximated | Rendered with `REPEAT` + trilinear mipmaps | Add UV padding or keep UVs in `[0, 1]` |
| Animations, skins (`JOINTS_0`/`WEIGHTS_0`), morph targets / shape keys | Approximated | Imports rest/bind pose (base mesh) | Apply Armature/Shape Keys (**Convert → Mesh**) for a posed static view |
| `EXT_mesh_gpu_instancing` | Approximated (rejected if required) | Instances ignored | Run **Ctrl+A → Make Instances Real** before export |
| `KHR_lights_punctual` | Approximated | Ignored; viewer uses its own key light | Adjust the viewer key light controls |

## Limits and recovery

- **Hard viewer budgets (`REPORT_LIMITS`):** `32 MiB` `.glb`, `16 MiB` JSON chunk, `65,536` nodes/draws, `16,384` materials, `4,096` textures, `2,000,000` vertices, `6,000,000` indices, `8,000,000` drawn triangles, `4096×4096` per image, `256 MiB` decoded mipmapped textures, `384 MiB` packed `SCENE001`, node hierarchy depth `512`.
- **Bounded inspection:** The viewer checks extension declarations independently of the display limit. It lists at most 64 names per extension category, 64 UV sets, 32 items per issue category and 16 fixes. Scene traversal uses a 16,384-entry scan budget and checks up to 1,024 primitives per mesh. A shortened report sets `report.truncated` and shows a warning. A required unsupported extension always blocks loading.
- **Recovery:** On any rejection, the viewer keeps the currently loaded scene. Apply the top author fix in `report.fixes` and drop the re-exported `.glb` again. See [examples/model-viewer/README.md](../../examples/model-viewer/README.md) and [build.md](../build.md) to run `node --test examples/model-viewer/import-report.test.mjs` and `node tools/lint.mjs`.
