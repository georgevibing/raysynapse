# Inspect one shot

Use a [source build](../examples/model-viewer/README.md) with the built-in camera or [Night Line](../examples/night-line/README.md).

1. Hold the camera still and press **Y** to compare Studio with the ordinary image. Look at thin edges on the camera or the grilles above the counter.
2. Press **B** to switch bloom off and on. **I** cycles luminance, motion, depth, history, HDR headroom and the original image. See [the colour key](finish.md) for what each view measures.
3. Press **Space** to sweep the key light. Press it again to stop. Use **backtick** to enter or exit free flight. **R** resets the view. **P** pauses a stage or animated rig. In [Night Line](../examples/night-line/README.md#play-the-ten-second-take), press **T** to play the camera take or return to orbit. **J/L** step across a cut and **K** replays the take.

Use **1–4** for the [live quality presets](quality-plan.md). **5** explains why offline Reference is unavailable.

On Windows, **-** and **=** change focal length, **[** and **]** change exposure and **,** and **.** adjust white balance. The browser's **Controls** panel also exposes saturation and contrast under **Tone & reset**. Changing an optical or finishing setting activates Studio. Reset the settings there, or relaunch the native player. These choices last for the session.

For a matched native capture use `out/viewer/player/model-viewer.exe --studio --debug 0 --bloom 0.12 --capture out/camera.png`. Omit all three Studio flags for the ordinary camera. Invalid values stop the command with a usage error. Capture and playback differ from an [instrumented timing run](viewer-review.md).

Studio is experimental. It combines temporal sampling with [camera settings](optics.md) and a display finish. The regular viewer starts in single-frame mode. Night Line starts in Studio when launched with the tutorial commands.
