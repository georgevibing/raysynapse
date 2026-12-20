# Check shaders and text on a GPU

A test host for [surface shaders](../../docs/shaders.md) and [HUD text](../../docs/text.md). It draws simple shapes, reads the frames back and compares them. It is not a game.

```sh
cmake -S examples/kit-check -B out/kit-check -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/kit-check
out/kit-check/player/kit-check.exe out/kit-check/shots --debug
node examples/kit-check/check.mjs out/kit-check/shots
```

Run these in a Visual Studio x64 developer shell with `slangc` on PATH. The output folder must be new. `--debug` turns on the Direct3D debug layer.

For WebGPU configure with `emcmake`, set `PLAYWRIGHT_PATH` to a Playwright package and run `node examples/kit-check/check.mjs --web out/kit-check-web/player out/kit-check-web/shots`.

`kit-check <new folder> --lobes [--debug]` and `node examples/kit-check/check.mjs --lobes <folder>` check [material lobes](../../docs/meshes.md#glass-cloth-and-brushed-metal). A row of spheres per lobe (stock, sheen, anisotropy, specular, thin glass, volume glass, every lobe) must match a CPU evaluation of the same lighting with `engine/render/lobes.hpp` within 3 SDR codes on average per sphere, and within 0.5 codes, at 1× and 4× samples, with shadow pages and sun cascades, into a render target, with the output pass, blended, with alpha cutouts, with a host shader loaded, with a 1 × 8 map for each lobe that changes halfway down every sphere (texels near the change are skipped), with automatic exposure held at gains of 0.5 and 2 on a first frame whose pre-exposure is the inverse gain, with HDR output at a headroom of 1 (which shows the SDR picture), and after the view is drawn with the bloom pyramid at two thirds of its size, at full size, with HDR on and with HDR off. The comparison skips grazing views (N·V below 0.3) and the band where the sun crosses the terminator (N·L from −0.05 to 0.2), so the sheen terminator softening is checked on the CPU only. A grey furnace must stay within 1.02 of the background. A glass slab must displace the lines behind it within 2 px of Snell's law and tint within 5% of Beer–Lambert. A thick glass globe must match its CPU mirror of the bounded screen offset within 3 codes, and keep the unrefracted pixel where its lookup lands on a nearer post. On a lit floor the shadow of each caster must be within 0.1 of `1 − transmission × (1 − metallic)` with the sun map, shadow pages and sun cascades, and full with lobes off. A lobed sphere with a moving host shader must draw the same bytes as without its lobes, and a glass pane in front of it must show its moved outline within 1 px. Each check has a control that must fail: the row with lobes off, a glowing sphere in the furnace, the slab without refraction and without absorption, the globe without the bound and seeing the post, shadows of glass as opaque and as absent, the host sphere drawn with stock lobes, the surface not moved, the transmission and specular maps and the two colour maps bound the wrong way round, the direction map with green flipped, and glass without the exposure gain at both gains. Ray tracing, sample cutouts, joint filtering and the forward Device must be refused naming `Quality::lobes`. In the browser use `--lobes --web <player folder> <new folder> <native folder>`.

`kit-check <new folder> --exposure [--debug]` and `node examples/kit-check/check.mjs --exposure <folder>` check [automatic exposure](../../docs/exposure.md) and [HDR output](../../docs/hdr-display.md) against CPU references. The temporal steps capture every frame: jittered history while the exposure adapts must end within 1 code RMS of a fresh run at the final gain, and so must every frame after a switch from automatic to manual and after turning on HDR in manual. It also checks bloom while adapting (within 1.5 codes RMS and 4 codes per pixel of a fixed exposure at the same gain), a render target's own exposure and a target swap, 4× samples, the atmosphere and that ray tracing is refused by name. In the browser use `--exposure --web <player folder> <new folder>`. `node examples/kit-check/check.mjs --agree <folder> <folder>` requires the two backends' readings to agree within 0.05 EV.

`kit-check <new folder> --bloom [--debug]` and `node examples/kit-check/check.mjs --bloom <folder>` check the [bloom pyramid](../../docs/finish.md#bloom-pyramid). A one-pixel emitter on black moves right by 1/8 pixel a frame for 32 frames, with no bloom, the local filter and the pyramid, at 1× and 4×, with and without the atmosphere, through manual and automatic exposure, HDR output and a render target. Each pyramid pan must keep its halo energy within 3% of its mean at every phase, leave black 400 pixels away at code 0 and show a halo. A flat card must stay within 1 code, automatic exposure must meter the same gain with and without the pyramid, and reserving the pyramid must leave the local and off frames byte for byte as without it. Squares of 0.375, 0.5, 0.75 and 2 pixels and a sphere drawn with `render::filterEmissiveSphere` are reported without a limit: the small squares pulse because the raster misses them. A pan that switches the `Quality::alternateRaster` profiles from 1× to 4× and back must keep the same 3% limit. After a pyramid frame, the local filter, a resize and a resize back, the next pyramid frame must equal a fresh pyramid's byte for byte. With the sun in view no lit pixel may turn black. The four refused combinations must throw naming both settings, and measurement at `bloom = 0` must be accepted. The halo is judged against its own mean: absolute energy is gated by the [finish probe](../../docs/finish-oracle.md#schema-3-the-bloom-pyramid). In the browser use `--bloom --web <player folder> <new folder>`.

The check passes when all of these hold with the sun map, with shadow pages and with [sun cascades](../../docs/sun-shadows.md).

- A fully dissolved object matches a hidden one, shadow included.
- A shader that is loaded but not selected matches the stock surface.
- Toon and dissolve change the image.
- The same text gives identical pixels through `Pipeline::setHud`, `Pipeline::present` and `Device::present`, also after new characters arrive and after the sheet overflows.

## Moving surfaces

[wave.slang](wave.slang) moves a strip with a travelling sine through `materialVertex`. [vertex.hpp](vertex.hpp) draws it in four modes: the sun map, shadow pages, 4 samples, and a GPU-skinned bar. [vertex.mjs](vertex.mjs) compares every frame with the analytic shape that kit-check writes to `vertex.jsonl`. These must hold on both backends.

- The silhouette lies within 1 pixel of the curve, also in a display target and the layer view. The unmoved strip fails the same test.
- The shadow edges on the ground lie within 2 texels of the moved strip's shadow. With shadow pages a texel is the finest page's. The unmoved strip's shadow fails.
- A plate whose rest bounds lie outside the view is drawn when `Material::displacement` covers the move, and culled without it. Three copies under node scales of 0.1, 10 and (0.5, 2, 1) declare the same move in mesh units and are drawn the same.
- A plate dropped from above the sun box casts its shadow when the move is declared, also under a node scale of 10. A plate dropped over ground 24 m from the origin, under a low sun, casts its shadow only when declared, with the sun map and under the shadow page tile that covers that ground. With shadow pages near the origin, an undeclared drop can still cast from a page its rest bounds reach. That is the documented failure of an under-declared reach.
- With shadow pages, a wave whose time does not change redraws no page. When it moves, only the pages its padded bounds touch redraw: 4 of 10 with the camera 24 m away.
- After 60 temporal frames at a constant speed, the image differs from a single-sample frame at the same time by at most 2 codes away from edges. The velocity view is nonzero on the strip and zero on the ground.
- In a front view the velocity on the strip matches the analytic vertical speed within 0.25 px, and the horizontal velocity is zero. After 60 jittered temporal frames in front of a wall, pixels more than 1.5 px outside the analytic strip, edges included, match the wall within 2 codes. The sky keeps no history, so the wall is needed.
- The vertex function moves the skinned bar after its pose.
- The debug box of an under-declared reach lies at that reach, within 3 pixels, and the crests leave it.

The frames from before the moving shader existed must stay byte-identical. Compare them with a build of the previous commit.

## Sun cascades over a long ground

The same run draws a 480 m ground with four 2 × 10 × 2 m posts 2, 10, 40 and 120 m away and a 160 m beam, under a sun 35° up, with four cascades of 1024 out to 160 m. [reach.mjs](reach.mjs) re-fits the cascades from the camera to know which one shades each point, then checks at 4K:

- every post's shadow is at least 30% darker than the lit ground beside it, through the window, a render target, four samples and an orthographic camera,
- the shadow edge of the 2 m post is at most 4 cm from 10% to 90%,
- a dissolved post or beam leaves the same image as a hidden one, in every cascade,
- turning 90° in 120 steps from 30 m up, walking 20 m in 120 steps from 8 m up, and turning 90° and walking 20 m at a player's 1.7 m eye height, no shadow edge moves more than a texel of its cascade between frames and no point away from an edge changes from lit to shadowed. Each sequence has 64 edge points on the shadows it faces, and at least 48 must be read in two frames running. A point is read by averaging the pixels within 5 m along its edge into half-texel bins across it, so it needs at least 4 pixels in each bin and pixels in 8 texel-wide stretches along the edge. The output counts the points read and gives the reason for each one dropped,
- along the beam's shadow and the lit ground beside it, facing across the sun and twice facing away from it, no step in a blend band between cascades exceeds 2 colour codes,
- a cut to another place matches a new pipeline that never saw the first view.

The thresholds are fixed. A failure names the frame, the point and its cascade.

