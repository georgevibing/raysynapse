"""Run one standalone D3D12 recovery check under a Windows watchdog."""

import argparse
import ctypes as c
from ctypes.wintypes import DWORD, HANDLE
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import time


class Memory(c.Structure):
    """PROCESS_MEMORY_COUNTERS_EX from psapi.h."""
    _fields_ = [("cb", DWORD), ("PageFaultCount", DWORD)] + [
        (name, c.c_size_t) for name in (
            "PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage",
            "QuotaPagedPoolUsage", "QuotaPeakNonPagedPoolUsage", "QuotaNonPagedPoolUsage",
            "PagefileUsage", "PeakPagefileUsage", "PrivateUsage")
    ]


def sample(kernel, handle):
    memory = Memory(cb=c.sizeof(Memory))
    handles = DWORD()
    if not kernel.K32GetProcessMemoryInfo(handle, c.byref(memory), memory.cb):
        raise c.WinError(c.get_last_error())
    if not kernel.GetProcessHandleCount(handle, c.byref(handles)):
        raise c.WinError(c.get_last_error())
    return dict(commitBytes=memory.PrivateUsage, workingSetBytes=memory.WorkingSetSize,
                peakCommitBytes=memory.PeakPagefileUsage, peakWorkingSetBytes=memory.PeakWorkingSetSize,
                handles=handles.value)


def dump_child(child, handle, path):
    import msvcrt

    dbghelp = c.WinDLL("dbghelp.dll", use_last_error=True, winmode=0x800)  # System32
    with path.open("x+b") as output:
        file = HANDLE(msvcrt.get_osfhandle(output.fileno()))
        # MiniDumpNormal (all thread stacks) | MiniDumpWithThreadInfo
        if not dbghelp.MiniDumpWriteDump(handle, DWORD(child.pid), file, 0x1000, None, None, None):
            raise c.WinError(c.get_last_error())
        output.seek(0)
        if output.read(4) != b"MDMP":
            raise ValueError("Missing minidump header")


def file_hash(path):
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(65536), b""):
            digest.update(block)
    return digest.hexdigest()


def number(row, field, minimum=0):
    value = row.get(field)
    if type(value) not in (int, float) or not minimum <= value < math.inf:
        raise ValueError(f"Invalid {field}")
    return value


class Evidence:
    """Consume the events in submission order, retaining only the controls and last files."""
    def __init__(self, source):
        self.source = source
        self.line = self.frame = self.peak = self.upload = self.readback = 0
        self.max_handles = 0
        self.captures = {}
        self.pixels = {}

    def expect(self, *required, **fields):
        self.line += 1
        data = self.source.readline()
        if not data.endswith(b"\n"):
            raise ValueError("Missing or truncated manifest entry")
        row = json.loads(data)
        if not isinstance(row, dict):
            raise ValueError("Expected a manifest object")
        if "failure" in row or row.get("unexpectedErrors", 0) != 0:
            raise ValueError(row.get("failure", "Validation errors in manifest"))
        for key in required:
            if key not in row:
                raise ValueError(f"Missing {key}")
        for key, value in fields.items():
            if row.get(key) != value or type(row[key]) is not type(value):
                raise ValueError(f"Expected {key}={value!r}, got {row.get(key)!r}")
        if "action" in fields:
            # Both online validation and the offline summary consume this header.
            self.shared_full = row.get("sharedFull", False)
            if type(self.shared_full) is not bool or (self.shared_full and row["action"] == "--stress"):
                raise ValueError("Invalid shared full-row mode")
            self.fixed_rest = row.get("fixedRest", False)
            if type(self.fixed_rest) is not bool or (self.fixed_rest and not self.shared_full):
                raise ValueError("Invalid fixed-rest mode")
        return row

    def stage(self, name, cycle):
        self.expect(stage=name, cycle=cycle, frame=self.frame)

    def inputs(self, args):
        self.expect(action=args.mode, cycles=args.cycles, seconds=args.seconds, width=640, height=360,
                    samples=1, debug=True, raster=True)
        if self.shared_full != getattr(args, "shared_full", False):
            raise ValueError("Unexpected shared full-row mode")
        if self.fixed_rest != getattr(args, "fixed_rest", False):
            raise ValueError("Unexpected fixed-rest mode")
        self.adapter = self.expect("adapter")["adapter"]
        if not isinstance(self.adapter, str) or not args.adapter or args.adapter not in self.adapter:
            raise ValueError("Unexpected hardware adapter")
        exe = args.executable.resolve(strict=True)
        files = [exe, exe.with_name("studio.pack"), *exe.with_name("shaders").glob("*.dxil")]
        inputs = {file.name: file for file in files}
        if len(inputs) < 3 or len(inputs) != len(files):
            raise ValueError("Missing or ambiguous shader inputs")
        while inputs:
            row = self.expect("input", "sha256")
            file = inputs.pop(row["input"], None)
            if not file or file_hash(file) != row["sha256"]:
                raise ValueError(f"Missing, duplicate or changed input: {row['input']}")
        self.stage("starting", 0)

    def capture(self, name, reference):
        name += ".png"
        row = self.expect("sha256", "rgbaSha256", capture=name, frame=self.frame)
        rgba = row["rgbaSha256"]
        if not isinstance(rgba, str) or len(rgba) != 64 or any(c not in "0123456789abcdef" for c in rgba):
            raise ValueError(f"Invalid decoded hash: {name}")
        if self.pixels.setdefault(reference, rgba) != rgba:
            raise ValueError(f"Decoded pixels do not match {reference}: {name}")
        self.captures[name] = row["sha256"]

    def memory(self):
        report = self.expect("memory", frame=self.frame)["memory"]
        if (not isinstance(report, dict) or report.get("tracked") is not True or
                report.get("failedResourceAllocations") != 0 or not report.get("uses")):
            raise ValueError("Missing memory tracking or allocation failure")
        size = number(report, "bytes", 1)
        peak = number(report, "peak", size)
        if peak >= 1 << 30:
            raise ValueError("Graphics memory limit exceeded")
        self.peak = max(self.peak, peak)
        transfers = report["transfers"]
        if not isinstance(transfers, dict):
            raise ValueError("Missing transfer counters")
        self.upload = max(self.upload, number(transfers, "peakUpload", number(transfers, "upload")))
        self.readback = max(self.readback, number(transfers, "peakReadback", number(transfers, "readback")))
        labels = {}
        for use in report["uses"]:
            key = (use["kind"], use["heap"], use["name"])
            if key in labels or key[-1] in ("Staging", "Skin payload staging"):
                raise ValueError("Duplicate or unretired allocation")
            labels[key] = number(use, "bytes", 1), number(use, "count", 1)
        if sum(entry[0] for entry in labels.values()) != size:
            raise ValueError("Graphics allocation totals disagree")
        for heap in ("upload", "readback"):
            if sum(entry[0] for key, entry in labels.items() if key[1] == heap) != transfers[heap]:
                raise ValueError("Transfer totals disagree")
        return {key: value for key, value in labels.items() if key[-1] != "Scene edits"}

    def setup(self, direct):
        row = self.expect(setupAdapter=self.adapter, directSkinning=int(direct))
        number(row, "setupMs")
        number(row, "textureBytes", 1)
        return self.memory()

    def closed(self):
        row = self.expect(closedFrame=self.frame, unexpectedErrors=0)
        self.max_handles = max(self.max_handles, number(row, "handles", 1))

    def loss(self):
        loss = self.expect("applicationRemoval")["applicationRemoval"]
        if (not isinstance(loss, dict) or loss.get("adapter") != self.adapter or
                loss.get("reason") != "DXGI_ERROR_DEVICE_REMOVED" or not loss.get("meaning") or
                type(loss.get("located")) is not bool or loss.get("memory") != [] or loss.get("running") != [] or
                not isinstance(loss.get("finished"), list) or not isinstance(loss.get("waiting"), list) or
                (loss["located"] and (not loss["finished"] or loss["waiting"]))):
            raise ValueError("Invalid controlled device loss")
        self.expect(editRefused=loss)
        self.expect(drawRefused=loss)

    def recovery(self, args):
        stride = args.weight_stride
        if self.shared_full and stride != 64:
            raise ValueError("Shared full rows require 64 bytes")
        repeated = stride != 64 or self.shared_full
        vertices = ((32 << 20) // (64 + stride) + 5) & ~1
        if self.fixed_rest:
            vertices *= 2
        for i in range(-1, args.cycles + 1):
            direct = i >= 0
            if i == 0:
                self.stage("upload faults", 0)
                retry = self.expect(interruptedAfterBatch=1, simulatedStagingRefusals=1, retryBatches=2)
                # Older manifests predate the deferred-upload check.
                if self.shared_full or "shortSharedSubmissions" in retry:
                    done = retry.get("shortSharedSubmissions")
                    if type(done) is not int or done != (2 if self.fixed_rest else 4 if repeated else 0):
                        raise ValueError("Incomplete short shared skin retry")
                if self.fixed_rest and retry.get("reshapeRefused") is not True:
                    raise ValueError("Missing immutable reshape refusal")
                self.closed()
            label = {-1: "control", 0: "borrowed", 1: "recovered"}.get(i, "latest")
            self.stage(label, max(0, i))
            if i > 0:
                self.expect(readRefused="setup", fileReads=i * 4)
                self.closed()
            storage = self.setup(direct)
            if i == 0:
                initial = storage
            elif i > 0 and storage != initial:
                raise ValueError("Initial allocations changed after recovery")

            def shot(pose, suffix):
                number(self.expect(pose=pose), "submissionMs")
                self.frame += 1
                self.capture(f"{label}-{suffix}", ("rest", "moved", "edited")[pose])

            if i > 0:
                shot(2, "first")
            shot(0, "rest")
            if direct:
                self.expect(readRefused="edit", fileReads=i * 4 + 2)
                shot(0, "rejected")
                retry = self.expect(fileReads=i * 4 + 3)
                number(retry, "textureRetryBytes", 1)
                if type(retry.get("grew")) is not bool or number(retry, "reservedBefore", 1) != retry.get("reservedAfter"):
                    raise ValueError("Missing or changed mesh storage on retry")
                shot(0, "retried")
            shot(1, "moved")
            rows = vertices // 2 if direct and repeated else vertices
            rest = rows if self.fixed_rest else vertices
            storage = rest * 64 + rows * stride if direct else vertices * 192
            extra = dict(restRows=rest) if self.fixed_rest else {}
            self.expect(weightStride=stride if direct else 64, vertices=vertices, weightRows=rows,
                        skinBytes=storage, fileReads=i * 4 + 3 if direct else 0, **extra)
            self.memory()
            for width, height in ((320, 180), (640, 360)):
                for age in range(3):
                    self.frame += 1
                    self.expect(frame=self.frame, historyFrames=age, width=width, height=height)
            self.capture(f"{label}-history", "history")
            if not direct:
                shot(2, "edited")
                if len({self.pixels[p] for p in ("rest", "moved", "edited")}) != 3:
                    raise ValueError("Identical control poses or missing edit")
            elif args.mode == "--lose-device" and i < args.cycles:
                self.loss()
            self.closed()
        return args.cycles

    def stress(self, args):
        self.setup(False)
        self.frame += 1
        self.capture("empty", "empty")
        first = self.expect("reserved")
        number(first, "firstSubmissionMs")
        reserved = number(first, "reserved", 1)
        cycle = duration = 0
        while cycle < args.cycles or duration < args.seconds * 1000:
            cycle += 1
            self.stage("stream", cycle)
            start = self.frame
            verify = cycle <= 2 or cycle % 60 == 0
            suffix = "" if cycle == 1 else "-latest"
            if verify:
                for offset, name, control in ((2, "rejected", "empty"), (4, "edited", "edited"),
                                              (5, "before-replacement", "initial"), (8, "pending", "initial"),
                                              (9, "published", "published")):
                    self.frame = start + offset
                    self.capture(name + suffix, control)
                if self.pixels["initial"] == self.pixels["published"] or self.pixels["edited"] == self.pixels["empty"]:
                    raise ValueError("Missing publication or edit")
            self.frame = start + 56
            self.capture("active" + suffix, "active")
            self.frame += 1
            self.capture("return" + suffix, "empty")
            if verify:
                now = self.memory()
                if cycle == 1:
                    settled = now
                elif now != settled:
                    raise ValueError("Live allocations changed on return")
            row = self.expect(cycle=cycle, frames=57, meshBytes=14 * 1327104, retiring=0, reserved=reserved)
            for key in ("cycleMs", "maxEditMs", "maxSubmissionMs", "loadWaitMs", "peakRetiring"):
                number(row, key)
            number(row, "editBytes", 2 * (4 << 20))
            duration = number(row, "elapsedMs", duration)
        if self.memory() != settled:
            raise ValueError("Final allocations changed")
        self.closed()
        return cycle


def check_manifest(path, args):
    with path.open("rb") as source:
        run = Evidence(source)
        try:
            run.inputs(args)
            cycles = run.stress(args) if args.mode == "--stress" else run.recovery(args)
            run.stage("passed", cycles)
            if source.read(1):
                raise ValueError("Unexpected events after final progress")
        except (ValueError, KeyError, TypeError, AttributeError) as error:
            raise ValueError(f"Manifest line {run.line}: {error}") from error
    for name, digest in run.captures.items():
        if file_hash(path.parent / name) != digest:
            raise ValueError(f"Capture hash mismatch: {name}")
    return dict(adapter=run.adapter, cycles=cycles, frames=run.frame, captures=len(run.captures),
                graphicsPeakBytes=run.peak, uploadPeakBytes=run.upload, readbackPeakBytes=run.readback,
                maxClosedHandles=run.max_handles)


def failure_details(path):
    """Keep the last completed stage and any diagnostic even after a truncated write."""
    details = {}
    try:
        with path.open("rb") as source:
            for entry in source:
                row = json.loads(entry)
                if isinstance(row, dict):
                    for key in ("stage", "cycle", "frame", "failure"):
                        if key in row:
                            details[key] = row[key]
    except (OSError, ValueError):
        pass
    return details


def watch(command, args, write):
    kernel = c.WinDLL("kernel32", use_last_error=True)
    manifest = args.output / "manifest.jsonl"
    dump = args.output.with_name(args.output.name + ".timeout.dmp")
    child = subprocess.Popen(command)
    try:
        # Keep CPython's original process handle throughout. Never reopen by PID.
        handle = HANDLE(int(child._handle))
        start = progress = time.monotonic()
        size = count = 0
        write(pid=child.pid, interval=args.interval, timeout=args.timeout, action=args.mode)
        while child.poll() is None:
            try:
                metrics = sample(kernel, handle)
            except OSError:
                if child.poll() is not None:
                    break
                raise
            try:
                with manifest.open("rb") as source:
                    current = source.seek(0, 2)
            except FileNotFoundError:
                current = 0
            now = time.monotonic()
            if current > size:
                progress, size = now, current
            count += 1
            write(elapsed=round(now - start, 3), idle=round(now - progress, 3),
                  manifestBytes=current, **metrics)
            if now - progress >= args.timeout and child.poll() is None:
                write(event="timeout", pid=child.pid)
                try:
                    dump_child(child, handle, dump)
                    write(dump=str(dump))
                except (OSError, ValueError) as error:
                    write(dumpError=str(error))
                finally:
                    if child.poll() is None:
                        child.terminate()
                    child.wait(timeout=10)
                write(status="timeout", childExit=child.returncode, **failure_details(manifest))
                return 124
            try:
                child.wait(timeout=args.interval)
            except subprocess.TimeoutExpired:
                pass
    finally:
        if child.poll() is None:
            child.terminate()
            child.wait(timeout=10)

    if child.returncode:
        write(status="child-error", childExit=child.returncode, **failure_details(manifest))
        return 1
    try:
        if not count:
            raise ValueError("No process samples")
        result = check_manifest(manifest, args)
    except (OSError, ValueError, KeyError, TypeError) as error:
        write(status="incomplete", childExit=0, error=str(error))
        return 2
    write(status="passed", childExit=0, samples=count, **result)
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--timeout", type=float, default=120, help="seconds without manifest growth (120)")
    parser.add_argument("--interval", type=float, default=0.25, help="seconds between samples (0.25)")
    parser.add_argument("executable", type=Path)
    parser.add_argument("adapter")
    parser.add_argument("output", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    for name in ("--recreate", "--lose-device", "--stress"):
        mode.add_argument(name, dest="mode", action="store_const", const=name)
    parser.add_argument("cycles", type=int)
    parser.add_argument("--seconds", type=int)
    parser.add_argument("--weight-stride", type=int, choices=(32, 48, 64))
    parser.add_argument("--shared-full", action="store_true", help="share repeated rows with the 64-byte shader")
    parser.add_argument("--fixed-rest", action="store_true", help="also share identical immutable rest rows")
    args = parser.parse_args()
    if args.weight_stride is not None and args.mode == "--stress":
        parser.error("--weight-stride requires --recreate or --lose-device")
    args.weight_stride = args.weight_stride or 64
    if args.shared_full and (args.mode == "--stress" or args.weight_stride != 64):
        parser.error("--shared-full requires a 64-byte recovery test")
    if args.fixed_rest and not args.shared_full:
        parser.error("--fixed-rest requires --shared-full")
    if sys.platform != "win32" or sys.implementation.name != "cpython" or c.sizeof(HANDLE) != 8:
        parser.error("Use 64-bit CPython on Windows")
    if not 0.01 <= args.interval <= 3600 or not math.isfinite(args.timeout) or args.interval >= args.timeout:
        parser.error("Choose an interval of 0.01 to 3600 seconds shorter than the timeout")
    if not 2 <= args.cycles <= 1_000_000:
        parser.error("Use 2 to 1000000 cycles")
    if args.seconds is not None and (args.mode != "--stress" or not 1 <= args.seconds <= 1_000_000):
        parser.error("--seconds requires --stress and a duration from 1 to 1000000")
    args.seconds = args.seconds or 0
    exe = args.executable.resolve(strict=True)
    if exe.name.lower() != "raysynapse-hardware-recovery.exe" or not exe.is_file():
        parser.error("Expected the standalone raysynapse-hardware-recovery.exe")
    if args.output.exists() or args.output.is_symlink():
        parser.error("Use a fresh output directory")
    args.output.parent.mkdir(exist_ok=True, parents=True)
    command = [str(exe), args.adapter, str(args.output), args.mode, str(args.cycles)]
    if args.seconds:
        command.extend(["--seconds", str(args.seconds)])
    elif args.mode != "--stress":
        command.extend(["--weight-stride", str(args.weight_stride)])
        if args.shared_full:
            command.append("--shared-full")
        if args.fixed_rest:
            command.append("--fixed-rest")
    log = args.output.with_name(args.output.name + ".watch.jsonl")
    print(f"Watchdog log: {log}", flush=True)
    with log.open("x", encoding="utf-8") as file:
        def write(**row):
            print(json.dumps(row), file=file, flush=True)
            if "status" in row:
                print(json.dumps(row), file=sys.stderr, flush=True)

        try:
            return watch(command, args, write)
        except (OSError, subprocess.SubprocessError, KeyboardInterrupt) as error:
            write(status="watch-error", error=str(error) or type(error).__name__)
            return 2


if __name__ == "__main__":
    try:
        sys.exit(main())
    except OSError as error:
        print(f"Watchdog failed: {error}", file=sys.stderr)
        sys.exit(2)
