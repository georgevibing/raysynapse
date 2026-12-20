# Inspect one shot

Use a [source build](../examples/model-viewer/README.md) with the built-in camera or [Night Line](../examples/night-line/README.md).

1. Hold the camera still and press **Y** to compare Studio with the ordinary image. Look at thin edges on the camera or the grilles above the counter.
2. With Studio active, press **F** to switch between the neutral and filmic curves. Press **B** to switch bloom off and on. **I** cycles luminance, motion, depth, history, HDR headroom, [shaded normals](#check-a-shading-normal), [albedo mip estimate](#check-texture-detail) and the original image. **Shift+I** steps backwards. See [the colour key](finish.md) for what each view measures.
3. Press **Space** to sweep the key light. Press it again to stop. Use **backtick** to enter or exit free flight. **R** resets the view. **P** pauses a stage or animated rig. In [Night Line](../examples/night-line/README.md#play-the-ten-second-take), press **T** to play the camera take or return to orbit. **J/L** step across a cut and **K** replays the take.

In the model viewer, use **1–4** for the [live quality presets](engineering/quality-plan.md). **5** explains why offline Reference is unavailable.

The [starter](../examples/starter/README.md) uses its own keys: there **5** switches [HDR output](hdr-display.md) where the display has it and **6** switches [automatic exposure](exposure.md) on Medium and High.

On Windows, **-** and **=** change focal length, **[** and **]** change exposure and **,** and **.** adjust white balance. The browser's **Controls** panel also exposes saturation and contrast under **Tone & reset**. Changing an optical or finishing setting activates Studio. Reset the settings there, or relaunch the native player. These choices last for the session.

For a matched native capture use `out/viewer/player/model-viewer.exe --studio --debug 0 --bloom 0.12 --capture out/camera.png`. Omit all Studio and grade flags for the ordinary camera. Invalid values stop the command with a usage error. Capture and playback differ from an [instrumented timing run](engineering/viewer-review.md).

Studio is experimental. It combines temporal sampling with [camera settings](optics.md) and a display finish. The regular viewer starts in single-frame mode. Night Line starts in Studio when launched with the tutorial commands.

## Check texture detail

1. Open a textured model and press **7** or select **Albedo mip estimate**. In [Night Line](../examples/night-line/README.md), look along the floor and then move towards it.
2. Cyan means full resolution. Green, yellow and red correspond to mip levels 2, 4 and 6. Magenta means 8 or coarser. Each level halves the width and height. On opaque interiors, grey means the base-colour texture has a single level. That includes fallback maps.
3. Watch how the colours change as you approach. A close surface that stays red is a reason to check UV scale and texture dimensions. If it turns cyan and still looks blurry, check the source texture. Press **0** to see the lit result.

Use `out/viewer/player/model-viewer.exe model.pack --studio --debug 7 --capture out/mips.png` on Windows. The [colour key](finish.md#diagnostic-modes) explains why the estimate can differ from what the sampler reads.

## Check a shading normal

Open a model in the source viewer. Press **I** six times from Off or select **Shaded normals** in the browser inspector. The RGB channels show world X, Y and Z after applying the material normal map. A flat face pointing toward +Z should look pale blue. A seam that flips green under a fixed light is a reason to [check UVs and tangents](engineering/import-report.md#try-the-meridian-plate). Sweep the light with **Space** on a stationary object. The colours should stay fixed.

On Windows, try `out/viewer/player/model-viewer.exe --studio --debug 6 --capture out/normals.png`. Press **0** in the interactive viewer to return to regular shading. The viewer restarts temporal sampling. [See the colour key and limits](finish.md#diagnostic-modes).

## Compare just the tone curve

With Studio on, press **F** to switch between the neutral and filmic curves. On the web you can also use **Filmic** in Controls. On Windows the title shows the current curve. If Studio is off, the first press enables it too. Turn the inspector off with **I** to see the normal image. Press **F** again to restore the previous curve. The camera, exposure and bloom stay fixed while Studio is active.

For a repeatable comparison, open [Night Line](../examples/night-line/README.md) at frame 97. Use `?stage&still&shot=97` on the web. Press **3** for High, then **B** to switch the default glow off. Look at the warm clock face and the bright streak across the left brass wing. Press **F**. The colours should change while the clock hand and framing stay put. For matched stills after a change, press **J**, then **L** to return to 97 and let the view settle.

On Windows, run these from the repository root after building the example and its pack.

```powershell
out/viewer/player/model-viewer.exe out/night-line/night-line.pack --stage examples/night-line/night-line.stage --shot-frame 97 --quality high --bloom 0 --tone filmic --capture out/filmic.png
out/viewer/player/model-viewer.exe out/night-line/night-line.pack --stage examples/night-line/night-line.stage --shot-frame 97 --quality high --bloom 0 --tone neutral --capture out/neutral.png
node examples/model-viewer/tone-check.mjs out/neutral.png out/filmic.png
```

Both commands enable Studio. Neutral applies the existing per-channel curve. Filmic uses a shared highlight shoulder. A new session restores the defaults. If the switch is missing, rebuild the viewer and redeploy its browser files together.

The checker needs settled, equally sized RGB or RGBA PNGs of the same view at the same exposure, default colour settings and zero bloom. Each neutral byte represents a range of possible light levels. `maxOutsideCodes` measures how far a filmic channel fell outside the predicted range. `rejectedPixels` counts pixels more than two codes outside. `widePixels` flags uncertainty where a channel spans more than four codes. A zero exit means no rejected pixels. Exit 1 means a mismatch and 2 means invalid input. Check the shot and settings first. Bright neutral pixels can hide errors even when the comparison passes.

## Match a graded capture

To use these controls during play, [grade Night Shift and share a link](night-shift.md#share-a-colour-grade).

Match the browser sliders on Windows with `--exposure` (-4 to 4 EV), `--temperature` (-1 to 1), `--contrast` (0.5 to 1.8) and `--saturation` (0 to 2). The defaults in that order are 0, 0, 1 and 1. Each flag enables Studio. To see the grade by itself, keep the same tone curve and disable bloom in both captures.

```powershell
out/viewer/player/model-viewer.exe --studio --bloom 0 --tone neutral --capture out/neutral-grade.png
out/viewer/player/model-viewer.exe --bloom 0 --tone neutral --exposure 0.5 --temperature 0.25 --contrast 1.2 --saturation 1.25 --capture out/graded.png
```

Try the same values under **Controls** on the browser camera. Switch Filmic and bloom off. Look for warmer metal and stronger contrast. **R** resets the camera and keeps the grade. Relaunch without Studio or grade flags to restore single-frame rendering. The native player rejects missing, nonfinite and out-of-range values before opening a window.

## Cost

Inspect a single model before loading a large asset set.

## Limits

Use the reset control after a camera change to compare the same view.

[Compiled example](../examples/model-viewer/main.cpp) · [How this was measured](progress.md)
