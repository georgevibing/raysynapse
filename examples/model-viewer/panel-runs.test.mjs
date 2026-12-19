import test from 'node:test';
import assert from 'node:assert/strict';
import { panelRuns } from './panel-runs.mjs';

function makeRgba(width, height, pixelFn) {
  const rgba = new Uint8Array(width * height * 4);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const [r, g, b, a = 255] = pixelFn(x, y);
      const i = (y * width + x) * 4;
      rgba[i] = r;
      rgba[i + 1] = g;
      rgba[i + 2] = b;
      rgba[i + 3] = a;
    }
  }
  return rgba;
}

function assertExactCoverage(width, height, rgba, groups) {
  const counts = new Uint16Array(width * height);
  const rebuilt = new Uint8Array(width * height * 4);
  for (const group of groups) {
    assert.equal(group.rgb.length, 3);
    const [r, g, b] = group.rgb;
    for (const [x, y, w, h] of group.rects) {
      assert.ok(Number.isInteger(x) && x >= 0);
      assert.ok(Number.isInteger(y) && y >= 0);
      assert.ok(Number.isInteger(w) && w >= 1 && x + w <= width);
      assert.ok(Number.isInteger(h) && h >= 1 && y + h <= height);
      for (let py = y; py < y + h; py++) {
        for (let px = x; px < x + w; px++) {
          const idx = py * width + px;
          counts[idx] += 1;
          const off = idx * 4;
          rebuilt[off] = r;
          rebuilt[off + 1] = g;
          rebuilt[off + 2] = b;
          rebuilt[off + 3] = 255;
        }
      }
    }
  }
  for (let i = 0; i < counts.length; i++) {
    assert.equal(counts[i], 1, `pixel ${i} covered ${counts[i]} times`);
  }
  assert.deepEqual(rebuilt, rgba);
}

test('asymmetric 2x2 preserves top-left origin, first occurrence order, and black pixels', () => {
  // Row 0: black, red
  // Row 1: black, black
  const BLACK = [0, 0, 0];
  const RED = [255, 16, 32];
  const rgba = makeRgba(2, 2, (x, y) => (y === 0 && x === 1 ? RED : BLACK));

  const out = panelRuns(2, 2, rgba);
  assert.deepEqual(out, [
    { rgb: [0, 0, 0], rects: [[0, 0, 1, 1], [0, 1, 2, 1]] },
    { rgb: [255, 16, 32], rects: [[1, 0, 1, 1]] },
  ]);
  assertExactCoverage(2, 2, rgba, out);
});

test('asymmetric 2x2 with four distinct colors', () => {
  const c00 = [10, 20, 30];
  const c10 = [40, 50, 60];
  const c01 = [70, 80, 90];
  const c11 = [0, 0, 0];
  const grid = [
    [c00, c10],
    [c01, c11],
  ];
  const rgba = makeRgba(2, 2, (x, y) => grid[y][x]);

  const out = panelRuns(2, 2, rgba);
  assert.deepEqual(out, [
    { rgb: c00, rects: [[0, 0, 1, 1]] },
    { rgb: c10, rects: [[1, 0, 1, 1]] },
    { rgb: c01, rects: [[0, 1, 1, 1]] },
    { rgb: c11, rects: [[1, 1, 1, 1]] },
  ]);
  assertExactCoverage(2, 2, rgba, out);
});

test('adjacent horizontal merges and exact vertical span coalescing', () => {
  // 4x4:
  // A A B B
  // A A B B
  // A A A B
  // A A A B
  const A = [12, 34, 56];
  const B = [200, 210, 220];
  const rgba = makeRgba(4, 4, (x, y) => {
    if (y < 2) return x < 2 ? A : B;
    return x < 3 ? A : B;
  });

  const out = panelRuns(4, 4, rgba);
  assert.deepEqual(out, [
    { rgb: A, rects: [[0, 0, 2, 2], [0, 2, 3, 2]] },
    { rgb: B, rects: [[2, 0, 2, 2], [3, 2, 1, 2]] },
  ]);
  assertExactCoverage(4, 4, rgba, out);
});

test('horizontal and vertical gaps prevent unintended coalescing', () => {
  // 5x4:
  // A B A A B
  // A B A A B
  // B B B B B
  // A B A A B
  const A = [1, 2, 3];
  const B = [250, 251, 252];
  const rows = [
    [A, B, A, A, B],
    [A, B, A, A, B],
    [B, B, B, B, B],
    [A, B, A, A, B],
  ];
  const rgba = makeRgba(5, 4, (x, y) => rows[y][x]);

  const out = panelRuns(5, 4, rgba);
  assert.deepEqual(out, [
    {
      rgb: A,
      rects: [
        [0, 0, 1, 2],
        [2, 0, 2, 2],
        [0, 3, 1, 1],
        [2, 3, 2, 1],
      ],
    },
    {
      rgb: B,
      rects: [
        [1, 0, 1, 2],
        [4, 0, 1, 2],
        [0, 2, 5, 1],
        [1, 3, 1, 1],
        [4, 3, 1, 1],
      ],
    },
  ]);
  assertExactCoverage(5, 4, rgba, out);
});

test('rejects non-opaque pixels anywhere in the buffer', () => {
  const rgbaFirst = new Uint8Array([1, 2, 3, 0, 4, 5, 6, 255]);
  assert.throws(() => panelRuns(2, 1, rgbaFirst), RangeError);

  const rgbaLast = new Uint8Array([1, 2, 3, 255, 4, 5, 6, 254]);
  assert.throws(() => panelRuns(2, 1, rgbaLast), RangeError);

  const rgbaMid = makeRgba(4, 4, (x, y) => (x === 2 && y === 3 ? [9, 9, 9, 128] : [0, 0, 0, 255]));
  assert.throws(() => panelRuns(4, 4, rgbaMid), RangeError);
});

test('rejects malformed dimensions and buffer types or sizes', () => {
  const onePixel = new Uint8Array([0, 0, 0, 255]);

  for (const bad of [0, -1, 513, 1.5, NaN, Infinity, -Infinity, '1', null, undefined]) {
    assert.throws(() => panelRuns(bad, 1, onePixel));
    assert.throws(() => panelRuns(1, bad, onePixel));
  }

  assert.throws(() => panelRuns(1, 1, [0, 0, 0, 255]), TypeError);
  assert.throws(() => panelRuns(1, 1, new Uint8ClampedArray([0, 0, 0, 255])), TypeError);
  assert.throws(() => panelRuns(1, 1, null), TypeError);
  assert.throws(() => panelRuns(1, 1, new Uint8Array(0)), RangeError);
  assert.throws(() => panelRuns(1, 1, new Uint8Array([0, 0, 0, 255, 0])), RangeError);
  assert.throws(() => panelRuns(2, 2, new Uint8Array(12).fill(255)), RangeError);
});

test('accepts Uint8Array subarray with non-zero byteOffset and max 512x512 dimension', () => {
  const backing = new Uint8Array(16).fill(255);
  backing.set([11, 22, 33, 255, 44, 55, 66, 255], 4);
  const view = backing.subarray(4, 12);
  const out = panelRuns(2, 1, view);
  assert.deepEqual(out, [
    { rgb: [11, 22, 33], rects: [[0, 0, 1, 1]] },
    { rgb: [44, 55, 66], rects: [[1, 0, 1, 1]] },
  ]);

  const big = new Uint8Array(512 * 512 * 4);
  for (let i = 3; i < big.length; i += 4) big[i] = 255;
  const bigOut = panelRuns(512, 512, big);
  assert.deepEqual(bigOut, [{ rgb: [0, 0, 0], rects: [[0, 0, 512, 512]] }]);
});

test('accepts exactly 32 colors and rejects 33 colors', () => {
  const rgba32 = makeRgba(32, 2, (x) => [x * 7, x * 3, 255 - x * 5]);
  const out32 = panelRuns(32, 2, rgba32);
  assert.equal(out32.length, 32);
  for (let i = 0; i < 32; i++) {
    assert.deepEqual(out32[i], {
      rgb: [i * 7, i * 3, 255 - i * 5],
      rects: [[i, 0, 1, 2]],
    });
  }
  assertExactCoverage(32, 2, rgba32, out32);

  const rgba33 = makeRgba(33, 1, (x) => [x, 0, 0]);
  assert.throws(() => panelRuns(33, 1, rgba33), RangeError);
});

test('accepts exactly 4096 rectangles and rejects fragmented patterns exceeding 4096 rectangles', () => {
  // 64x64 checkerboard => 4096 1x1 rectangles, 2 colors => allowed
  const okChecker = makeRgba(64, 64, (x, y) => ((x + y) % 2 === 0 ? [0, 0, 0] : [255, 255, 255]));
  const outOk = panelRuns(64, 64, okChecker);
  assert.equal(outOk.length, 2);
  assert.equal(outOk[0].rects.length + outOk[1].rects.length, 4096);
  assertExactCoverage(64, 64, okChecker, outOk);

  // Coalescing on an extra row does not increase rectangle count beyond 4096
  const okExtended = makeRgba(64, 65, (x, y) => {
    const row = y === 64 ? 63 : y;
    return (x + row) % 2 === 0 ? [0, 0, 0] : [255, 255, 255];
  });
  const outExt = panelRuns(64, 65, okExtended);
  assert.equal(outExt[0].rects.length + outExt[1].rects.length, 4096);
  assertExactCoverage(64, 65, okExtended, outExt);

  // 64x65 true checkerboard => 4160 rectangles => rejected
  const tooManyChecker = makeRgba(64, 65, (x, y) => ((x + y) % 2 === 0 ? [0, 0, 0] : [255, 255, 255]));
  assert.throws(() => panelRuns(64, 65, tooManyChecker), RangeError);

  // 512x512 checkerboard => fails immediately once 4096 rects are exceeded
  const hugeChecker = makeRgba(512, 512, (x, y) => ((x + y) % 2 === 0 ? [10, 10, 10] : [240, 240, 240]));
  assert.throws(() => panelRuns(512, 512, hugeChecker), RangeError);
});
