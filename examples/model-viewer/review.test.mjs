import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { mkdtempSync, readFileSync, realpathSync, rmSync, statSync, utimesSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import test from 'node:test';
import { deflateSync } from 'node:zlib';
import {
  DEFAULT_TIMING_BUDGET,
  EXIT_CODES,
  ONE_GIB,
  compareMotionSequence,
  compareRgbaBuffers,
  compareTemporalStep,
  decodePngRgba,
  evaluatePreflight,
  gradeTiming,
  runReview,
  srgbByteToLinear,
} from './review.mjs';

const reviewScript = resolve(import.meta.dirname, 'review.mjs');
const reviewScriptStat = statSync(reviewScript);
const reviewScriptSha256 = createHash('sha256').update(readFileSync(reviewScript)).digest('hex');

function sandbox(t) {
  const temp = realpathSync(tmpdir());
  const dir = mkdtempSync(join(temp, 'viewer-review-test-'));
  t.after(() => {
    assert.equal(dirname(realpathSync(dir)), temp);
    rmSync(dir, { recursive: true, force: true });
  });
  return dir;
}

function makeRgba(width, height, fill = [64, 96, 128, 255]) {
  const data = new Uint8Array(width * height * 4);
  for (let i = 0; i < data.length; i += 4) {
    data[i] = fill[0];
    data[i + 1] = fill[1];
    data[i + 2] = fill[2];
    data[i + 3] = fill[3];
  }
  return { width, height, data };
}

function setPixel(img, x, y, rgba) {
  const o = (y * img.width + x) * 4;
  img.data[o] = rgba[0];
  img.data[o + 1] = rgba[1];
  img.data[o + 2] = rgba[2];
  img.data[o + 3] = rgba[3];
}

function makeMovingFrame(width, height, shiftX, brightnessOffset = 0) {
  const img = makeRgba(width, height, [20, 30, 40, 255]);
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const band = ((x - shiftX + width * 10) % width) < Math.max(2, width >> 2);
      const v = Math.max(0, Math.min(255, (band ? 180 : 40) + brightnessOffset));
      setPixel(img, x, y, [v, Math.min(255, v + 10), Math.max(0, v - 10), 255]);
    }
  }
  return img;
}

const CRC_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; ++n) {
    let c = n;
    for (let k = 0; k < 8; ++k) c = (c & 1) !== 0 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    table[n] = c >>> 0;
  }
  return table;
})();

function crc32(bytes) {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; ++i) {
    c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

function pngChunk(type, payload) {
  const out = new Uint8Array(12 + payload.length);
  const view = new DataView(out.buffer);
  view.setUint32(0, payload.length, false);
  for (let i = 0; i < 4; ++i) out[4 + i] = type.charCodeAt(i);
  out.set(payload, 8);
  view.setUint32(8 + payload.length, crc32(out.subarray(4, 8 + payload.length)), false);
  return out;
}

function encodePng(img, { colorType = 6, filterType = 0 } = {}) {
  const bpp = colorType === 6 ? 4 : 3;
  const stride = img.width * bpp;
  const src = new Uint8Array(img.height * stride);
  if (bpp === 4) {
    src.set(img.data);
  } else {
    for (let i = 0, s = 0, d = 0; i < img.width * img.height; ++i, s += 4, d += 3) {
      src[d] = img.data[s];
      src[d + 1] = img.data[s + 1];
      src[d + 2] = img.data[s + 2];
    }
  }

  const raw = new Uint8Array(img.height * (stride + 1));
  const paeth = (a, b, c) => {
    const p = a + b - c;
    const pa = Math.abs(p - a);
    const pb = Math.abs(p - b);
    const pc = Math.abs(p - c);
    if (pa <= pb && pa <= pc) return a;
    return pb <= pc ? b : c;
  };
  for (let y = 0; y < img.height; ++y) {
    const outRow = y * (stride + 1);
    const row = y * stride;
    const prev = (y - 1) * stride;
    raw[outRow] = filterType;
    for (let x = 0; x < stride; ++x) {
      const cur = src[row + x];
      const left = x >= bpp ? src[row + x - bpp] : 0;
      const up = y > 0 ? src[prev + x] : 0;
      const upLeft = y > 0 && x >= bpp ? src[prev + x - bpp] : 0;
      let enc = cur;
      if (filterType === 1) enc = (cur - left) & 0xff;
      else if (filterType === 2) enc = (cur - up) & 0xff;
      else if (filterType === 3) enc = (cur - ((left + up) >> 1)) & 0xff;
      else if (filterType === 4) enc = (cur - paeth(left, up, upLeft)) & 0xff;
      raw[outRow + 1 + x] = enc;
    }
  }

  const ihdr = new Uint8Array(13);
  const ihdrView = new DataView(ihdr.buffer);
  ihdrView.setUint32(0, img.width, false);
  ihdrView.setUint32(4, img.height, false);
  ihdr[8] = 8;
  ihdr[9] = colorType;
  const sig = new Uint8Array([137, 80, 78, 71, 13, 10, 26, 10]);
  const c1 = pngChunk('IHDR', ihdr);
  const c2 = pngChunk('IDAT', deflateSync(raw));
  const c3 = pngChunk('IEND', new Uint8Array(0));
  const png = new Uint8Array(sig.length + c1.length + c2.length + c3.length);
  let off = 0;
  for (const part of [sig, c1, c2, c3]) {
    png.set(part, off);
    off += part.length;
  }
  return png;
}

function makeGoodTiming({
  gpuBase = 11.5,
  cpuBase = 1.6,
  gpuBytes = 256 * 1024 * 1024,
  frameCount = DEFAULT_TIMING_BUDGET.minMeasuredFrames,
  warmupFrames = DEFAULT_TIMING_BUDGET.minWarmupFrames,
} = {}) {
  const orders = [
    ['reference', 'candidate'],
    ['candidate', 'reference'],
    ['reference', 'candidate'],
  ];
  return {
    gpuBytes,
    gpuSource: 'd3d12-timestamp-query',
    trials: orders.map((order, tIdx) => ({
      id: `trial-${tIdx + 1}`,
      order,
      warmupFrames,
      gpuMs: Array.from({ length: frameCount }, (_, i) => gpuBase + ((i + tIdx) % 10) * 0.15),
      cpuSubmitMs: Array.from({ length: frameCount }, (_, i) => cpuBase + ((i + tIdx) % 5) * 0.1),
    })),
  };
}

function makeGoodPreflight() {
  const base = makeRgba(8, 8, [60, 80, 100, 255]);
  const camAfter = makeRgba(8, 8, [60, 80, 100, 255]);
  setPixel(camAfter, 2, 3, [140, 80, 100, 255]);
  const tickAfter = makeRgba(8, 8, [60, 80, 100, 255]);
  setPixel(tickAfter, 4, 4, [60, 150, 100, 255]);
  const featOff = makeRgba(8, 8, [60, 80, 100, 255]);
  setPixel(featOff, 1, 1, [60, 80, 210, 255]);

  return {
    entryPoints: [
      {
        name: 'model-viewer',
        path: reviewScript,
        exists: true,
        expectedRevision: 'a431ea6',
        actualRevision: 'a431ea6',
        expectedSha256: reviewScriptSha256,
        actualSha256: reviewScriptSha256,
        mtimeMs: reviewScriptStat.mtimeMs,
        sourceMaxMtimeMs: reviewScriptStat.mtimeMs - 1000,
      },
    ],
    target: {
      adapterType: 'hardware',
      expected: { backend: 'd3d12', quality: 'standard', width: 8, height: 8 },
      actual: { backend: 'd3d12', quality: 'standard', width: 8, height: 8 },
    },
    evidence: {
      camera: { before: makeRgba(8, 8, [60, 80, 100, 255]), after: camAfter },
      tick: { before: makeRgba(8, 8, [60, 80, 100, 255]), after: tickAfter },
      featureOff: { enabled: base, disabled: featOff },
    },
  };
}

test('compareRgbaBuffers measures exact RGB code error, p95, worst coordinate, and linear PSNR', () => {
  const ref = makeRgba(10, 10, [100, 100, 100, 255]);
  const same = makeRgba(10, 10, [100, 100, 100, 255]);
  const exact = compareRgbaBuffers(ref, same);
  assert.equal(exact.identical, true);
  assert.equal(exact.maxAbsRgb, 0);
  assert.equal(exact.p95AbsRgb, 0);
  assert.equal(exact.meanAbsRgb, 0);
  assert.equal(exact.linearPsnrDb, Infinity);

  const cand = makeRgba(10, 10, [100, 100, 100, 255]);
  // 5 pixels with diff 2, 1 pixel with diff 20 -> 94 zeros, 5 twos, 1 twenty => p95 (95th of 100) is 2.
  for (let x = 0; x < 5; ++x) setPixel(cand, x, 0, [102, 100, 100, 255]);
  setPixel(cand, 7, 4, [120, 105, 95, 255]);

  const m = compareRgbaBuffers(ref, cand);
  assert.equal(m.identical, false);
  assert.equal(m.maxAbsRgb, 20);
  assert.equal(m.p95AbsRgb, 2);
  assert.equal(m.worstCoordinate.x, 7);
  assert.equal(m.worstCoordinate.y, 4);
  assert.deepEqual(m.worstCoordinate.rgbError, [20, 5, 5]);

  // Hand-verify linear PSNR using IEC sRGB-to-linear transfer.
  const d2 = srgbByteToLinear(102) - srgbByteToLinear(100);
  const d20 = srgbByteToLinear(120) - srgbByteToLinear(100);
  const d5p = srgbByteToLinear(105) - srgbByteToLinear(100);
  const d5m = srgbByteToLinear(95) - srgbByteToLinear(100);
  const expectedMse = (5 * d2 * d2 + d20 * d20 + d5p * d5p + d5m * d5m) / (100 * 3);
  const expectedPsnr = -10 * Math.log10(expectedMse);
  assert(Math.abs(m.linearPsnrDb - expectedPsnr) < 1e-12);
});

test('decodePngRgba decodes 8-bit RGB and RGBA PNGs across all five scanline filters', () => {
  const img = makeMovingFrame(12, 9, 3);
  for (const colorType of [2, 6]) {
    for (const filterType of [0, 1, 2, 3, 4]) {
      const png = encodePng(img, { colorType, filterType });
      const decoded = decodePngRgba(png);
      assert.equal(decoded.width, img.width);
      assert.equal(decoded.height, img.height);
      assert.deepEqual(decoded.data, img.data);
    }
  }
});

test('signed temporal difference error detects lagging/drifting motion and rejects frozen frames', () => {
  const refFrames = [makeMovingFrame(16, 8, 0), makeMovingFrame(16, 8, 2), makeMovingFrame(16, 8, 4)];
  const goodCand = [makeMovingFrame(16, 8, 0), makeMovingFrame(16, 8, 2), makeMovingFrame(16, 8, 4)];
  const pass = compareMotionSequence(refFrames, goodCand);
  assert.equal(pass.maxTemporalAbsError, 0);
  assert.equal(pass.worstSignedTemporalError, 0);
  assert(pass.steps[0].refMotionMaxAbs > 0);

  // Candidate lags behind on step 0->1 (moves by 1px instead of 2px) -> non-zero signed temporal error.
  const laggedCand = [makeMovingFrame(16, 8, 0), makeMovingFrame(16, 8, 1), makeMovingFrame(16, 8, 4)];
  const step = compareTemporalStep(refFrames[0], refFrames[1], laggedCand[0], laggedCand[1]);
  assert(step.maxAbsError > 100);
  assert.notEqual(step.worstSignedError, 0);
  assert.equal(Math.abs(step.worstSignedError), step.maxAbsError);

  const reviewFail = runReview({
    preflight: makeGoodPreflight(),
    motion: [{ id: 'orbit', reference: refFrames, candidate: laggedCand }],
  });
  assert.equal(reviewFail.ok, false);
  assert.equal(reviewFail.exitCode, EXIT_CODES.IMAGE_FAILED);
  assert(reviewFail.failures.some((f) => f.code === 'TEMPORAL_MAX_ERROR_EXCEEDED'));

  // Frozen consecutive frame in candidate sequence must be rejected as REPEATED_MOTION_FRAME.
  const frozenCand = [makeMovingFrame(16, 8, 0), makeMovingFrame(16, 8, 0), makeMovingFrame(16, 8, 4)];
  assert.throws(() => compareMotionSequence(refFrames, frozenCand), (err) => err.code === 'REPEATED_MOTION_FRAME');
});

test('rejects invalid sizes, mismatched dimensions, repeated pairs, and missing samples', () => {
  assert.throws(
    () => compareRgbaBuffers({ width: 0, height: 4, data: new Uint8Array(0) }, makeRgba(4, 4)),
    (err) => err.code === 'INVALID_IMAGE_SIZE',
  );
  assert.throws(
    () => compareRgbaBuffers({ width: 4, height: 4, data: new Uint8Array(10) }, makeRgba(4, 4)),
    (err) => err.code === 'INVALID_IMAGE_SIZE',
  );
  assert.throws(
    () => compareRgbaBuffers(makeRgba(4, 4), makeRgba(4, 5)),
    (err) => err.code === 'IMAGE_SIZE_MISMATCH',
  );

  // Same buffer reused as both reference and candidate -> REPEATED_PAIR.
  const shared = makeRgba(8, 8);
  const selfPair = runReview({
    preflight: makeGoodPreflight(),
    images: [{ id: 'self', reference: shared, candidate: shared }],
  });
  assert.equal(selfPair.ok, false);
  assert.equal(selfPair.exitCode, EXIT_CODES.INVALID_INPUT);
  assert(selfPair.failures.some((f) => f.code === 'REPEATED_PAIR'));

  // Duplicate pair ID -> REPEATED_PAIR.
  const dupId = runReview({
    preflight: makeGoodPreflight(),
    images: [
      { id: 'shot-1', reference: makeRgba(8, 8), candidate: makeRgba(8, 8) },
      { id: 'shot-1', reference: makeRgba(8, 8), candidate: makeRgba(8, 8) },
    ],
  });
  assert.equal(dupId.exitCode, EXIT_CODES.INVALID_INPUT);
  assert(dupId.failures.some((f) => f.code === 'REPEATED_PAIR'));

  // Empty manifest (missing samples) -> INVALID_INPUT.
  const empty = runReview({ preflight: makeGoodPreflight() });
  assert.equal(empty.exitCode, EXIT_CODES.INVALID_INPUT);
  assert(empty.failures.some((f) => f.code === 'MISSING_SAMPLES'));
});

test('timing grading enforces 3 warmed alternating 360-frame trials, budgets, p99 spikes, and never infers GPU from CPU', () => {
  const good = gradeTiming(makeGoodTiming());
  assert.equal(good.ok, true);
  assert.equal(good.summary.trialCount, 3);
  assert.equal(good.summary.totalMeasuredFrames, 1080);

  // GPU p95 overrun (> 16.67 ms)
  const gpuP95Fail = gradeTiming(makeGoodTiming({ gpuBase: 16.7 }));
  assert.equal(gpuP95Fail.ok, false);
  assert.equal(gpuP95Fail.invalidInput, false);
  assert(gpuP95Fail.failures.some((f) => f.code === 'GPU_P95_OVER_BUDGET'));

  // GPU p99 spike overrun (>= 20 ms) while p95 stays comfortably below 16.67 ms!
  const p99Spike = makeGoodTiming({ gpuBase: 11.0 });
  // 4 frames out of 360 at 20.0 ms pushes nearest-rank p99 (357th of 360) to exactly 20.0 ms (violates < 20).
  for (let i = 0; i < 4; ++i) p99Spike.trials[1].gpuMs[i] = 20.0;
  const gpuP99Fail = gradeTiming(p99Spike);
  assert.equal(gpuP99Fail.ok, false);
  assert(gpuP99Fail.summary.gpu.medianP95Ms <= 16.67);
  assert(gpuP99Fail.failures.some((f) => f.code === 'GPU_P99_OVER_BUDGET'));

  // CPU submit p95 overrun (> 4 ms) and p99 overrun (> 8 ms)
  const cpuP95Fail = gradeTiming(makeGoodTiming({ cpuBase: 4.1 }));
  assert.equal(cpuP95Fail.ok, false);
  assert(cpuP95Fail.failures.some((f) => f.code === 'CPU_SUBMIT_P95_OVER_BUDGET'));

  const cpuP99Input = makeGoodTiming({ cpuBase: 1.5 });
  for (let i = 0; i < 4; ++i) cpuP99Input.trials[2].cpuSubmitMs[i] = 8.1;
  const cpuP99Fail = gradeTiming(cpuP99Input);
  assert.equal(cpuP99Fail.ok, false);
  assert(cpuP99Fail.failures.some((f) => f.code === 'CPU_SUBMIT_P99_OVER_BUDGET'));

  // GPU memory at exact 1 GiB fails (< 1 GiB required)
  const memFail = gradeTiming(makeGoodTiming({ gpuBytes: ONE_GIB }));
  assert.equal(memFail.ok, false);
  assert(memFail.failures.some((f) => f.code === 'GPU_BYTES_OVER_BUDGET'));

  // Missing GPU samples must NOT be inferred from CPU
  const missingGpu = makeGoodTiming();
  delete missingGpu.trials[0].gpuMs;
  const missingGpuRes = gradeTiming(missingGpu);
  assert.equal(missingGpuRes.ok, false);
  assert.equal(missingGpuRes.invalidInput, true);
  assert(missingGpuRes.failures.some((f) => f.code === 'MISSING_GPU_TIMING'));

  // Explicit inferred-from-CPU flag or CPU source must fail
  const inferredRes = gradeTiming({ ...makeGoodTiming(), gpuSource: 'cpu-submit-fallback' });
  assert.equal(inferredRes.ok, false);
  assert.equal(inferredRes.invalidInput, true);
  assert(inferredRes.failures.some((f) => f.code === 'GPU_INFERRED_FROM_CPU'));

  // Non-alternating trial order must fail
  const nonAlt = makeGoodTiming();
  nonAlt.trials[1].order = ['reference', 'candidate'];
  const nonAltRes = gradeTiming(nonAlt);
  assert.equal(nonAltRes.ok, false);
  assert.equal(nonAltRes.invalidInput, true);
  assert(nonAltRes.failures.some((f) => f.code === 'NON_ALTERNATING_ORDER'));

  // Unwarmed trial must fail
  const unwarmed = makeGoodTiming({ warmupFrames: 0 });
  const unwarmedRes = gradeTiming(unwarmed);
  assert.equal(unwarmedRes.ok, false);
  assert.equal(unwarmedRes.invalidInput, true);
  assert(unwarmedRes.failures.some((f) => f.code === 'UNWARMED_TRIAL'));
});

test('preflight fails early on stale entry points, target mismatch, and insensitive camera/tick/feature-off evidence', () => {
  const passingPayload = {
    images: [{ id: 'hero', reference: makeRgba(8, 8), candidate: makeRgba(8, 8) }],
    timing: makeGoodTiming(),
  };

  // 1. Stale entry point blocks acceptance even when images & timing pass (no false pass).
  const staleEp = makeGoodPreflight();
  staleEp.entryPoints[0].actualRevision = 'old-rev';
  const staleRes = runReview({ preflight: staleEp, ...passingPayload });
  assert.equal(staleRes.ok, false);
  assert.equal(staleRes.accepted, false);
  assert.equal(staleRes.stage, 'preflight');
  assert.equal(staleRes.exitCode, EXIT_CODES.PREFLIGHT_FAILED);
  assert.equal(staleRes.images.length, 0);
  assert.equal(staleRes.timing, null);
  assert(staleRes.failures.some((f) => f.code === 'STALE_ENTRY_POINT'));

  // 2. Target mismatch & software adapter rejection.
  const badTarget = makeGoodPreflight();
  badTarget.target.actual.quality = 'low';
  badTarget.target.adapterType = 'software';
  const targetRes = evaluatePreflight(badTarget);
  assert.equal(targetRes.ok, false);
  assert(targetRes.failures.some((f) => f.code === 'TARGET_MISMATCH'));
  assert(targetRes.failures.some((f) => f.code === 'INVALID_TARGET'));

  // 3. Camera-insensitive evidence (identical pixels) -> CAMERA_INSENSITIVE.
  const deadCam = makeGoodPreflight();
  deadCam.evidence.camera.after = makeRgba(8, 8, [60, 80, 100, 255]);
  const camRes = runReview({ preflight: deadCam, ...passingPayload });
  assert.equal(camRes.exitCode, EXIT_CODES.PREFLIGHT_FAILED);
  assert(camRes.failures.some((f) => f.code === 'CAMERA_INSENSITIVE'));

  // 4. Tick-insensitive evidence -> TICK_INSENSITIVE.
  const deadTick = makeGoodPreflight();
  deadTick.evidence.tick.after = makeRgba(8, 8, [60, 80, 100, 255]);
  const tickRes = runReview({ preflight: deadTick, ...passingPayload });
  assert.equal(tickRes.exitCode, EXIT_CODES.PREFLIGHT_FAILED);
  assert(tickRes.failures.some((f) => f.code === 'TICK_INSENSITIVE'));

  // 5. Disabled variant / feature-off insensitive evidence -> FEATURE_OFF_INSENSITIVE.
  const disabledVariant = makeGoodPreflight();
  disabledVariant.evidence.featureOff.disabled = makeRgba(8, 8, [60, 80, 100, 255]);
  const featRes = runReview({ preflight: disabledVariant, ...passingPayload });
  assert.equal(featRes.exitCode, EXIT_CODES.PREFLIGHT_FAILED);
  assert(featRes.failures.some((f) => f.code === 'FEATURE_OFF_INSENSITIVE'));
});

test('CLI runs manifest review, compare, timing, mtime staleness, and reports machine-readable exit codes', (t) => {
  const dir = sandbox(t);
  const srcFile = join(dir, 'main.cpp');
  const binFile = join(dir, 'model-viewer.exe');
  writeFileSync(srcFile, '// source\n');
  writeFileSync(binFile, 'binary-stub');
  // Set binary mtime newer than source.
  utimesSync(srcFile, 1_700_000_000, 1_700_000_000);
  utimesSync(binFile, 1_700_000_100, 1_700_000_100);
  const binHash = createHash('sha256').update(readFileSync(binFile)).digest('hex');

  const refImg = makeRgba(8, 8, [60, 80, 100, 255]);
  const candImg = makeRgba(8, 8, [60, 80, 100, 255]);
  const camAfter = makeRgba(8, 8, [60, 80, 100, 255]);
  setPixel(camAfter, 1, 2, [200, 80, 100, 255]);
  const tickAfter = makeRgba(8, 8, [60, 80, 100, 255]);
  setPixel(tickAfter, 3, 4, [60, 200, 100, 255]);
  const featOff = makeRgba(8, 8, [60, 80, 100, 255]);
  setPixel(featOff, 5, 6, [60, 80, 220, 255]);

  writeFileSync(join(dir, 'ref.rgba'), refImg.data);
  writeFileSync(join(dir, 'cand.png'), encodePng(candImg));
  writeFileSync(join(dir, 'cam-a.rgba'), refImg.data);
  writeFileSync(join(dir, 'cam-b.rgba'), camAfter.data);
  writeFileSync(join(dir, 'tick-a.rgba'), refImg.data);
  writeFileSync(join(dir, 'tick-b.rgba'), tickAfter.data);
  writeFileSync(join(dir, 'feat-on.rgba'), refImg.data);
  writeFileSync(join(dir, 'feat-off.rgba'), featOff.data);

  const manifest = {
    schemaVersion: 1,
    preflight: {
      entryPoints: [
        {
          name: 'viewer',
          path: 'model-viewer.exe',
          expectedRevision: 'a431ea6',
          actualRevision: 'a431ea6',
          expectedSha256: binHash,
          sourcePaths: ['main.cpp'],
        },
      ],
      target: {
        adapterType: 'hardware',
        expected: { backend: 'd3d12', quality: 'standard' },
        actual: { backend: 'd3d12', quality: 'standard' },
      },
      evidence: {
        camera: {
          before: { path: 'cam-a.rgba', width: 8, height: 8 },
          after: { path: 'cam-b.rgba', width: 8, height: 8 },
        },
        tick: {
          before: { path: 'tick-a.rgba', width: 8, height: 8 },
          after: { path: 'tick-b.rgba', width: 8, height: 8 },
        },
        featureOff: {
          enabled: { path: 'feat-on.rgba', width: 8, height: 8 },
          disabled: { path: 'feat-off.rgba', width: 8, height: 8 },
        },
      },
    },
    images: [
      {
        id: 'hero',
        reference: { path: 'ref.rgba', width: 8, height: 8 },
        candidate: { path: 'cand.png' },
      },
    ],
    timing: makeGoodTiming(),
  };

  const manifestPath = join(dir, 'manifest.json');
  const reportPath = join(dir, 'out', 'report.json');
  writeFileSync(manifestPath, JSON.stringify(manifest));

  // Passing review
  const passRun = spawnSync(process.execPath, [reviewScript, manifestPath, '--out', reportPath], {
    encoding: 'utf8',
  });
  assert.equal(passRun.status, EXIT_CODES.PASS, passRun.stderr);
  const passReport = JSON.parse(passRun.stdout);
  assert.equal(passReport.ok, true);
  assert.equal(passReport.accepted, true);
  assert.deepEqual(JSON.parse(readFileSync(reportPath, 'utf8')), passReport);

  // Stale binary (source newer than binary) -> fail early with EXIT_CODES.PREFLIGHT_FAILED
  utimesSync(srcFile, 1_700_000_200, 1_700_000_200);
  const staleRun = spawnSync(process.execPath, [reviewScript, manifestPath, '--compact'], {
    encoding: 'utf8',
  });
  assert.equal(staleRun.status, EXIT_CODES.PREFLIGHT_FAILED);
  const staleReport = JSON.parse(staleRun.stdout);
  assert.equal(staleReport.stage, 'preflight');
  assert.equal(staleReport.accepted, false);

  // Restore mtime and inject a deliberate image mismatch -> EXIT_CODES.IMAGE_FAILED
  utimesSync(srcFile, 1_700_000_000, 1_700_000_000);
  const badCand = makeRgba(8, 8, [60, 80, 100, 255]);
  setPixel(badCand, 3, 2, [140, 80, 100, 255]);
  writeFileSync(join(dir, 'cand.png'), encodePng(badCand));
  const imgFailRun = spawnSync(process.execPath, [reviewScript, manifestPath], { encoding: 'utf8' });
  assert.equal(imgFailRun.status, EXIT_CODES.IMAGE_FAILED);
  const imgFailReport = JSON.parse(imgFailRun.stdout);
  assert.equal(imgFailReport.images[0].metrics.worstCoordinate.x, 3);
  assert.equal(imgFailReport.images[0].metrics.worstCoordinate.y, 2);

  // Direct compare subcommand (self-comparison rejected as REPEATED_PAIR -> EXIT_CODES.INVALID_INPUT)
  const selfCompare = spawnSync(process.execPath, [reviewScript, 'compare', join(dir, 'cand.png'), join(dir, 'cand.png')], {
    encoding: 'utf8',
  });
  assert.equal(selfCompare.status, EXIT_CODES.INVALID_INPUT);

  // Direct timing subcommand failure -> EXIT_CODES.TIMING_FAILED
  const timingPath = join(dir, 'timing.json');
  writeFileSync(timingPath, JSON.stringify(makeGoodTiming({ gpuBase: 18.0 })));
  const timingFail = spawnSync(process.execPath, [reviewScript, 'timing', timingPath], { encoding: 'utf8' });
  assert.equal(timingFail.status, EXIT_CODES.TIMING_FAILED);

  // Unknown option -> EXIT_CODES.USAGE_ERROR
  const badFlag = spawnSync(process.execPath, [reviewScript, '--not-a-flag'], { encoding: 'utf8' });
  assert.equal(badFlag.status, EXIT_CODES.USAGE_ERROR);
});

test('gradeTiming red/green checks for gpuSource, positive GPU samples, unique IDs, fixed reversed cohort, and all-trial p95', () => {
  // 1. Missing or unknown gpuSource (red) vs known timestamp label (green)
  const missingSource = makeGoodTiming();
  delete missingSource.gpuSource;
  const missingSourceRes = gradeTiming(missingSource);
  assert.equal(missingSourceRes.ok, false);
  assert.equal(missingSourceRes.invalidInput, true);
  assert(missingSourceRes.failures.some((f) => f.code === 'MISSING_GPU_SOURCE'));

  const unknownSourceRes = gradeTiming({ ...makeGoodTiming(), gpuSource: 'custom-wall-clock' });
  assert.equal(unknownSourceRes.ok, false);
  assert.equal(unknownSourceRes.invalidInput, true);
  assert(unknownSourceRes.failures.some((f) => f.code === 'INVALID_GPU_SOURCE'));

  const knownSourceRes = gradeTiming({ ...makeGoodTiming(), gpuSource: 'vulkan-timestamp-query' });
  assert.equal(knownSourceRes.ok, true);

  // 2. All GPU samples 0 or single 0 GPU sample (red) vs strictly positive GPU samples (green)
  const allZeroGpu = makeGoodTiming();
  for (const trial of allZeroGpu.trials) {
    trial.gpuMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(0);
  }
  const allZeroRes = gradeTiming(allZeroGpu);
  assert.equal(allZeroRes.ok, false);
  assert.equal(allZeroRes.invalidInput, true);
  assert(allZeroRes.failures.some((f) => f.code === 'INVALID_SAMPLE'));

  const singleZeroGpu = makeGoodTiming();
  singleZeroGpu.trials[1].gpuMs[10] = 0;
  const singleZeroRes = gradeTiming(singleZeroGpu);
  assert.equal(singleZeroRes.ok, false);
  assert.equal(singleZeroRes.invalidInput, true);
  assert(singleZeroRes.failures.some((f) => f.code === 'INVALID_SAMPLE'));

  // 3. Three duplicated trial IDs (red) vs unique trial IDs (green)
  const dupIds = makeGoodTiming();
  dupIds.trials[0].id = 'dup';
  dupIds.trials[1].id = 'dup';
  dupIds.trials[2].id = 'dup';
  const dupIdsRes = gradeTiming(dupIds);
  assert.equal(dupIdsRes.ok, false);
  assert.equal(dupIdsRes.invalidInput, true);
  assert(dupIdsRes.failures.some((f) => f.code === 'DUPLICATE_TRIAL_ID'));

  // 4. Drifting cohort order [A,B0]->[A,B1]->[A,B2] (red) vs fixed cohort reversed (green)
  const driftingCohort = makeGoodTiming();
  driftingCohort.trials[0].order = ['A', 'B0'];
  driftingCohort.trials[1].order = ['A', 'B1'];
  driftingCohort.trials[2].order = ['A', 'B2'];
  const driftingRes = gradeTiming(driftingCohort);
  assert.equal(driftingRes.ok, false);
  assert.equal(driftingRes.invalidInput, true);
  assert(driftingRes.failures.some((f) => f.code === 'NON_ALTERNATING_ORDER'));

  const fixedReversed = makeGoodTiming();
  fixedReversed.trials[0].order = ['A', 'B', 'C'];
  fixedReversed.trials[1].order = ['C', 'B', 'A'];
  fixedReversed.trials[2].order = ['A', 'B', 'C'];
  assert.equal(gradeTiming(fixedReversed).ok, true);

  // 5. Constant trial p95 [5, 17, 5] ms must fail all-trial p95 check (red) vs [5, 16.5, 5] ms (green)
  const spikeTrial = makeGoodTiming();
  spikeTrial.trials[0].gpuMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(5);
  spikeTrial.trials[1].gpuMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(17);
  spikeTrial.trials[2].gpuMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(5);
  const spikeTrialRes = gradeTiming(spikeTrial);
  assert.equal(spikeTrialRes.ok, false);
  assert.equal(spikeTrialRes.invalidInput, false);
  assert.equal(spikeTrialRes.summary.gpu.medianP95Ms, 5);
  assert.equal(spikeTrialRes.summary.gpu.maxTrialP95Ms, 17);
  assert(spikeTrialRes.failures.some((f) => f.code === 'GPU_P95_OVER_BUDGET'));

  const withinBudgetTrial = makeGoodTiming();
  withinBudgetTrial.trials[0].gpuMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(5);
  withinBudgetTrial.trials[1].gpuMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(16.5);
  withinBudgetTrial.trials[2].gpuMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(5);
  assert.equal(gradeTiming(withinBudgetTrial).ok, true);

  const cpuSpikeTrial = makeGoodTiming();
  cpuSpikeTrial.trials[0].cpuSubmitMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(1);
  cpuSpikeTrial.trials[1].cpuSubmitMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(5);
  cpuSpikeTrial.trials[2].cpuSubmitMs = new Array(DEFAULT_TIMING_BUDGET.minMeasuredFrames).fill(1);
  const cpuSpikeRes = gradeTiming(cpuSpikeTrial);
  assert.equal(cpuSpikeRes.ok, false);
  assert(cpuSpikeRes.failures.some((f) => f.code === 'CPU_SUBMIT_P95_OVER_BUDGET'));
});

test('evaluatePreflight red/green checks for empty entryPoints/target, spoofed files, and synthetic/repeated evidence', () => {
  // Green baseline
  assert.equal(evaluatePreflight(makeGoodPreflight()).ok, true);

  // 1. entryPoints: [{}] (red)
  const emptyEntry = makeGoodPreflight();
  emptyEntry.entryPoints = [{}];
  const emptyEntryRes = evaluatePreflight(emptyEntry);
  assert.equal(emptyEntryRes.ok, false);
  assert(emptyEntryRes.failures.some((f) => f.code === 'MISSING_ENTRY_POINT'));

  // 2. target: {} (red)
  const emptyTarget = makeGoodPreflight();
  emptyTarget.target = {};
  const emptyTargetRes = evaluatePreflight(emptyTarget);
  assert.equal(emptyTargetRes.ok, false);
  assert(emptyTargetRes.failures.some((f) => f.code === 'MISSING_TARGET'));
  assert(emptyTargetRes.failures.some((f) => f.code === 'INVALID_TARGET'));

  // 3. Spoofed non-existent entryPoint file via runReview must fail disk hydration (red)
  const spoofed = makeGoodPreflight();
  spoofed.entryPoints[0].path = 'does-not-exist-viewer.exe';
  const spoofedRes = runReview({
    preflight: spoofed,
    images: [{ id: 'hero', reference: makeRgba(8, 8), candidate: makeRgba(8, 8) }],
  });
  assert.equal(spoofedRes.ok, false);
  assert.equal(spoofedRes.exitCode, EXIT_CODES.PREFLIGHT_FAILED);
  assert(spoofedRes.failures.some((f) => f.code === 'MISSING_ENTRY_POINT'));

  // 4. Synthetic 1x1 pair repeated for camera/tick/feature (red)
  const tinyA = makeRgba(1, 1, [0, 0, 0, 255]);
  const tinyB = makeRgba(1, 1, [255, 255, 255, 255]);
  const tinyPreflight = makeGoodPreflight();
  delete tinyPreflight.target.expected.width;
  delete tinyPreflight.target.expected.height;
  delete tinyPreflight.target.actual.width;
  delete tinyPreflight.target.actual.height;
  tinyPreflight.evidence = {
    camera: { before: tinyA, after: tinyB },
    tick: { before: makeRgba(1, 1, [0, 0, 0, 255]), after: makeRgba(1, 1, [255, 255, 255, 255]) },
    featureOff: { enabled: makeRgba(1, 1, [0, 0, 0, 255]), disabled: makeRgba(1, 1, [255, 255, 255, 255]) },
  };
  const tinyRes = evaluatePreflight(tinyPreflight);
  assert.equal(tinyRes.ok, false);
  assert(tinyRes.failures.some((f) => f.code === 'INVALID_EVIDENCE'));

  // 5. Distinct-buffer 8x8 pair with identical pixel content repeated across camera/tick/featureOff (red)
  const repeated8x8 = makeGoodPreflight();
  const makeCloneB = () => {
    const img = makeRgba(8, 8, [60, 80, 100, 255]);
    setPixel(img, 2, 3, [140, 80, 100, 255]);
    return img;
  };
  repeated8x8.evidence = {
    camera: { before: makeRgba(8, 8, [60, 80, 100, 255]), after: makeCloneB() },
    tick: { before: makeRgba(8, 8, [60, 80, 100, 255]), after: makeCloneB() },
    featureOff: { enabled: makeRgba(8, 8, [60, 80, 100, 255]), disabled: makeCloneB() },
  };
  const repeatedRes = evaluatePreflight(repeated8x8);
  assert.equal(repeatedRes.ok, false);
  assert(repeatedRes.failures.some((f) => f.code === 'REPEATED_EVIDENCE'));
});

test('decodePngRgba enforces CRC verification, chunk bounds, dimension caps, and bounded inflation', () => {
  const validImg = makeMovingFrame(8, 8, 2);
  const validPng = encodePng(validImg);
  assert.deepEqual(decodePngRgba(validPng).data, validImg.data);

  // 1. Corrupt CRC byte in IDAT chunk (red)
  const badCrc = validPng.slice();
  badCrc[badCrc.length - 13] ^= 0xff;
  assert.throws(() => decodePngRgba(badCrc), (err) => err.code === 'INVALID_PNG' && /CRC/.test(err.message));

  // 2. Chunk length overflowing buffer bounds (red)
  const badBounds = validPng.slice();
  new DataView(badBounds.buffer).setUint32(8, 0x7fffffff, false);
  assert.throws(() => decodePngRgba(badBounds), (err) => err.code === 'INVALID_PNG');

  // 3. Oversized dimensions in IHDR rejected before allocation (red)
  const hugeIhdr = new Uint8Array(13);
  const hugeView = new DataView(hugeIhdr.buffer);
  hugeView.setUint32(0, 100_000, false);
  hugeView.setUint32(4, 100_000, false);
  hugeIhdr[8] = 8;
  hugeIhdr[9] = 6;
  const sig = new Uint8Array([137, 80, 78, 71, 13, 10, 26, 10]);
  const hugeC1 = pngChunk('IHDR', hugeIhdr);
  const hugeC2 = pngChunk('IDAT', deflateSync(new Uint8Array(5)));
  const hugeC3 = pngChunk('IEND', new Uint8Array(0));
  const hugePng = new Uint8Array(sig.length + hugeC1.length + hugeC2.length + hugeC3.length);
  let off = 0;
  for (const part of [sig, hugeC1, hugeC2, hugeC3]) {
    hugePng.set(part, off);
    off += part.length;
  }
  assert.throws(() => decodePngRgba(hugePng), (err) => err.code === 'INVALID_IMAGE_SIZE');

  // 4. Zip-bomb IDAT inflating beyond expected scanline bytes capped by maxOutputLength (red)
  const bombIhdr = new Uint8Array(13);
  const bombView = new DataView(bombIhdr.buffer);
  bombView.setUint32(0, 1, false);
  bombView.setUint32(4, 1, false);
  bombIhdr[8] = 8;
  bombIhdr[9] = 6;
  const bombC1 = pngChunk('IHDR', bombIhdr);
  const bombC2 = pngChunk('IDAT', deflateSync(new Uint8Array(1024 * 1024)));
  const bombC3 = pngChunk('IEND', new Uint8Array(0));
  const bombPng = new Uint8Array(sig.length + bombC1.length + bombC2.length + bombC3.length);
  off = 0;
  for (const part of [sig, bombC1, bombC2, bombC3]) {
    bombPng.set(part, off);
    off += part.length;
  }
  assert.throws(() => decodePngRgba(bombPng), (err) => err.code === 'INVALID_PNG');
});
