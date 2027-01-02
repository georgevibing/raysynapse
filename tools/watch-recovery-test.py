"""Small manifest fixtures for the recovery watchdog. No device or process required."""
import hashlib
import json
from pathlib import Path
import runpy
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest

watchdog = runpy.run_path(str(Path(__file__).with_name("watch-recovery.py")))
check = watchdog["check_manifest"]


def digest(data):
    return hashlib.sha256(data).hexdigest()


class Fixture:
    """Synthetic events and tiny files. Only the probe decodes actual PNG pixels."""
    adapter = "Test Hardware"

    def __init__(self, directory, mode, stride, cycles, seconds, shared_full=False, fixed_rest=False):
        self.path = directory / "manifest.jsonl"
        exe = directory / "raysynapse-hardware-recovery.exe"
        self.args = SimpleNamespace(mode=mode, cycles=cycles, seconds=seconds, adapter="Hardware",
                                    weight_stride=stride, shared_full=shared_full, fixed_rest=fixed_rest, executable=exe)
        self.rows = [dict(action=mode, cycles=cycles, seconds=seconds, width=640, height=360,
                          samples=1, debug=True, raster=True), dict(adapter=self.adapter)]
        if shared_full:
            self.rows[0]["sharedFull"] = True
        if fixed_rest:
            self.rows[0]["fixedRest"] = True
        (directory / "shaders").mkdir()
        for file in (exe, directory / "studio.pack", directory / "shaders" / "test.dxil"):
            data = file.name.encode()
            file.write_bytes(data)
            self.rows.append(dict(input=file.name, sha256=digest(data)))
        self.frame = 0
        self.stage("starting", 0)
        if mode == "--stress":
            self.stress(cycles)
        else:
            self.recovery(cycles, stride)
        self.stage("passed", cycles)

    def stage(self, stage, cycle):
        self.rows.append(dict(stage=stage, cycle=cycle, frame=self.frame))

    def memory(self):
        report = dict(tracked=True, bytes=64, peak=80, failedResourceAllocations=0,
                      transfers=dict(upload=0, readback=0, peakUpload=20, peakReadback=12),
                      uses=[dict(kind="buffer", name="scene", heap="device", bytes=64, count=1)])
        self.rows.append(dict(frame=self.frame, memory=report))

    def setup(self, direct):
        self.rows.append(dict(setupAdapter=self.adapter, setupMs=1, textureBytes=64, directSkinning=int(direct)))
        self.memory()

    def closed(self):
        self.rows.append(dict(closedFrame=self.frame, handles=45, unexpectedErrors=0))

    def capture(self, name, reference):
        file = self.path.parent / (name + ".png")
        data = (name + str(self.frame)).encode()
        file.write_bytes(data)
        self.rows.append(dict(frame=self.frame, capture=file.name, sha256=digest(data),
                              rgbaSha256=digest(reference.encode())))

    def recovery(self, cycles, stride):
        vertices = {32: 349530, 48: 299598, 64: 262148}[stride]
        repeated = stride != 64 or self.args.shared_full
        direct_bytes = 25166208 if self.args.shared_full else {32: 27962400, 48: 26364624, 64: 33554944}[stride]
        if self.args.fixed_rest:
            vertices, direct_bytes = 524296, 33554944
        for i, label in enumerate(["control", "borrowed", "recovered"] + ["latest"] * (cycles - 1), -1):
            if i == 0:
                self.stage("upload faults", 0)
                self.rows.append(dict(interruptedAfterBatch=1, simulatedStagingRefusals=1, retryBatches=2,
                                      shortSharedSubmissions=4 if repeated else 0))
                if self.args.fixed_rest:
                    self.rows[-1].update(shortSharedSubmissions=2, reshapeRefused=True)
                self.closed()
            self.stage(label, max(0, i))
            if i > 0:
                self.rows.append(dict(readRefused="setup", fileReads=i * 4))
                self.closed()
            self.setup(i >= 0)

            def shot(pose, suffix):
                self.rows.append(dict(pose=pose, submissionMs=0.5))
                self.frame += 1
                self.capture(label + "-" + suffix, ["rest", "moved", "edited"][pose])

            if i > 0:
                shot(2, "first")
            shot(0, "rest")
            if i >= 0:
                self.rows.append(dict(readRefused="edit", fileReads=i * 4 + 2))
                shot(0, "rejected")
                self.rows.append(dict(textureRetryBytes=1024, fileReads=i * 4 + 3, grew=True,
                                      reservedBefore=128, reservedAfter=128))
                shot(0, "retried")
            shot(1, "moved")
            self.rows.append(dict(vertices=vertices, weightStride=stride if i >= 0 else 64,
                                  weightRows=vertices // 2 if i >= 0 and repeated else vertices,
                                  skinBytes=direct_bytes if i >= 0 else vertices * 192,
                                  fileReads=i * 4 + 3 if i >= 0 else 0))
            if self.args.fixed_rest:
                self.rows[-1]["restRows"] = 262148 if i >= 0 else 524296
            self.memory()
            for width, height in ((320, 180), (640, 360)):
                for age in range(3):
                    self.frame += 1
                    self.rows.append(dict(frame=self.frame, historyFrames=age, width=width, height=height))
            self.capture(label + "-history", "history")
            if i < 0:
                shot(2, "edited")
            elif self.args.mode == "--lose-device" and i < cycles:
                for key in ["applicationRemoval", "editRefused", "drawRefused"]:
                    self.rows.append({key: dict(adapter=self.adapter, reason="DXGI_ERROR_DEVICE_REMOVED",
                                                meaning="removed", memory=[], finished=["Output"], waiting=[],
                                                running=[], located=True)})
            self.closed()

    def stress(self, cycles):
        self.setup(False)
        self.frame += 1
        self.capture("empty", "empty")
        self.rows.append(dict(firstSubmissionMs=1, reserved=8))
        for cycle in range(1, cycles + 1):
            self.stage("stream", cycle)
            suffix = "" if cycle == 1 else "-latest"
            for step in range(1, 58):
                self.frame += 1
                if step == 56:
                    self.capture("active" + suffix, "active")
                elif step == 57:
                    self.capture("return" + suffix, "empty")
                elif cycle <= 2 or cycle % 60 == 0:
                    checkpoints = {2: ("rejected", "empty"), 4: ("edited", "edited"),
                                   5: ("before-replacement", "initial"), 8: ("pending", "initial"),
                                   9: ("published", "published")}
                    if step in checkpoints:
                        name, pixels = checkpoints[step]
                        self.capture(name + suffix, pixels)
            if cycle <= 2 or cycle % 60 == 0:
                self.memory()
            self.rows.append(dict(cycle=cycle, frames=57, meshBytes=18579456, retiring=0, reserved=8,
                                  editBytes=8388608, cycleMs=101, maxEditMs=1, maxSubmissionMs=2,
                                  loadWaitMs=3, peakRetiring=4, elapsedMs=cycle * 101))
        self.memory()
        self.closed()

    def read(self):
        self.path.write_text("".join(json.dumps(row) + "\n" for row in self.rows), encoding="utf-8")
        return check(self.path, self.args)

    def find(self, key, value=None):
        return next(row for row in self.rows if key in row and (value is None or row[key] == value))


class Evidence(unittest.TestCase):
    def fixture(self, mode="--recreate", stride=64, cycles=2, seconds=0, shared_full=False, fixed_rest=False):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        return Fixture(Path(temp.name), mode, stride, cycles, seconds, shared_full, fixed_rest)

    def test_complete_replays(self):
        for mode in ("--recreate", "--lose-device"):
            for stride, shared in ((32, False), (48, False), (64, False), (64, True)):
                result = self.fixture(mode, stride, cycles=3, shared_full=shared).read()
                self.assertEqual(result["frames"], 52)
                self.assertEqual(result["graphicsPeakBytes"], 80)
                self.assertEqual(result["maxClosedHandles"], 45)
        run = self.fixture("--stress", cycles=60, seconds=6)
        run.args.cycles = run.rows[0]["cycles"] = 2  # Duration extends the minimum cycle count.
        self.assertEqual(run.read()["frames"], 3421)

    def test_shared_full_needs_both_upload_paths(self):
        run = self.fixture()
        del run.find("shortSharedSubmissions")["shortSharedSubmissions"]
        self.assertEqual(run.read()["frames"], 41)  # Original unshared manifest.
        run.args.shared_full = True
        with self.assertRaisesRegex(ValueError, "full-row mode"):
            run.read()
        run = self.fixture(shared_full=True)
        del run.find("shortSharedSubmissions")["shortSharedSubmissions"]
        with self.assertRaisesRegex(ValueError, "short shared"):
            run.read()
        for key, wrong in (("weightRows", 262148), ("skinBytes", 33554944), ("weightStride", 48)):
            run = self.fixture(shared_full=True)
            run.find("weightRows", 131074)[key] = wrong
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, key):
                run.read()

    def test_fixed_rest_checks_shared_storage_and_refused_reshape(self):
        for mode in ("--recreate", "--lose-device"):
            self.assertEqual(self.fixture(mode, shared_full=True, fixed_rest=True).read()["frames"], 41)
        for key, wrong in (("fixedRest", False), ("shortSharedSubmissions", 4), ("reshapeRefused", False),
                           ("restRows", 524296), ("weightRows", 524296), ("skinBytes", 50332416)):
            run = self.fixture(shared_full=True, fixed_rest=True)
            row = run.find("restRows", 262148) if key in ("restRows", "weightRows", "skinBytes") else run.find(key)
            row[key] = wrong
            with self.subTest(key=key), self.assertRaises(ValueError):
                run.read()

    def test_child_diagnostic(self):
        run = self.fixture()
        details = watchdog["failure_details"]
        self.assertEqual(details(run.path), {})
        run.path.write_bytes(b'{"stage":"recovered","cycle":1,"frame":19}\n'
                             b'{"frame":20,"failure":"Missing pixels"}\n{"incomplete"')
        self.assertEqual(details(run.path), dict(stage="recovered", cycle=1, frame=20, failure="Missing pixels"))

    def test_no_missing_or_misordered_rows(self):
        for key in ("interruptedAfterBatch", "setupMs", "closedFrame", "textureRetryBytes", "historyFrames",
                    "capture", "applicationRemoval", "editRefused", "drawRefused"):
            with self.subTest(key=key), self.assertRaises(ValueError):
                run = self.fixture("--lose-device")
                run.rows.remove(run.find(key))
                run.read()
        run = self.fixture()
        run.rows.append(dict(stage="passed", cycle=2, frame=41))
        with self.assertRaises(ValueError):
            run.read()

    def test_consistent_loss_evidence(self):
        for key, changed in (("applicationRemoval", {}), ("editRefused", {"memory": ["fault"]}),
                             ("drawRefused", {"reason": "other"})):
            with self.subTest(key=key), self.assertRaises(ValueError):
                run = self.fixture("--lose-device")
                run.find(key)[key] = changed
                run.read()
        run = self.fixture()
        run.args.mode = run.rows[0]["action"] = "--lose-device"
        with self.assertRaises(ValueError):
            run.read()

    def test_replay_checks_references_even_for_overwritten_captures(self):
        for name in ("latest-first", "borrowed-rejected", "recovered-retried", "latest-history"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "Decoded pixels"):
                run = self.fixture(cycles=3)
                run.find("capture", name + ".png")["rgbaSha256"] = digest(b"wrong")
                run.read()

    def test_inputs_and_outputs_match_disk(self):
        for file in ("studio.pack", "shaders/test.dxil", "control-rest.png"):
            with self.subTest(file=file), self.assertRaises(ValueError):
                run = self.fixture()
                (run.path.parent / file).write_bytes(b"corrupt")
                run.read()

    def test_deferred_upload(self):
        for stride, wrong in ((32, 3), (48, 0), (64, 4)):
            with self.subTest(stride=stride), self.assertRaisesRegex(ValueError, "short shared"):
                run = self.fixture(stride=stride)
                run.find("retryBatches", 2)["shortSharedSubmissions"] = wrong
                run.read()

    def test_storage_and_read_counts(self):
        for stride in (32, 48):
            with self.subTest(stride=stride), self.assertRaisesRegex(ValueError, "skinBytes"):
                run = self.fixture(stride=stride)
                row = run.find("weightStride", stride)
                row["skinBytes"] = row["vertices"] * (64 + stride)  # Expanded per-actor upload.
                run.read()
        for key in ("weightStride", "weightRows", "skinBytes", "vertices", "fileReads"):
            with self.subTest(key=key), self.assertRaises(ValueError):
                run = self.fixture(stride=48)
                run.find("weightStride", 48)[key] += 1
                run.read()
        for key, value in (("failedResourceAllocations", 1), ("bytes", 12), ("tracked", False), ("peak", 1 << 30)):
            with self.subTest(key=key), self.assertRaises(ValueError):
                run = self.fixture()
                run.find("memory")["memory"][key] = value
                run.read()
        run = self.fixture()
        run.find("textureRetryBytes")["reservedAfter"] += 1
        with self.assertRaisesRegex(ValueError, "mesh storage"):
            run.read()

    def test_stress_checkpoints(self):
        for key, value in (("elapsedMs", 0), ("frames", 56), ("retiring", 1), ("meshBytes", 1),
                           ("reserved", 9), ("editBytes", 1), ("maxEditMs", float("nan"))):
            with self.subTest(key=key), self.assertRaises(ValueError):
                run = self.fixture("--stress")
                [row for row in run.rows if "frames" in row][-1][key] = value
                run.read()
        run = self.fixture("--stress", seconds=1)
        with self.assertRaises(ValueError):
            run.read()


if __name__ == "__main__":
    unittest.main()
