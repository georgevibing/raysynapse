"""Screen-space jitter diagnostic for Night Line. Uses NumPy and Pillow, no GPU.

Run from the renderer checkout. The input is one runner.mjs capture directory.
    python examples/night-line/centroid.py out/measure-01/marquee/native-viewer-capture
    python examples/night-line/centroid.py out/measure-01/marquee/web-viewer-capture --rows
    python examples/night-line/centroid.py path/to/another-capture --first 45 --last 119

The default window is the slow wide shot at ticks 0 through 44, inclusive.
Keep the stage, exposure, grade, aperture and output size fixed between runs.
Pass --period if the Studio Halton period changed. Supply --radius for a
different framing if the automatic ROI is inaccurate. All results go to stdout.

Each frame projects the 15 middle marquee lights onto the unjittered image.
Residuals are the per-axis median of measured centroid minus projected centre
over these lights. A strong match to the Halton trajectory with high residual
amplitude suggests image-space shimmer. Correlation alone is insufficient.

This is a display-space diagnostic, not a reference accuracy or pass/fail test.
The bright face is a finite cylinder. Its effective depth of 0.705 m is an
approximation. The wide shot minimizes parallax and perspective bias. During
the close orbit that bias is larger. Compare matched frames, excluding cuts.
The green-channel weights assume the viewer look and visible, unclipped lamps.
"""

import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image


# examples/night-line/station.py, 35 horizontal dials, radius 0.027 m,
# nominal z 0.69, depth 0.039. Keep this plane fixed across comparisons.
LIGHTS = np.array([[-2.037 + j * 0.1198, 2.554, 0.705] for j in range(10, 25)])


def project(view):
    f = np.array(view["forward"])
    right = np.cross(f, [0, 1, 0])
    right /= np.linalg.norm(right)
    up = np.cross(right, f)
    xyz = (LIGHTS - view["eye"]) @ np.array([right, -up, f]).T
    if np.min(xyz[:, 2]) <= 0:
        raise ValueError("Marquee behind camera")
    principal = np.array([view["width"], view["height"]]) * 0.5
    focal = principal[1] / np.tan(view["fovY"] * 0.5)
    return principal + focal * xyz[:, :2] / xyz[:, 2:]


def halton(i, base):
    value, weight = 0.0, 1.0
    while i:
        weight /= base
        value += weight * (i % base)
        i //= base
    return value - 0.5


def measure(image, view, period, radius):
    ideal = project(view)
    pitch = np.median(np.diff(ideal[:, 0]))
    if radius is None:
        radius = 5 if pitch < 24 else 11
    if radius < 1 or 2 * radius + 1 >= pitch:
        raise ValueError("Invalid ROI radius or insufficient separation")
    actual = []
    for x, y in ideal:
        i, j = int(x), int(y)
        if i < radius or j < radius or i + radius >= image.width or j + radius >= image.height:
            raise ValueError("Marquee patch outside frame")
        # Pixel coordinates are continuous with the first centre at (0.5, 0.5).
        yy, xx = np.mgrid[j-radius:j+radius+1, i-radius:i+radius+1]
        patch = image.crop((i-radius, j-radius, i+radius+1, j+radius+1))
        green = np.asarray(patch.getchannel("G"), dtype=float)
        weights = np.clip((green - 60) / 110, 0, 1)
        mass = weights.sum()
        if mass < 0.1 * weights.size:
            raise ValueError("Insufficient bright area. Check look, exposure and ROI")
        actual.append([((xx + 0.5) * weights).sum() / mass, ((yy + 0.5) * weights).sum() / mass])
    residual = np.median(np.array(actual) - ideal, axis=0)
    phase = (view["temporalSample"] - 1) % period + 1
    # See raysynapse/render/renderer.hpp for the sign of the display displacement.
    offset = [-halton(phase, 2), halton(phase, 3)]
    return np.array([*residual, *offset, *ideal[7], *actual[7]])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--first", type=int, default=0, help="first tick")
    parser.add_argument("--last", type=int, default=44, help="last tick inclusive")
    parser.add_argument("--period", type=int, default=32)
    parser.add_argument("--radius", type=int)
    parser.add_argument("--rows", action="store_true", help="include all per-frame coordinates")
    args = parser.parse_args()
    if args.period < 1 or args.first < 0 or args.last <= args.first:
        parser.error("Use a positive period and at least two consecutive frames")
    data = json.loads((args.capture / "frames.json").read_text(encoding="utf-8"))
    frames = []
    for index, row in enumerate(data["rows"]):
        view = row["view"]
        tick = round(view["seconds"] * 60)
        if tick < args.first or tick > args.last:
            continue
        if tick != args.first + len(frames):
            parser.error("Expected consecutive 60 Hz ticks")
        if frames and view["historyReset"]:
            parser.error(f"History reset at tick {tick}. Analyze each shot separately")
        filename = args.capture / f"{index}.png"
        with Image.open(filename) as image:
            if image.size != (view["width"], view["height"]):
                parser.error(f"Image dimensions disagree with telemetry at tick {tick}")
            try:
                frames.append(measure(image, view, args.period, args.radius))
            except ValueError as exc:
                parser.error(f"{filename} at tick {tick} — {exc}")
    if len(frames) != args.last - args.first + 1:
        parser.error("Not all requested ticks are present")
    values = np.array(frames)
    residual = values[:, :2]
    correlations = []
    for a, b in zip(residual.T, values[:, 2:4].T):
        correlations.append(float(np.corrcoef(a, b)[0, 1]) if np.std(a) and np.std(b) else None)
    result = {
        "capture": str(args.capture),
        "ticksInclusive": [args.first, args.last],
        "haltonPeriod": args.period,
        "residualSpanXYpx": np.ptp(residual, axis=0).tolist(),
        "residualStdXYpx": np.std(residual, axis=0).tolist(),
        "residualStepRmsXYpx": np.sqrt(np.mean(np.diff(residual, axis=0) ** 2, axis=0)).tolist(),
        "correlationWithHaltonXY": correlations,
    }
    if args.rows:
        result["columns"] = ["tick", "residualX", "residualY", "haltonX", "haltonY",
                             "centrePredictedX", "centrePredictedY", "centreMeasuredX", "centreMeasuredY"]
        result["rows"] = [[i, *r.tolist()] for i, r in enumerate(values, args.first)]
    print(json.dumps(result, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
