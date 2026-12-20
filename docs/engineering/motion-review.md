# Compare matched Night Line captures

Use [motion_review.py](../../examples/night-line/motion_review.py) to locate player differences on the [120-frame marquee route](../../examples/night-line/marquee.json). It reads lossless player PNGs with Python, NumPy and Pillow. No GPU is required. It reports display-space differences only. [Qualification](../qualification.md) still requires motion review, independent routes, linear references and hardware timings.

## Run the comparison

From the checkout use two complete capture folders from the [metrics runner](../../examples/model-viewer/metrics/runner.mjs). Include every numbered 8-bit RGB or RGBA PNG starting at `0.png`, plus `frames.json`. Keep the runner’s `summary.json` and parent `inputs.json` for digest, route, stage and pack checks.

```sh
python -m unittest examples/night-line/test_motion_review.py
python examples/night-line/motion_review.py out/run/native-viewer-capture out/run/web-viewer-capture --out out/motion-review.json
```

The report goes to stdout and optionally to a new file. Use `--compact` for one line. For another route supply `--poses path/to/poses.json`. The weaker `--no-poses` mode skips verification against the authored schedule. It still checks submitted views. The tool decodes a pair at a time and stores statistics across frames. It cannot verify capture provenance when runner metadata is absent.

## Read the evidence

- `summary.crossCapture` compares the same tick, camera and settings between players. Check `worstMaxRgbDiff`, `worstRmseRgb` and `worstContiguousRegion`. A small average can hide a bright isolated pixel.
- `frames` contains SHA-256 digests of decoded RGBA bytes, RGB error in 8-bit code values, channel peaks and their top-left pixel coordinates. Alpha is separate. Threshold counts include every pixel whose largest absolute RGB channel change meets or exceeds the specified value. The default thresholds are 1, 2, 4, 8, 16 and 32. Regions use eight neighbours and inclusive bounds. Use `--thresholds 1,4,16 --extent-threshold 4 --top-regions 3` to investigate larger changes. Preserve the original report.
- `returnPoses` compares each player with itself at an identical camera and a different time. The marquee route has 37 such pairs from 45/119 to 81/83. A slow pan is not a return. The reports retain history resets, sample numbers, animated rotor transforms, mote counts and generated light-list lengths. Camera, light settings and finish must agree.
- Dust and clock motion can change the scene even at a fixed camera. Temporal history can also differ, particularly when one frame follows a cut. The tool neither masks nor attributes individual pixels to these causes. Freeze scene time and match history in a separate control before diagnosing drift. Inspect the lossless frames and real-time playback.

## Exit codes

Exit 0 means the report completed without a requested limit breach. Exit 1 means a configured diagnostic limit was exceeded. Inspect `strictThresholds.breaches` for frame or pair indices. Available limits are `--max-channel-diff`, `--max-alpha-diff`, `--max-rmse`, `--max-changed-pixels`, `--max-contiguous-pixels`, `--max-return-channel-diff` and `--max-return-rmse`. Pixel-count limits use the chosen extent threshold. No limits are assumed. `signOff` is always false.

Exit 2 means invalid inputs, a missing comparison, or an output path that cannot be created. Check the original route, settings, frame indices, dimensions and recorded digests. Use a fresh output filename on a repeat run.
