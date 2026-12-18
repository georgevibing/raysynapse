import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import { GATES, toDisplay, toFinishedDisplay } from './finish-oracle.mjs';
import { compareTonePair, filmicCodeInterval, neutralHdrInterval } from './tone-check.mjs';

const STUDIO_FILMIC = Object.freeze({ filmic: true, temperature: 0, contrast: 1, saturation: 1, bloom: 0 });
const GAIN_PEAK_P = (Math.sqrt(0.67) - 0.3) / 2;

function mulberry32(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function checkEnclosure(linear) {
  const neutral = toDisplay(linear).map((v) => Math.round(255 * v));
  const filmicCodes = toFinishedDisplay(linear, STUDIO_FILMIC).map((v) => 255 * v);
  const { min, max } = filmicCodeInterval(neutral);
  assert.equal(min.length, 3);
  assert.equal(max.length, 3);
  for (let i = 0; i < 3; i++) {
    assert.ok(Number.isFinite(min[i]) && Number.isFinite(max[i]), `non-finite bound for ${neutral}`);
    assert.ok(min[i] >= 0 && min[i] <= max[i] && max[i] <= 255, `invalid range [${min[i]}, ${max[i]}]`);
    assert.ok(
      filmicCodes[i] >= min[i] && filmicCodes[i] <= max[i],
      `ch ${i} code ${filmicCodes[i]} outside [${min[i]}, ${max[i]}] for linear=${linear}, neutral=${neutral}`,
    );
    const q = Math.round(filmicCodes[i]);
    assert.ok(q >= Math.round(min[i]) && q <= Math.round(max[i]), `quantized ch ${i} ${q} outside rounded bounds`);
  }
  return { neutral, filmicCodes, min, max };
}

test('black, 254, and fully white boundary intervals', () => {
  const blackHdr = neutralHdrInterval([0, 0, 0]);
  assert.deepEqual(blackHdr.min, [0, 0, 0]);
  assert.ok(blackHdr.max.every((v) => Number.isFinite(v) && v > 0));
  const black = filmicCodeInterval([0, 0, 0]);
  assert.deepEqual(black.min, [0, 0, 0]);
  assert.ok(black.max.every((v) => Number.isFinite(v) && v > 0 && v < 1));
  checkEnclosure([0, 0, 0]);
  checkEnclosure([1e-4, 0, 1.5e-4]);

  const hdr254 = neutralHdrInterval([254, 254, 254]);
  assert.ok(hdr254.min.every((v) => Number.isFinite(v) && v > 70));
  assert.ok(hdr254.max.every((v) => Number.isFinite(v) && v < 225));
  const f254 = filmicCodeInterval([254, 254, 254]);
  assert.ok(f254.min.every((v) => Number.isFinite(v) && v > 200));
  assert.ok(f254.max.every((v) => Number.isFinite(v) && v < 255));
  // The neutral 254 bin starts at about 74.02176, just above the integer 74.
  assert.deepEqual(checkEnclosure([74, 223, 223]).neutral, [253, 254, 254]);
  for (const rgb of [[75, 223, 223], [223, 75, 150], [120, 120, 120]]) {
    assert.deepEqual(checkEnclosure(rgb).neutral, [254, 254, 254]);
  }

  const whiteHdr = neutralHdrInterval([255, 255, 255]);
  assert.ok(whiteHdr.min.every((v) => Number.isFinite(v) && v > 223));
  assert.deepEqual(whiteHdr.max, [Infinity, Infinity, Infinity]);
  const white = filmicCodeInterval([255, 255, 255]);
  assert.deepEqual(white.max, [255, 255, 255]);
  assert.ok(white.min.every((v) => Number.isFinite(v) && v > 185 && v < 190));
  for (const rgb of [[224, 65504, 65504], [65504, 224, 65504], [65504, 65504, 65504], [224, 224, 224]]) {
    assert.deepEqual(checkEnclosure(rgb).neutral, [255, 255, 255]);
  }
});

test('shoulder gain turning point is conservatively enclosed', () => {
  const { min: lo, max: hi } = neutralHdrInterval([60, 125, 125]);
  assert.ok(lo[1] < GAIN_PEAK_P && GAIN_PEAK_P < hi[1], 'neutral 125 must straddle turning point');
  const peakSample = [hi[0] - 1e-12, GAIN_PEAK_P, GAIN_PEAK_P];
  const { neutral, filmicCodes, max } = checkEnclosure(peakSample);
  assert.deepEqual(neutral, [60, 125, 125]);
  const atLo = 255 * toFinishedDisplay([hi[0] - 1e-12, lo[1], lo[1]], STUDIO_FILMIC)[0];
  const atHi = 255 * toFinishedDisplay([hi[0] - 1e-12, hi[1], hi[1]], STUDIO_FILMIC)[0];
  assert.ok(filmicCodes[0] > Math.max(atLo, atHi), 'interior turning point must exceed endpoint gains');
  assert.ok(max[0] >= filmicCodes[0]);

  for (const rgb of [
    [0.05, GAIN_PEAK_P, GAIN_PEAK_P],
    [0.12, GAIN_PEAK_P, 0.02],
    [GAIN_PEAK_P, 0.255, 0.01],
    [0.08, 0.256, 0.261],
  ]) {
    checkEnclosure(rgb);
  }
});

test('chromatic channel permutation equivariance', () => {
  const perms = [[0, 1, 2], [0, 2, 1], [1, 0, 2], [1, 2, 0], [2, 0, 1], [2, 1, 0]];
  for (const rgb of [[0, 128, 255], [12, 125, 254], [255, 60, 190], [1, 200, 255]]) {
    const base = filmicCodeInterval(rgb);
    for (const p of perms) {
      const got = filmicCodeInterval(p.map((k) => rgb[k]));
      assert.deepEqual(got.min, p.map((k) => base.min[k]));
      assert.deepEqual(got.max, p.map((k) => base.max[k]));
    }
  }
});

test('random log-spaced scenes and falsification rejection beyond 2-code bound', () => {
  const rand = mulberry32(0x1a1ff62);
  const logSample = () => 10 ** (-5 + rand() * 9.8); // ~1e-5 to ~63095 (< 65504)
  for (let n = 0; n < 2000; n++) {
    let rgb;
    if (n % 5 === 0) {
      const v = logSample();
      rgb = [v, v, v];
    } else if (n % 5 === 1) {
      rgb = [0, logSample(), logSample()];
    } else {
      rgb = [logSample(), logSample(), logSample()];
    }
    checkEnclosure(rgb);
  }

  // Incompatible filmic pixel beyond GATES.maxSdrCodeError (2 codes) rejects the pair.
  const { min, max } = filmicCodeInterval([128, 128, 128]);
  const badFilmic = [Math.floor(min[0]) - GATES.maxSdrCodeError - 1, Math.round(min[1]), Math.round(max[2])];
  const violation = Math.max(...badFilmic.map((c, i) => Math.max(0, min[i] - c, c - max[i])));
  assert.ok(violation > GATES.maxSdrCodeError);
});

test('invalid inputs throw RangeError', () => {
  const bad = [
    undefined, null, {}, '128,128,128', 128, [], [0, 0], [0, 0, 0, 0],
    [-1, 0, 0], [0, 256, 0], [0, 0, 12.5], [NaN, 0, 0], [Infinity, 0, 0],
    [-Infinity, 0, 0], ['0', 0, 0], [null, 0, 0],
  ];
  for (const input of bad) {
    assert.throws(() => neutralHdrInterval(input), RangeError);
    assert.throws(() => filmicCodeInterval(input), RangeError);
  }
});

test('a mismatched pixel is localized and the original pair recovers', () => {
  const neutral = { width: 2, height: 1, data: Uint8Array.of(0, 0, 0, 255, 255, 255, 255, 255) };
  const filmic = { ...neutral, data: neutral.data.slice() };
  const original = compareTonePair(neutral, filmic);
  assert.equal(original.widePixels, 1);
  assert.equal(original.rejectedPixels, 0);
  filmic.data[5] = 0;
  const mismatch = compareTonePair(neutral, filmic);
  assert.equal(mismatch.rejectedPixels, 1);
  assert.deepEqual(mismatch.worst, { x: 1, y: 0 });
  filmic.data[5] = 255;
  assert.deepEqual(compareTonePair(neutral, filmic), original);
  assert.throws(() => compareTonePair(neutral, { ...filmic, width: 1, height: 2 }), /sizes/);
  assert.throws(() => compareTonePair(neutral, { ...filmic, data: new Uint8Array(2) }), /bytes/);
});

test('tone checker rejects an empty invocation instead of silently passing', () => {
  const script = fileURLToPath(new URL('./tone-check.mjs', import.meta.url));
  const result = spawnSync(process.execPath, [script], { encoding: 'utf8' });
  assert.equal(result.status, 2);
  assert.match(result.stderr, /Usage: node tone-check/);
});
