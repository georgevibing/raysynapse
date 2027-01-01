// SPDX-License-Identifier: MIT
// CPU-only numerical and recorded-file controls; fixtures stay under out/.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, unlinkSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { inflateSync } from 'node:zlib';
import { compare, compareError, compareQuality, display, half, metrics, png, QualityMeasures, recorded, stages, tolerance } from '../examples/kit-check/upscaling/compare.mjs';

const root = resolve(import.meta.dirname, '..'), out = join(root, 'out/upscaling-1c/comparator-tests');
mkdirSync(out, { recursive: true });
const folder = mkdtempSync(join(out, 'run-')), left = join(folder, 'left'), right = join(folder, 'right');
const sequence = 'moving-control-quality', width = 32, height = 24;
const signedProvenance = { schema: 1, mode: 'runtime', backend: 'Direct3D12', expectedVersion: '3.1.6',
  provider: { id: '1', name: 'FSR 3.1.6 synthetic test provenance' } };
function fixture(destination) {
  const dir = join(destination, sequence); mkdirSync(dir, { recursive: true });
  const input = Buffer.alloc(92 + width * height * 22), rgba = Buffer.alloc(width * height * 8), exact = Buffer.alloc(width * height * 12);
  Buffer.from([82, 83, 85, 80, 73, 78, 0, 1]).copy(input); input.writeUInt32LE(2, 8);
  for (let i = 0; i < 6; ++i) input.writeUInt32LE(i % 2 ? height : width, 12 + i * 4);
  for (let i = 36; i < 88; i += 4) input.writeFloatLE(1, i);
  input.writeUInt32LE(1, 88);
  for (let p = 0; p < width * height; ++p) {
    const bits = p % width % 4 < 2 ? 0x3000 : 0x3c00;
    for (let c = 0; c < 3; ++c) { rgba.writeUInt16LE(bits, p * 8 + c * 2); exact.writeFloatLE(half(bits), p * 12 + c * 4); }
    rgba.writeUInt16LE(0x3c00, p * 8 + 6);
  }
  writeFileSync(join(dir, '0001.rsup'), input); writeFileSync(join(dir, '0001.rgba16f'), rgba); writeFileSync(join(dir, '0001.reference.rgb32f'), exact);
  const passDir = join(dir, 'passes/0001'); mkdirSync(passDir, { recursive: true });
  const images = [];
  for (const [stage, names] of Object.entries(stages)) for (const resource of names) {
    const file = `${stage}-${resource}.raw`, data = Buffer.alloc(4); data.writeFloatLE(1);
    images.push({ stage, resource, file, width: 1, height: 1, format: 'r32Float', channels: 1 }); writeFileSync(join(passDir, file), data);
  }
  writeFileSync(join(passDir, 'manifest.json'), JSON.stringify({ version: 1, images }));
}
fixture(left); fixture(right);

test('half/display decoding, v1 payload validation and format-step tolerances', () => {
  assert.equal(half(0x3c00), 1); assert.equal(half(0x8000), -0); assert.equal(half(1), 2 ** -24);
  assert.equal(display(0), 0); assert.ok(display(1) > 187 && display(1) < 188);
  const input = readFileSync(join(left, sequence, '0001.rsup'));
  assert.equal(recorded(input).width, width);
  assert.throws(() => recorded(input.subarray(0, -1)), /length/);
  const bad = Buffer.from(input); bad.writeUInt32LE(0, 20); assert.throws(() => recorded(bad), /extents/);
  assert.ok(tolerance(1 + 0.99e-5, 1, 'float'));
  assert.ok(!tolerance(1 + 1.01e-5, 1, 'float'));
  assert.ok(!tolerance(1e-30, 0, 'float')); assert.ok(!tolerance(NaN, NaN, 'float'));
  assert.ok(tolerance(2 ** -24, 0, 'half')); assert.ok(!tolerance(2 ** -23, 0, 'half'));
  assert.ok(tolerance(1 + 2 ** -10, 1, 'half')); assert.ok(!tolerance(1 + 2 ** -9, 1, 'half'));
  assert.ok(tolerance(1 - 2 ** -11, 1, 'half')); assert.ok(!tolerance(1 - 2 ** -10, 1, 'half'));
  assert.ok(tolerance(-1 + 2 ** -11, -1, 'half')); assert.ok(!tolerance(-1 + 2 ** -10, -1, 'half'));
  assert.ok(tolerance(128 / 255, 127 / 255, 'unorm'));
});

test('cluster gate catches diagonal 9x9 and long thin components independently', () => {
  const w = 1024, h = 1024, a = new Float64Array(w * h * 3), b = new Float64Array(a.length);
  for (let i = 0; i < 9; ++i) a[(i * w + i) * 3] = 3;
  const score = metrics(a, b, w, h);
  assert.ok(score.rms < 0.5 && score.within >= 0.9999);
  assert.equal(score.largest.width, 9); assert.equal(score.largest.height, 9); assert.equal(score.pass, false);
  a.fill(0); for (let i = 0; i < 9; ++i) a[i * 3] = 3;
  assert.equal(metrics(a, b, w, h).pass, false);
  a[8 * 3] = 0; assert.equal(metrics(a, b, w, h).pass, true);
});

test('identical unsigned outputs wait with exit 3; both real CLI controls exit 1', () => {
  const result = compare(left, right, { output: join(folder, 'same'), quiet: true });
  assert.equal(result.pass, null); assert.equal(result.qualityPass, null); assert.equal(result.codeParityPass, true);
  assert.equal(result.status, 'waiting for the reference'); assert.equal(result.exitCode, 3);
  assert.equal(result.sequences[0].frames[0].fullFrameLuminance.left.relative, 0);
  const waiting = spawnSync(process.execPath, [join(root, 'examples/kit-check/upscaling/compare.mjs'), left, right, '--out', join(folder, 'waiting-cli')], { encoding: 'utf8', timeout: 60000 });
  assert.ifError(waiting.error); assert.equal(waiting.status, 3, `${waiting.stdout}\n${waiting.stderr}`);
  assert.match(waiting.stdout, /waiting for the reference/); assert.doesNotMatch(waiting.stdout, /\bPASS\b/);
  for (const control of ['shift', 'brighten']) {
    const destination = join(folder, control);
    const run = spawnSync(process.execPath, [join(root, 'examples/kit-check/upscaling/compare.mjs'), left, right, '--out', destination, '--control', control], { encoding: 'utf8', timeout: 60000 });
    assert.ifError(run.error); assert.equal(run.status, 1, `${run.stdout}\n${run.stderr}`);
    const report = JSON.parse(readFileSync(join(destination, 'report.json')));
    assert.equal(report.pass, false); assert.equal(report.codeParityPass, false);
    assert.ok(report.sequences[0].frames[0].rms > 0.5);
  }
  assert.throws(() => compare(left, right, { output: left, quiet: true }), /separate/);
  assert.throws(() => compare(left, right, { output: join(left, 'result'), quiet: true }), /separate/);
});

test('all pass images compared; first divergence and every coordinate written', () => {
  const same = compare(left, right, { output: join(folder, 'pass-same'), passes: true, quiet: true });
  assert.equal(same.pass, null); assert.equal(same.codeParityPass, true); assert.equal(same.exitCode, 3);
  const file = join(right, sequence, 'passes/0001/prepare-inputs-dilated-depth.raw'), data = Buffer.alloc(4); data.writeFloatLE(2); writeFileSync(file, data);
  const output = join(folder, 'pass-different'), result = compare(left, right, { output, passes: true, quiet: true });
  assert.equal(result.pass, false); assert.equal(result.firstDivergence.stage, 'prepare-inputs'); assert.equal(result.firstDivergence.resource, 'dilated-depth');
  const records = readFileSync(join(output, 'pass-outliers.jsonl'), 'utf8').trim().split('\n').map(JSON.parse);
  assert.equal(records.length, 1); assert.equal(records[0].x, 0); assert.equal(records[0].channel, 0); assert.equal(records[0].reason, 'unexplained');
  data.writeFloatLE(1); writeFileSync(file, data);
});

test('non-line brightness and RMSE require signed AMD and fail against AMD zero error', () => {
  const file = join(left, sequence, '0001.rgba16f'), original = readFileSync(file), changed = Buffer.from(original);
  changed.writeUInt16LE(0x3001, (8 * width + 8) * 8); writeFileSync(file, changed);
  try {
    assert.equal(compare(left, right, { output: join(folder, 'deferred'), quiet: true }).pass, null);
    writeFileSync(join(right, 'reference.json'), JSON.stringify(signedProvenance));
    const report = compare(left, right, { output: join(folder, 'brightness'), quiet: true });
    assert.equal(report.pass, false); assert.equal(report.exitCode, 1); assert.equal(report.codeParityPass, true);
    const quality = report.sequences[0].quality;
    assert.equal(quality.metrics.brightness.pass, false); assert.equal(quality.metrics.rmse.pass, false);
    assert.equal(quality.metrics.brightness.amd, 0); assert.equal(quality.metrics.brightness.maximum, 0);
    assert.equal(quality.metrics.centroidMean.status, 'not applicable');
    assert.ok(report.sequences[0].frames[0].rms < 0.5);
  } finally { writeFileSync(file, original); unlinkSync(join(right, 'reference.json')); }
});

test('signed independent exact outputs pass; self-comparison and HLSL provenance still wait', () => {
  const provenance = join(right, 'reference.json');
  try {
    writeFileSync(provenance, JSON.stringify(signedProvenance));
    const same = compare(left, right, { output: join(folder, 'signed-same'), quiet: true });
    assert.equal(same.pass, true); assert.equal(same.qualityPass, true); assert.equal(same.exitCode, 0);
    const self = compare(right, right, { output: join(folder, 'signed-self'), quiet: true });
    assert.equal(self.pass, null); assert.equal(self.exitCode, 3);
    writeFileSync(provenance, JSON.stringify({ ...signedProvenance, mode: 'passes' }));
    const originalHlsl = compare(left, right, { output: join(folder, 'hlsl-only'), quiet: true });
    assert.equal(originalHlsl.pass, null); assert.equal(originalHlsl.exitCode, 3);
  } finally { unlinkSync(provenance); }
});

test('quality uses the exact 2% ratio boundary and strict zero, with explicit undefined states', () => {
  assert.equal(compareError(1.02, 1).pass, true);
  assert.equal(compareError(1.0200000000000002, 1).pass, false);
  assert.equal(compareError(0, 0).pass, true);
  assert.equal(compareError(1e-300, 0).pass, false);
  assert.equal(compareError(null, 0).pass, false);
  assert.equal(compareError(0, null).status, 'waiting for the reference');
  assert.equal(compareError(null, null).pass, null);
  assert.equal(compareError(1, 0, { active: false }).pass, null);
  assert.equal(compareError(null, null, { applicable: false, reason: 'no samples' }).status, 'not applicable');
  assert.throws(() => compareError(NaN, 0), /finite/); assert.throws(() => compareError(-1, 0), /nonnegative/);
});

function qualityImage(w, h, x) {
  const rgba = new Float64Array(w * h * 4), exact = new Float32Array(w * h * 3);
  for (let c = 0; c < 3; ++c) { rgba[(20 * w + x) * 4 + c] = 1; exact[(20 * w + 130) * 3 + c] = 1; }
  return { rgba, exact };
}
test('line centroid mean/range/drift and temporal error are measured and compared to AMD', () => {
  const w = 192, h = 144, port = new QualityMeasures(true), amd = new QualityMeasures(true);
  for (const x of [130, 131]) {
    const a = qualityImage(w, h, x), b = qualityImage(w, h, 130);
    port.add(a.rgba, a.exact, w, h, true); amd.add(b.rgba, b.exact, w, h, true);
  }
  const pm = port.finish(), am = amd.finish(), result = compareQuality(pm, am, true);
  assert.equal(pm.centroid.mean, .5); assert.equal(pm.centroid.range, 1); assert.equal(pm.centroid.drift, 1);
  assert.equal(pm.temporal, Math.sqrt(6 / ((w - 16) * (h - 16) * 3)));
  for (const name of ['centroidMean', 'centroidRange', 'centroidDrift', 'temporal', 'rmse']) assert.equal(result.metrics[name].pass, false, name);
  assert.equal(result.metrics.brightness.pass, true); assert.equal(result.pass, false);
  const signed = { ...pm, centroid: { ...pm.centroid, mean: -.5, drift: -1 } };
  assert.equal(compareQuality(signed, pm, true).pass, true, 'signed bias/drift compare error magnitudes');
});

test('warm aggregate excludes cold error but retains the first warm temporal delta', () => {
  const w = 32, h = 24, exact = new Float32Array(w * h * 3).fill(1), quality = new QualityMeasures();
  for (let frame = 1; frame <= 8; ++frame) {
    const rgba = new Float64Array(w * h * 4).fill(frame < 8 ? 2 : 1);
    quality.add(rgba, exact, w, h, frame >= 8);
  }
  const result = quality.finish();
  assert.equal(result.warmFrames, 1); assert.equal(result.rmse, 0); assert.equal(result.brightness, 0); assert.equal(result.temporal, 1);
  assert.equal(result.centroid.applicable, false);
});

test('zero exact brightness and absent line signal never turn undefined quality into a pass', () => {
  const w = 32, h = 24, zero = new Float32Array(w * h * 3), port = new QualityMeasures(), amd = new QualityMeasures();
  port.add(new Float64Array(w * h * 4).fill(1), zero, w, h, true);
  amd.add(new Float64Array(w * h * 4), zero, w, h, true);
  const result = compareQuality(port.finish(), amd.finish(), true);
  assert.equal(result.metrics.brightness.port, null); assert.equal(result.metrics.brightness.amd, 0); assert.equal(result.metrics.brightness.pass, false);
  assert.equal(result.metrics.temporal.status, 'not applicable');
  const line = new QualityMeasures(true); line.add(new Float64Array(w * h * 4), zero, w, h, true);
  const absent = compareQuality(line.finish(), line.finish(), true);
  assert.equal(absent.metrics.centroidMean.status, 'waiting for the reference'); assert.equal(absent.pass, null);
});

test('standalone PNG contains rounded side-by-side RGB with valid CRCs', () => {
  const bytes = png(1, 1, [Float64Array.of(10.4, 20.6, 30), Float64Array.of(200, 201, 202)]);
  assert.deepEqual([...bytes.subarray(0, 8)], [137, 80, 78, 71, 13, 10, 26, 10]);
  let payload;
  for (let pos = 8; pos < bytes.length;) {
    const length = bytes.readUInt32BE(pos), type = bytes.toString('ascii', pos + 4, pos + 8), data = bytes.subarray(pos + 8, pos + 8 + length);
    let crc = 0xffffffff;
    for (const byte of bytes.subarray(pos + 4, pos + 8 + length)) { crc ^= byte; for (let i = 0; i < 8; ++i) crc = (crc >>> 1) ^ (crc & 1 ? 0xedb88320 : 0); }
    assert.equal((crc ^ 0xffffffff) >>> 0, bytes.readUInt32BE(pos + 8 + length));
    if (type === 'IHDR') { assert.equal(data.readUInt32BE(0), 2); assert.equal(data.readUInt32BE(4), 1); }
    if (type === 'IDAT') payload = inflateSync(data);
    pos += length + 12;
  }
  assert.deepEqual([...payload], [0, 10, 21, 30, 200, 201, 202]);
});
