"""Compare complete runner.mjs PNG sequences and their return poses on CPU.

Run from the checkout with two capture folders, for example
    python examples/night-line/motion_review.py out/run/native-viewer-capture out/run/web-viewer-capture
The output is diagnostic. A matching camera at another tick still sees moving
geometry, dust, and different temporal history. No statistics grant sign-off.
"""

import argparse
import hashlib
import heapq
import json
import math
import os
import sys
from pathlib import Path

import numpy as np
from PIL import Image

DEFAULT_POSES_PATH = Path(__file__).with_name("marquee.json")
DEFAULT_THRESHOLDS = (1, 2, 4, 8, 16, 32)
CHANNEL_NAMES = "RGBA"
FLOAT_TOL = 4e-5  # match viewer/metrics/verify.mjs
# lightReferences is the generated list length, never a setting. Keep its values
# visible alongside history and clock motion. Cross-player rows must still match.
VARYING = {"seconds", "temporalSample", "historyReset", "rotorX", "lightReferences"}
ROUTE_FIELDS = ("yaw", "pitch", "zoom", "light")
STRICT = {
    "maxChannelDiff": ("channel-diff", int),
    "maxAlphaDiff": ("alpha-diff", int),
    "maxRmse": ("rmse", float),
    "maxChangedPixels": ("changed-pixels", int),
    "maxContiguousPixels": ("contiguous-pixels", int),
    "maxReturnChannelDiff": ("return-channel-diff", int),
    "maxReturnRmse": ("return-rmse", float),
}


class ReviewError(ValueError):
    """Invalid or inconsistent captures."""


def require(ok, message):
    if not ok:
        raise ReviewError(message)


def read_json(path):
    try:
        def nonfinite(token):
            raise ValueError(f"Invalid JSON number {token}")
        return json.loads(path.read_text(encoding="utf-8-sig"), parse_constant=nonfinite)
    except (OSError, ValueError) as exc:
        raise ReviewError(f"Cannot read {path}: {exc}") from exc


def number(x):
    return type(x) in (float, int) and math.isfinite(x)


def match(a, b, tol=FLOAT_TOL):
    if number(a) and number(b):
        return abs(a - b) <= tol
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(match(x, y, tol) for x, y in zip(a, b))
    return type(a) is type(b) and a == b


def _expected_forward(yaw, pitch):
    return [-math.sin(yaw) * math.cos(pitch), -math.sin(pitch), -math.cos(yaw) * math.cos(pitch)]


def _expected_direction(light):
    return [math.sin(light + .8) * math.cos(.56), math.sin(.56), math.cos(light + .8) * math.cos(.56)]


def load_poses(path):
    poses = read_json(path)
    require(isinstance(poses, list) and poses, f"Empty or invalid route in {path}")
    for i, p in enumerate(poses):
        require(isinstance(p, dict) and type(p.get("tick")) is int and p["tick"] >= 0
                and all(number(p.get(k)) for k in ROUTE_FIELDS) and p["zoom"] > 0
                and type(p.get("cut", False)) is bool, f"Invalid pose {i} in {path}")
    return poses


def validate_view(v, pose, label):
    def check(ok, field):
        require(ok, f"{label}: missing, invalid or mismatched {field}")

    for k in ("width", "height", "samples", "shadowResolution"):
        check(type(v.get(k)) is int and v[k] > 0, k)
    for k in ("seconds", "radius", "fovY", "exposure", "feedback", "temperature", "contrast",
              "saturation", "bloom", "debug", "temporalSample"):
        check(number(v.get(k)), k)
    for k in ("photometric", "temporal", "jitter", "historyReset", "filmic"):
        check(type(v.get(k)) is bool, k)
    for k in ("eye", "forward", "center", "direction"):
        check(isinstance(v.get(k), list) and len(v[k]) == 3 and all(map(number, v[k])), k)
    check(v["seconds"] >= 0 and v["radius"] > 0 and 0 < v["fovY"] < math.pi and v["exposure"] > 0,
          "time, radius, field of view or exposure")
    for k in ("lightReferences", "moteVertices"):
        if k in v:
            check(type(v[k]) is int and v[k] >= 0, k)
    if "rotorX" in v:
        check(isinstance(v["rotorX"], list) and len(v["rotorX"]) == 3 and all(map(number, v["rotorX"])), "rotor")
    if pose is None:
        return
    check(match(v["seconds"], pose["tick"] / 60), "tick")
    check(not pose.get("cut") or v["historyReset"], "cut history reset")
    forward = _expected_forward(pose["yaw"], pose["pitch"])
    check(match(v["forward"], forward), "forward")
    check(match(v["direction"], _expected_direction(pose["light"])), "light")
    dist = v["radius"] / math.sin(v["fovY"] * .5) * 1.22 / pose["zoom"]
    eye = [c - d * dist for c, d in zip(v["center"], forward)]
    check(match(v["eye"], eye, FLOAT_TOL * max(1, dist)), "orbit position or zoom")


def validate_views_match(a, b, context, exclude=()):
    for key in sorted((a.keys() | b.keys()).difference(exclude)):
        require(key in a and key in b and match(a[key], b[key]), f"{context}: view.{key} mismatch")


def find_return_pose_pairs(rows, poses=None):
    """Use exact authored camera values. Near-identical slow pans are not returns."""
    first = {}
    pairs = []
    for i, row in enumerate(rows):
        v = row["view"]
        key = tuple(poses[i][k] for k in ROUTE_FIELDS[:3]) if poses else tuple(v["eye"])
        j = first.setdefault(key, i)
        old = rows[j]["view"]
        if old["seconds"] == v["seconds"]:
            continue
        label = f"Return pair {j}, {i}"
        if poses:
            require(poses[i]["light"] == poses[j]["light"], f"{label}: light changed")
        require(old["eye"] == v["eye"], f"{label}: camera moved")
        validate_views_match(old, v, label, VARYING)
        pairs.append((j, i))
    return sorted(pairs)


def load_capture(folder, poses):
    meta = read_json(folder / "frames.json")
    rows = meta.get("rows") if isinstance(meta, dict) else None
    require(isinstance(rows, list) and rows, f"{folder}: missing rows")
    require(poses is None or len(rows) == len(poses), f"{folder}: pose count mismatch")
    for i, row in enumerate(rows):
        require(isinstance(row, dict) and isinstance(row.get("view"), dict), f"{folder}: invalid row {i}")
        validate_view(row["view"], poses[i] if poses else None, f"{folder} row {i}")
    expected = {f"{i}.png" for i in range(len(rows))}
    actual = {f.name for f in folder.glob("*.png")}
    require(expected == actual, f"{folder}: wrong frame set {sorted(expected ^ actual)[:5]}")
    summary = folder / "summary.json"
    digests = None
    if summary.exists():
        data = read_json(summary)
        output = data.get("output") if isinstance(data, dict) else None
        require(isinstance(output, list) and len(output) == len(rows) and
                all(isinstance(s, dict) and s.get("i") == i and isinstance(s.get("digest"), str)
                    for i, s in enumerate(output)), f"{summary}: expected digest for every frame")
        digests = [s["digest"] for s in output]
    return rows, digests


def runner_inputs(folder, poses):
    path = folder.parent / "inputs.json"
    if not path.exists():
        return None
    data = read_json(path)
    require(isinstance(data, dict) and data.get("mode") == "capture", f"{path}: expected a capture run")
    if poses is not None:
        schedule = [dict(p, cut=p.get("cut", False)) for p in poses]
        require(data.get("routeSteps") == schedule, f"{path}: route differs from supplied schedule")
    return {k: data.get(k) for k in ("hashRoute", "stageHash", "packHash")}


def load_frame_rgba(folder, index, size, expected=None):
    path = folder / f"{index}.png"
    try:
        with path.open("rb") as stream:
            require(stream.read(25)[24:25] == bytes([8]), f"{path}: expected 8-bit PNG")
        with Image.open(path) as image:
            require(image.size == size and image.format == "PNG" and image.mode in ("RGB", "RGBA")
                    and not image.is_animated, f"{path}: expected one {size} RGB or RGBA PNG")
            raw = (image if image.mode == "RGBA" else image.convert("RGBA")).tobytes()
    except (OSError, Image.DecompressionBombError) as exc:
        raise ReviewError(f"Cannot decode {path}: {exc}") from exc
    digest = hashlib.sha256(raw).hexdigest()
    require(expected is None or expected == digest, f"{path}: RGBA digest mismatch")
    return np.frombuffer(raw, np.uint8).reshape(size[1], size[0], 4), digest


def find_contiguous_extents(pixel_max_rgb, threshold, top_regions):
    """Union horizontal runs with intersecting or diagonal neighbours in the row above."""
    parent, regions = [], []

    def root(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    def merge(i, j):
        i, j = root(i), root(j)
        if i == j:
            return
        if regions[i][0] < regions[j][0]:
            i, j = j, i
        parent[j] = i
        a, b = regions[i], regions[j]
        regions[i] = (a[0] + b[0], max(a[1], b[1]), min(a[2], b[2]), min(a[3], b[3]),
                      max(a[4], b[4]), max(a[5], b[5]))
        regions[j] = None

    mask = pixel_max_rgb >= threshold
    previous, prev_y = [], -2
    padded = np.zeros(mask.shape[1] + 2, dtype=bool)
    for y in np.flatnonzero(mask.any(axis=1)).tolist():
        padded[1:-1] = mask[y]
        bounds = np.flatnonzero(padded[1:] != padded[:-1]).tolist()
        current = []
        p = 0
        for x, stop in zip(bounds[::2], bounds[1::2]):
            i = len(parent)
            parent.append(i)
            peak = int(pixel_max_rgb[y, x] if stop == x + 1 else pixel_max_rgb[y, x:stop].max())
            regions.append((stop - x, peak, y, x, y, stop - 1))
            current.append((x, stop, i))
            if y != prev_y + 1:
                continue
            while p < len(previous) and previous[p][1] < x:
                p += 1
            q = p
            while q < len(previous) and previous[q][0] <= stop:
                merge(i, previous[q][2])
                q += 1
        previous, prev_y = current, y

    def describe(region):
        n, peak, y, x, y1, x1 = region
        return {"pixels": n, "maxAbsDiff": peak, "bbox": {
            "x0": x, "y0": y, "x1": x1, "y1": y1, "width": x1 - x + 1, "height": y1 - y + 1}}

    best = heapq.nsmallest(max(1, top_regions), filter(None, regions),
                           key=lambda r: (-r[0], -r[1], r[2], r[3]))
    return {"threshold": threshold, "connectivity": 8, "componentCount": len(regions) - regions.count(None),
            "totalPixels": int(np.count_nonzero(mask)), "largest": describe(best[0]) if best else None,
            "topRegions": [describe(r) for r in best[:top_regions]]}


def compare_rgba_arrays(img_a, img_b, thresholds=DEFAULT_THRESHOLDS, extent_threshold=1, top_regions=5):
    require(img_a.shape == img_b.shape and img_a.ndim == 3 and img_a.shape[2] == 4 and img_a.size
            and img_a.dtype == img_b.dtype == np.uint8, "Expected matching nonempty uint8 RGBA arrays")
    h, w, _ = img_a.shape
    diff = np.maximum(img_a, img_b) - np.minimum(img_a, img_b)
    peak = np.maximum(np.maximum(diff[:, :, 0], diff[:, :, 1]), diff[:, :, 2])
    channels = {}
    for c, name in enumerate(CHANNEL_NAMES):
        y, x = divmod(int(diff[:, :, c].argmax()), w)
        d = int(diff[y, x, c])
        channels[name] = {"diff": d, "x": x if d else None, "y": y if d else None,
                          "a": int(img_a[y, x, c]) if d else None, "b": int(img_b[y, x, c]) if d else None}
    y, x = divmod(int(peak.argmax()), w)
    d = int(peak[y, x])
    max_rgb = {"diff": d, "channel": CHANNEL_NAMES[diff[y, x, :3].argmax()] if d else None,
               "x": x if d else None, "y": y if d else None,
               "a": img_a[y, x].tolist() if d else None, "b": img_b[y, x].tolist() if d else None}
    squares = np.einsum("ijk,ijk->k", diff, diff, dtype=np.uint64)
    rgb = diff[:, :, :3]
    counts = {str(t): int(np.count_nonzero(peak >= t)) for t in thresholds}
    return {
        "maxRgbDiff": max_rgb, "perChannelMaxDiff": channels,
        "rmseRgb": math.sqrt(int(squares[:3].sum()) / rgb.size),
        "meanAbsRgb": int(rgb.sum()) / rgb.size,
        "perChannelRmse": {name: math.sqrt(int(squares[i]) / peak.size) for i, name in enumerate("RGB")},
        "thresholdCounts": {k: {"pixels": n, "fraction": n / peak.size} for k, n in counts.items()},
        "alphaChangedPixels": int(np.count_nonzero(diff[:, :, 3])),
        "contiguousExtents": find_contiguous_extents(peak, extent_threshold, top_regions),
    }


def summarize(entries, thresholds, key):
    identical = sum(e["identical"] for e in entries)
    result = {"count": len(entries), "identicalCount": identical, "differingCount": len(entries)-identical}
    if not entries:
        return result
    peak = max(entries, key=lambda e: e["maxRgbDiff"]["diff"])
    rms = max(entries, key=lambda e: e["rmseRgb"])
    region = max(entries, key=lambda e: (e["contiguousExtents"]["largest"] or {}).get("pixels", 0))
    largest = region["contiguousExtents"]["largest"]
    return {
        **result,
        "worstMaxRgbDiff": {key: peak[key], **peak["maxRgbDiff"]},
        "worstRmseRgb": {key: rms[key], "rmseRgb": rms["rmseRgb"]},
        "meanRmseRgb": sum(e["rmseRgb"] for e in entries) / len(entries),
        "worstContiguousRegion": {key: region[key], **largest} if largest else None,
        "maxThresholdCounts": {str(t): max(e["thresholdCounts"][str(t)]["pixels"] for e in entries)
                               for t in thresholds},
    }


def evaluate_strict_thresholds(frames, a, b, limits):
    breaches = []

    def inspect(scope, row, key, values):
        for metric, actual in values.items():
            if metric in limits and actual > limits[metric]:
                breaches.append({"scope": scope, key: row[key], "metric": metric,
                                 "actual": actual, "limit": limits[metric]})

    for e in frames:
        regions = e["contiguousExtents"]
        inspect("cross-frame", e, "frame", {
            "maxChannelDiff": e["maxRgbDiff"]["diff"], "maxAlphaDiff": e["perChannelMaxDiff"]["A"]["diff"],
            "maxRmse": e["rmseRgb"], "maxChangedPixels": regions["totalPixels"],
            "maxContiguousPixels": (regions["largest"] or {}).get("pixels", 0)})
    for scope, rows in (("return-pose-a", a), ("return-pose-b", b)):
        for e in rows:
            inspect(scope, e, "pair", {"maxReturnChannelDiff": e["maxRgbDiff"]["diff"],
                                      "maxReturnRmse": e["rmseRgb"]})
    status = "breached" if breaches else "within-limits-not-signoff" if limits else "report-only"
    return {"configured": bool(limits), "limits": limits, "breachCount": len(breaches),
            "breaches": breaches, "status": status}


def review_captures(capture_a, capture_b, poses_path=DEFAULT_POSES_PATH, thresholds=DEFAULT_THRESHOLDS,
                    extent_threshold=1, top_regions=5, strict_limits=None):
    require(capture_a.resolve() != capture_b.resolve(), "Use two different captures")
    require(thresholds and all(type(t) is int and 1 <= t <= 255 for t in (*thresholds, extent_threshold)),
            "Expected integer thresholds in [1,255]")
    require(type(top_regions) is int and top_regions >= 0, "Invalid region count")
    limits = {k: v for k, v in (strict_limits or {}).items() if v is not None}
    for key, value in limits.items():
        require(key in STRICT and number(value) and value >= 0, f"Bad strict threshold {key}")
    poses = load_poses(poses_path) if poses_path else None
    rows_a, hashes_a = load_capture(capture_a, poses)
    rows_b, hashes_b = load_capture(capture_b, poses)
    require(len(rows_a) == len(rows_b), "Frame count mismatch")
    hashes = runner_inputs(capture_a, poses)
    require(hashes == runner_inputs(capture_b, poses), "Runner pack, stage or route hash mismatch")
    v = rows_a[0]["view"]
    size = (v["width"], v["height"])
    for i, (left, right) in enumerate(zip(rows_a, rows_b)):
        validate_views_match(left["view"], right["view"], f"Cross-capture frame {i}")
        require((left["view"]["width"], left["view"]["height"]) == size, f"Frame {i}: size changed")
    pairs = find_return_pose_pairs(rows_a, poses)
    require(pairs == find_return_pose_pairs(rows_b, poses), "Return poses differ")
    require(pairs or not any(k.startswith("maxReturn") for k in limits), "No return poses for strict limits")

    def compare(folder_a, i, digest_a, folder_b, j, digest_b):
        x, da = load_frame_rgba(folder_a, i, size, digest_a)
        y, db = load_frame_rgba(folder_b, j, size, digest_b)
        return da, db, compare_rgba_arrays(x, y, thresholds, extent_threshold, top_regions)

    frames = []
    for i, row in enumerate(rows_a):
        da, db, metrics = compare(capture_a, i, hashes_a[i] if hashes_a else None,
                                  capture_b, i, hashes_b[i] if hashes_b else None)
        frames.append({"frame": i, "tick": round(row["view"]["seconds"] * 60),
                       "digestA": da, "digestB": db, "identical": da == db, **metrics})

    def returns(folder, rows, key):
        results = []
        for i, j in pairs:
            first, last = rows[i]["view"], rows[j]["view"]
            da, db, metrics = compare(folder, i, frames[i][key], folder, j, frames[j][key])
            sources = []
            if first.get("moteVertices", 0):
                sources.append("time-driven-motes")
            if first.get("rotorX") != last.get("rotorX"):
                sources.append("moving-rotor")
            if first["temporal"]:
                sources.append("temporal-history")
            results.append({
                "pair": [i, j], "ticks": [frames[i]["tick"], frames[j]["tick"]], "eye": first["eye"],
                "timeVaryingInputs": sources, "moteVertices": first.get("moteVertices", 0),
                **{k: [first.get(k), last.get(k)] for k in sorted(VARYING) if k in first or k in last},
                "digests": [da, db], "identical": da == db, **metrics,
            })
        return results

    def relative(path):
        try:
            return Path(os.path.relpath(path)).as_posix()
        except ValueError:  # Different Windows drive.
            return path.name

    ret_a = returns(capture_a, rows_a, "digestA")
    ret_b = returns(capture_b, rows_b, "digestB")
    return {
        "schemaVersion": 1, "reportOnly": True, "signOff": False,
        "notice": "Cross-capture frames share time and pose. Return poses share a camera but change time. "
                  "Dust, rotor motion and temporal history can change pixels. Inspect controls and playback.",
        "inputs": {
            "captureA": relative(capture_a), "captureB": relative(capture_b), "runnerHashes": hashes,
            "poses": relative(poses_path) if poses_path else None, "frameCount": len(frames),
            "verifiedSummaryDigests": [hashes_a is not None, hashes_b is not None],
            "dimensions": {"width": size[0], "height": size[1]}, "thresholds": list(thresholds),
            "extentThreshold": extent_threshold, "topRegions": top_regions, "returnPosePairCount": len(pairs),
        },
        "summary": {
            "crossCapture": summarize(frames, thresholds, "frame"),
            "returnPoseA": summarize(ret_a, thresholds, "pair"),
            "returnPoseB": summarize(ret_b, thresholds, "pair"),
        },
        "strictThresholds": evaluate_strict_thresholds(frames, ret_a, ret_b, limits),
        "frames": frames, "returnPoses": {"captureA": ret_a, "captureB": ret_b},
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("capture_a", type=Path)
    parser.add_argument("capture_b", type=Path)
    schedule = parser.add_mutually_exclusive_group()
    schedule.add_argument("--poses", type=Path, default=DEFAULT_POSES_PATH)
    schedule.add_argument("--no-poses", action="store_true", help="Compare submitted telemetry only")
    parser.add_argument("--thresholds", default="1,2,4,8,16,32", help="Comma-separated RGB code differences")
    parser.add_argument("--extent-threshold", type=int, default=1, help="Minimum RGB difference for components")
    parser.add_argument("--top-regions", type=int, default=5)
    parser.add_argument("--out", type=Path, help="Optional fresh JSON report path")
    parser.add_argument("--compact", action="store_true")
    for key, (option, kind) in STRICT.items():
        parser.add_argument("--max-" + option, dest=key, type=kind, help="Optional diagnostic limit")
    args = parser.parse_args(argv)
    try:
        report = review_captures(
            args.capture_a, args.capture_b, None if args.no_poses else args.poses,
            tuple(sorted(set(map(int, args.thresholds.split(","))))),
            args.extent_threshold, args.top_regions, {k: getattr(args, k) for k in STRICT},
        )
        text = json.dumps(report, indent=None if args.compact else 2, allow_nan=False)
        if args.out:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            with args.out.open("x", encoding="utf-8") as file:
                file.write(text + "\n")
        print(text)
        return 1 if report["strictThresholds"]["breachCount"] else 0
    except (ValueError, OSError, OverflowError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
