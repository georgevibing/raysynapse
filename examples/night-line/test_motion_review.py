"""CPU synthetic regression tests for examples/night-line/motion_review.py.

Run from the repository root:
    python -m unittest examples/night-line/test_motion_review.py
"""

from __future__ import annotations

import contextlib
import hashlib
import io
import json
import math
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import motion_review as mr  # noqa: E402


def _make_view(
    pose: dict[str, Any],
    width: int = 16,
    height: int = 12,
    *,
    temporal_sample: int = 1,
    bloom: float = 0.12,
    exposure: float = 1.0,
    samples: int = 4,
) -> dict[str, Any]:
    yaw = float(pose["yaw"])
    pitch = float(pose["pitch"])
    zoom = float(pose["zoom"])
    light = float(pose["light"])
    tick = int(pose["tick"])
    fov_y = 2.0 * math.atan(24.0 / (2.0 * 31.26))
    center = [0.0, 2.0, 0.0]
    radius = 4.0
    forward = mr._expected_forward(yaw, pitch)
    direction = mr._expected_direction(light)
    dist = radius / math.sin(fov_y * 0.5) * 1.22 / zoom
    eye = [center[k] - forward[k] * dist for k in range(3)]
    angle = 6.0 * tick / 60.0 * math.pi / 180.0
    return {
        "width": width,
        "height": height,
        "samples": samples,
        "photometric": samples == 4,
        "shadowResolution": 2048,
        "seconds": tick / 60.0,
        "temporal": True,
        "jitter": True,
        "recenter": True,
        "feedback": 0.9,
        "temporalSample": temporal_sample,
        "historyReset": bool(pose.get("cut", False)),
        "filmic": True,
        "debug": 0,
        "temperature": 0.0,
        "contrast": 1.0,
        "saturation": 1.0,
        "bloom": bloom,
        "exposure": exposure,
        "fovY": fov_y,
        "center": center,
        "radius": radius,
        "eye": eye,
        "forward": forward,
        "direction": direction,
        "rotorX": [math.cos(angle), math.sin(angle), 0.0],
    }


def _write_capture(
    capture_dir: Path,
    rows: list[dict[str, Any]],
    images: list[np.ndarray],
) -> None:
    capture_dir.mkdir(parents=True, exist_ok=True)
    (capture_dir / "frames.json").write_text(
        json.dumps({"rows": rows}, indent=2) + "\n",
        encoding="utf-8",
    )
    for idx, arr in enumerate(images):
        Image.fromarray(arr).save(capture_dir / f"{idx}.png")


def _sample_poses() -> list[dict[str, Any]]:
    return [
        {"tick": 0, "yaw": 0.10, "pitch": 0.02, "zoom": 5.0, "light": -0.58, "cut": True},
        {"tick": 1, "yaw": 0.00, "pitch": 0.00, "zoom": 5.1, "light": -0.58},
        {"tick": 2, "yaw": -0.10, "pitch": -0.02, "zoom": 5.2, "light": -0.58},
        {"tick": 3, "yaw": 0.10, "pitch": 0.02, "zoom": 5.0, "light": -0.58},
    ]


class MotionReviewTests(unittest.TestCase):
    def test_identical_captures_report_zero_diff_and_never_sign_off(self) -> None:
        poses = _sample_poses()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            poses_path = root / "poses.json"
            poses_path.write_text(json.dumps(poses), encoding="utf-8")

            rows = [{"view": _make_view(p, temporal_sample=i + 1)} for i, p in enumerate(poses)]
            base = np.full((12, 16, 4), (40, 80, 120, 255), dtype=np.uint8)
            images = [base.copy() for _ in poses]
            expected_digest = hashlib.sha256(base.tobytes()).hexdigest()

            dir_a = root / "native"
            dir_b = root / "web"
            _write_capture(dir_a, rows, images)
            _write_capture(dir_b, rows, images)

            report = mr.review_captures(dir_a, dir_b, poses_path=poses_path)
            self.assertTrue(report["reportOnly"])
            self.assertFalse(report["signOff"])
            self.assertEqual(report["inputs"]["frameCount"], 4)
            self.assertEqual(report["inputs"]["returnPosePairCount"], 1)
            self.assertEqual(report["summary"]["crossCapture"]["identicalCount"], 4)
            self.assertEqual(report["summary"]["crossCapture"]["differingCount"], 0)
            self.assertEqual(report["summary"]["crossCapture"]["meanRmseRgb"], 0.0)
            self.assertIsNone(report["summary"]["crossCapture"]["worstContiguousRegion"])
            for frame in report["frames"]:
                self.assertTrue(frame["identical"])
                self.assertEqual(frame["digestA"], expected_digest)
                self.assertEqual(frame["digestB"], expected_digest)
                self.assertEqual(frame["maxRgbDiff"]["diff"], 0)
                self.assertIsNone(frame["maxRgbDiff"]["x"])
                self.assertEqual(frame["contiguousExtents"]["componentCount"], 0)

    def test_localized_per_channel_diffs_rmse_thresholds_and_extents(self) -> None:
        img_a = np.full((12, 16, 4), (100, 100, 100, 255), dtype=np.uint8)
        img_b = img_a.copy()

        # Component 1: 2x3 block at x in [2..3], y in [1..3] (6 pixels), R diff = 6.
        img_b[1:4, 2:4, 0] = 106
        # Component 2: 4-pixel diagonal chain at (10,5),(11,6),(12,7),(13,8), G diff = 12.
        for step in range(4):
            img_b[5 + step, 10 + step, 1] = 112
        # Set B diff = 3 at (13, 8) and alpha diff = 9 at (0, 0).
        img_b[8, 13, 2] = 97
        img_b[0, 0, 3] = 246

        metrics = mr.compare_rgba_arrays(
            img_a,
            img_b,
            thresholds=(1, 4, 8, 16),
            extent_threshold=1,
            top_regions=5,
        )

        self.assertEqual(metrics["maxRgbDiff"]["diff"], 12)
        self.assertEqual(metrics["maxRgbDiff"]["channel"], "G")
        self.assertEqual(metrics["maxRgbDiff"]["x"], 10)
        self.assertEqual(metrics["maxRgbDiff"]["y"], 5)
        self.assertEqual(metrics["perChannelMaxDiff"]["R"]["diff"], 6)
        self.assertEqual((metrics["perChannelMaxDiff"]["R"]["x"], metrics["perChannelMaxDiff"]["R"]["y"]), (2, 1))
        self.assertEqual(metrics["perChannelMaxDiff"]["G"]["diff"], 12)
        self.assertEqual((metrics["perChannelMaxDiff"]["G"]["x"], metrics["perChannelMaxDiff"]["G"]["y"]), (10, 5))
        self.assertEqual(metrics["perChannelMaxDiff"]["B"]["diff"], 3)
        self.assertEqual((metrics["perChannelMaxDiff"]["B"]["x"], metrics["perChannelMaxDiff"]["B"]["y"]), (13, 8))
        self.assertEqual(metrics["perChannelMaxDiff"]["A"]["diff"], 9)
        self.assertEqual((metrics["perChannelMaxDiff"]["A"]["x"], metrics["perChannelMaxDiff"]["A"]["y"]), (0, 0))
        self.assertEqual(metrics["alphaChangedPixels"], 1)

        # Analytic RGB RMSE: sum of squares = 6 * 6^2 + 4 * 12^2 + 1 * 3^2 = 216 + 576 + 9 = 801
        expected_rmse = math.sqrt(801.0 / (12 * 16 * 3))
        self.assertAlmostEqual(metrics["rmseRgb"], expected_rmse, places=12)

        self.assertEqual(metrics["thresholdCounts"]["1"]["pixels"], 10)
        self.assertEqual(metrics["thresholdCounts"]["4"]["pixels"], 10)
        self.assertEqual(metrics["thresholdCounts"]["8"]["pixels"], 4)
        self.assertEqual(metrics["thresholdCounts"]["16"]["pixels"], 0)

        extents = metrics["contiguousExtents"]
        self.assertEqual(extents["connectivity"], 8)
        self.assertEqual(extents["componentCount"], 2)
        self.assertEqual(extents["totalPixels"], 10)
        self.assertEqual(extents["largest"]["pixels"], 6)
        self.assertEqual(
            extents["largest"]["bbox"],
            {"x0": 2, "y0": 1, "x1": 3, "y1": 3, "width": 2, "height": 3},
        )
        self.assertEqual(extents["largest"]["maxAbsDiff"], 6)
        self.assertEqual(extents["topRegions"][1]["pixels"], 4)
        self.assertEqual(
            extents["topRegions"][1]["bbox"],
            {"x0": 10, "y0": 5, "x1": 13, "y1": 8, "width": 4, "height": 4},
        )
        self.assertEqual(extents["topRegions"][1]["maxAbsDiff"], 12)

        # Higher extent_threshold filters out the diff=6 block, leaving only the diff=12 diagonal.
        filtered = mr.compare_rgba_arrays(img_a, img_b, thresholds=(1, 8), extent_threshold=8)
        self.assertEqual(filtered["contiguousExtents"]["componentCount"], 1)
        self.assertEqual(filtered["contiguousExtents"]["totalPixels"], 4)

    def test_return_pose_differences_and_strict_settings_check(self) -> None:
        poses = _sample_poses()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            poses_path = root / "poses.json"
            poses_path.write_text(json.dumps(poses), encoding="utf-8")

            rows = [{"view": _make_view(p, temporal_sample=i + 1)} for i, p in enumerate(poses)]
            base = np.full((12, 16, 4), (50, 60, 70, 255), dtype=np.uint8)
            imgs_a = [base.copy() for _ in poses]
            imgs_b = [base.copy() for _ in poses]
            # Introduce return-pose drift on frame 3 in capture A only.
            imgs_a[3][4, 7, 2] = 78

            dir_a = root / "native"
            dir_b = root / "web"
            _write_capture(dir_a, rows, imgs_a)
            _write_capture(dir_b, rows, imgs_b)

            report = mr.review_captures(dir_a, dir_b, poses_path=poses_path)
            self.assertEqual(len(report["returnPoses"]["captureA"]), 1)
            ret_a = report["returnPoses"]["captureA"][0]
            ret_b = report["returnPoses"]["captureB"][0]
            self.assertEqual(ret_a["pair"], [0, 3])
            self.assertEqual(ret_a["ticks"], [0, 3])
            self.assertEqual(ret_a["historyReset"], [True, False])
            self.assertFalse(ret_a["identical"])
            self.assertEqual(ret_a["maxRgbDiff"]["diff"], 8)
            self.assertEqual((ret_a["maxRgbDiff"]["x"], ret_a["maxRgbDiff"]["y"]), (7, 4))
            self.assertTrue(ret_b["identical"])
            self.assertEqual(ret_b["maxRgbDiff"]["diff"], 0)

            # Mutate a non-tick setting (bloom) on return frame 3 -> must fail validation.
            bad_rows = [{"view": _make_view(p, temporal_sample=i + 1)} for i, p in enumerate(poses)]
            bad_rows[3]["view"]["bloom"] = 0.25
            bad_a = root / "bad_a"
            bad_b = root / "bad_b"
            _write_capture(bad_a, bad_rows, imgs_a)
            _write_capture(bad_b, bad_rows, imgs_b)
            with self.assertRaises(mr.ReviewError) as ctx:
                mr.review_captures(bad_a, bad_b, poses_path=poses_path)
            self.assertIn("bloom", str(ctx.exception))

    def test_missing_files_and_dimension_mismatch_fail(self) -> None:
        poses = _sample_poses()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            poses_path = root / "poses.json"
            poses_path.write_text(json.dumps(poses), encoding="utf-8")
            rows = [{"view": _make_view(p, temporal_sample=i + 1)} for i, p in enumerate(poses)]
            base = np.full((12, 16, 4), (20, 20, 20, 255), dtype=np.uint8)
            images = [base.copy() for _ in poses]

            dir_a = root / "a"
            dir_b = root / "b"
            _write_capture(dir_a, rows, images)
            _write_capture(dir_b, rows, images)

            # Missing PNG
            (dir_b / "2.png").unlink()
            with self.assertRaises(mr.ReviewError):
                mr.review_captures(dir_a, dir_b, poses_path=poses_path)

            # Wrong PNG dimensions
            wrong_size = np.zeros((10, 16, 4), dtype=np.uint8)
            Image.fromarray(wrong_size).save(dir_b / "2.png")
            with self.assertRaises(mr.ReviewError):
                mr.review_captures(dir_a, dir_b, poses_path=poses_path)

            # Missing frames.json
            (dir_b / "frames.json").unlink()
            with self.assertRaises(mr.ReviewError):
                mr.review_captures(dir_a, dir_b, poses_path=poses_path)

    def test_marquee_pose_schedule_has_120_frames_and_37_return_pairs(self) -> None:
        poses = mr.load_poses(mr.DEFAULT_POSES_PATH)
        self.assertEqual(len(poses), 120)
        rows = [{"view": _make_view(p, temporal_sample=i + 1)} for i, p in enumerate(poses)]
        pairs = mr.find_return_pose_pairs(rows, poses)
        self.assertEqual(len(pairs), 37)
        self.assertEqual(pairs[0], (45, 119))
        self.assertEqual(pairs[-1], (81, 83))

    def test_motion_sources_are_recorded_but_pose_changes_are_rejected(self):
        poses = _sample_poses()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            schedule = root / "poses.json"
            schedule.write_text(json.dumps(poses), encoding="utf-8")
            dirs = (root / "native", root / "web")
            image = np.zeros((12, 16, 4), dtype=np.uint8)
            rows = [{"view": dict(_make_view(p), moteVertices=1024, lightReferences=500+i)}
                    for i, p in enumerate(poses)]
            for folder in dirs:
                _write_capture(folder, rows, [image] * len(rows))
            report = mr.review_captures(*dirs, schedule)
            for backend in report["returnPoses"].values():
                self.assertEqual(backend[0]["lightReferences"], [500, 503])
                self.assertEqual(backend[0]["timeVaryingInputs"],
                                 ["time-driven-motes", "moving-rotor", "temporal-history"])
            # Drift small enough to pass per-frame telemetry tolerance still
            # invalidates an exact same-camera comparison on the second player.
            rows[-1]["view"]["eye"][0] += 1e-6
            _write_capture(dirs[1], rows, [image] * len(rows))
            with self.assertRaisesRegex(mr.ReviewError, "camera moved"):
                mr.review_captures(*dirs, schedule)
            rows[-1]["view"] = dict(_make_view(poses[-1]), moteVertices=1024, lightReferences=999)
            _write_capture(dirs[1], rows, [image] * len(rows))
            with self.assertRaisesRegex(mr.ReviewError, "lightReferences"):
                mr.review_captures(*dirs, schedule)

    def test_strict_limits_require_inputs_and_digests_detect_replacement(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dirs = (root / "a", root / "b")
            rows = [{"view": _make_view(_sample_poses()[0])}]
            image = np.zeros((12, 16, 4), dtype=np.uint8)
            for folder in dirs:
                _write_capture(folder, rows, [image])
                data = {"output": [{"i": 0, "digest": hashlib.sha256(image.tobytes()).hexdigest()}]}
                (folder / "summary.json").write_text(json.dumps(data), encoding="utf-8")
            with self.assertRaisesRegex(mr.ReviewError, "No return poses"):
                mr.review_captures(*dirs, None, strict_limits={"maxReturnRmse": 1})
            self.assertEqual(mr.review_captures(*dirs, None)["inputs"]["verifiedSummaryDigests"], [True, True])
            image[0, 0] = 255
            Image.fromarray(image).save(dirs[0] / "0.png")
            with self.assertRaisesRegex(mr.ReviewError, "digest mismatch"):
                mr.review_captures(*dirs, None)

    def test_high_values_do_not_wrap_and_runs_merge(self):
        a = np.zeros((3, 5, 4), dtype=np.uint8)
        b = a.copy()
        b[0, [0, 2, 4]] = 255
        b[1, [1, 3]] = 255
        diff = mr.compare_rgba_arrays(a, b, top_regions=0)
        self.assertAlmostEqual(diff["rmseRgb"], 255 / math.sqrt(3))
        self.assertEqual(diff["contiguousExtents"]["componentCount"], 1)
        self.assertEqual(diff["contiguousExtents"]["largest"]["pixels"], 5)
        self.assertEqual(diff["contiguousExtents"]["topRegions"], [])

    def test_cli_json_output_strict_thresholds_and_exit_codes(self) -> None:
        poses = _sample_poses()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            poses_path = root / "poses.json"
            poses_path.write_text(json.dumps(poses), encoding="utf-8")
            rows = [{"view": _make_view(p, temporal_sample=i + 1)} for i, p in enumerate(poses)]
            base = np.full((12, 16, 4), (30, 40, 50, 255), dtype=np.uint8)
            imgs_a = [base.copy() for _ in poses]
            imgs_b = [base.copy() for _ in poses]
            imgs_b[1][2, 3, 0] = 40  # cross-capture diff = 10
            imgs_a[3][5, 5, 1] = 48  # return-pose diff in A = 8

            dir_a = root / "native"
            dir_b = root / "web"
            _write_capture(dir_a, rows, imgs_a)
            _write_capture(dir_b, rows, imgs_b)
            out_json = root / "out" / "report.json"

            # Report-only mode: exit 0, signOff False.
            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout):
                code = mr.main([str(dir_a), str(dir_b), "--poses", str(poses_path), "--out", str(out_json)])
            self.assertEqual(code, 0)
            data = json.loads(stdout.getvalue())
            self.assertFalse(data["signOff"])
            self.assertEqual(data["strictThresholds"]["status"], "report-only")
            self.assertEqual(json.loads(out_json.read_text(encoding="utf-8")), data)

            # Strict thresholds within limits: exit 0, still NEVER signOff.
            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout):
                code = mr.main([
                    str(dir_a),
                    str(dir_b),
                    "--poses",
                    str(poses_path),
                    "--max-channel-diff",
                    "10",
                    "--max-return-channel-diff",
                    "8",
                    "--compact",
                ])
            self.assertEqual(code, 0)
            data = json.loads(stdout.getvalue())
            self.assertFalse(data["signOff"])
            self.assertEqual(data["strictThresholds"]["status"], "within-limits-not-signoff")
            self.assertEqual(data["strictThresholds"]["breachCount"], 0)

            # Strict thresholds breached: exit 1, reports both cross-frame and return-pose breaches.
            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout):
                code = mr.main([
                    str(dir_a),
                    str(dir_b),
                    "--poses",
                    str(poses_path),
                    "--max-channel-diff",
                    "5",
                    "--max-return-channel-diff",
                    "4",
                ])
            self.assertEqual(code, 1)
            data = json.loads(stdout.getvalue())
            self.assertFalse(data["signOff"])
            self.assertEqual(data["strictThresholds"]["status"], "breached")
            scopes = {b["scope"] for b in data["strictThresholds"]["breaches"]}
            self.assertIn("cross-frame", scopes)
            self.assertIn("return-pose-a", scopes)

            # Missing folder -> exit 2.
            stderr = io.StringIO()
            with contextlib.redirect_stderr(stderr):
                code = mr.main([str(root / "missing"), str(dir_b), "--poses", str(poses_path)])
            self.assertEqual(code, 2)
            self.assertIn("error:", stderr.getvalue())


if __name__ == "__main__":
    unittest.main()
