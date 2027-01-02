// SPDX-License-Identifier: MIT
// CPU-only contracts for the isolated D3D12 recorded-input replay host and exporter.
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { compare } from './compare.mjs';
import { bilinearPicture, exportReplay, frameFiles, sameAdapter, sequenceNames } from './native-replay-files.mjs';

const here = import.meta.dirname;
const read = name => readFileSync(join(here, name), 'utf8');

function halfBits(value) {
  if (value === 0) return 0;
  const view = new DataView(new ArrayBuffer(4));
  view.setFloat32(0, value, true);
  const bits = view.getUint32(0, true);
  const sign = (bits >>> 16) & 0x8000;
  const exp = ((bits >>> 23) & 0xff) - 112;
  const mant = (bits >>> 13) & 0x3ff;
  return sign | (exp << 10) | mant;
}

function makeRsup(rw, rh, dw, dh, frameIndex, colorValue) {
  const size = 92 + rw * rh * 8 + dw * dh * 14;
  const bytes = Buffer.alloc(size);
  Buffer.from([82, 83, 85, 80, 73, 78, 0, 1]).copy(bytes, 0);
  bytes.writeUInt32LE(frameIndex === 0 ? 2 : 0, 8);
  [rw, rh, dw, dh, dw, dh].forEach((v, i) => bytes.writeUInt32LE(v, 12 + i * 4));
  bytes.writeFloatLE(1.0001, 36); bytes.writeFloatLE(-0.10001, 40);
  bytes.writeFloatLE(1, 44); bytes.writeFloatLE(rh / rw, 48);
  bytes.writeFloatLE(0, 52); bytes.writeFloatLE(0, 56);
  bytes.writeFloatLE(0, 60); bytes.writeFloatLE(0, 64);
  bytes.writeFloatLE(1, 68); bytes.writeFloatLE(1 / 60, 72); bytes.writeFloatLE(1, 76);
  bytes.writeFloatLE(1, 80); bytes.writeFloatLE(0.01, 84);
  bytes.writeUInt32LE(frameIndex, 88);
  const h = halfBits(colorValue), one = halfBits(1);
  let at = 92;
  for (let i = 0; i < rw * rh; ++i) {
    bytes.writeUInt16LE(h, at); bytes.writeUInt16LE(h, at + 2);
    bytes.writeUInt16LE(h, at + 4); bytes.writeUInt16LE(one, at + 6);
    at += 8;
  }
  for (let i = 0; i < dw * dh; ++i) { bytes.writeFloatLE(0.5, at); at += 4; }
  return bytes;
}

function makeRgba16f(dw, dh, value) {
  const out = Buffer.alloc(dw * dh * 8), h = halfBits(value), one = halfBits(1);
  for (let i = 0; i < dw * dh; ++i) {
    out.writeUInt16LE(h, i * 8); out.writeUInt16LE(h, i * 8 + 2);
    out.writeUInt16LE(h, i * 8 + 4); out.writeUInt16LE(one, i * 8 + 6);
  }
  return out;
}

function makeExact(dw, dh, value) {
  const out = Buffer.alloc(dw * dh * 12);
  for (let i = 0; i < dw * dh * 3; ++i) out.writeFloatLE(value, i * 4);
  return out;
}

const adapterIdentity = { vendorId: 0x1414, deviceId: 0x8c, subSysId: 0, revision: 0, luid: { low: 42, high: 0 } };
const nativeProvenance = {
  schema: 1, backend: 'Direct3D12', provider: 'FSR 3.1.6 FP32', tier: 'narrow',
  adapter: 'Microsoft Basic Render Driver', adapterIdentity,
  softwareAdapter: true, debug: true, debugMessages: 0, complete: true,
  frames: 2, seconds: 0.25, memory: { tracked: true, bytes: 1024, peak: 2048 },
};
const amdProvenance = {
  schema: 1, mode: 'runtime', backend: 'Direct3D12',
  adapter: 'Microsoft Basic Render Driver', adapterIdentity,
  softwareAdapter: true, expectedVersion: '3.1.6',
  provider: { id: '1', name: 'AMD FSR 3.1.6' },
};

test('sameAdapter enforces matching DXGI adapter identity, software/hardware kind and signed AMD 3.1.6', () => {
  sameAdapter(nativeProvenance, amdProvenance);
  const moved = { adapterIdentity: { ...adapterIdentity, luid: { low: 43, high: 0 } } };
  sameAdapter(nativeProvenance, { ...amdProvenance, ...moved }); // The software adapter of another computer.
  const card = { softwareAdapter: false };
  sameAdapter({ ...nativeProvenance, ...card }, { ...amdProvenance, ...card });
  assert.throws(() => sameAdapter({ ...nativeProvenance, ...card }, { ...amdProvenance, ...card, ...moved }), /identities differ/);
  for (const [label, patch] of [
    ['different device', { adapterIdentity: { ...adapterIdentity, deviceId: 0x8d } }],
    ['missing LUID', { adapterIdentity: { ...adapterIdentity, luid: undefined } }],
    ['different adapter kind', { softwareAdapter: false }],
    ['original passes instead of signed runtime', { mode: 'passes' }],
    ['wrong FSR version', { expectedVersion: '3.1.5' }],
    ['missing provider name', { provider: { id: '1', name: '' } }],
    ['different adapter name', { adapter: 'Other GPU' }],
  ]) assert.throws(() => sameAdapter(nativeProvenance, { ...amdProvenance, ...patch }), label);
});

test('exportReplay writes browser-compatible port-narrow files that pass and fail compare.mjs cleanly', () => {
  const work = mkdtempSync(join(tmpdir(), 'raysynapse-native-replay-'));
  try {
    const raw = join(work, 'raw'), exported = join(work, 'exported'), ref = join(work, 'reference'), cmp = join(work, 'cmp');
    const seq = 'flat-quality';
    mkdirSync(join(raw, seq), { recursive: true });
    mkdirSync(join(ref, seq), { recursive: true });
    for (let f = 0; f < 2; ++f) {
      const stem = String(f + 1).padStart(4, '0');
      const rsup = makeRsup(64, 64, 96, 96, f, 0.5);
      const exact = makeExact(96, 96, 0.5);
      const rgba = makeRgba16f(96, 96, 0.5);
      for (const dir of [join(raw, seq), join(ref, seq)]) {
        writeFileSync(join(dir, `${stem}.rsup`), rsup);
        writeFileSync(join(dir, `${stem}.reference.rgb32f`), exact);
        writeFileSync(join(dir, `${stem}.rgba16f`), rgba);
      }
    }
    writeFileSync(join(raw, seq, 'native.json'), JSON.stringify(nativeProvenance));
    writeFileSync(join(ref, 'reference.json'), JSON.stringify(amdProvenance));

    assert.deepEqual(sequenceNames(raw), [seq]);
    assert.deepEqual(frameFiles(join(raw, seq)), ['0001.rsup', '0002.rsup']);
    const preview = bilinearPicture(readFileSync(join(raw, seq, '0001.rsup')));
    assert.equal(preview.length, 96 * 96 * 3);

    const summary = exportReplay(raw, exported);
    assert.equal(summary.complete, true);
    assert.equal(summary.sequences.length, 1);
    const manifest = JSON.parse(readFileSync(join(exported, 'port-narrow', seq, 'manifest.json'), 'utf8'));
    assert.equal(manifest.complete, true);
    assert.equal(manifest.frames, 2);

    const report = compare(join(exported, 'port-narrow'), ref, { output: cmp, quiet: true });
    assert.equal(report.pass, true);
    assert.equal(report.signedRuntimeReference, true);
    assert.equal(report.codeParityPass, true);

    const brightened = compare(join(exported, 'port-narrow'), ref, { output: join(work, 'cmp-bad'), control: 'brighten', quiet: true });
    assert.equal(brightened.pass, false);
    assert.equal(brightened.codeParityPass, false);

    writeFileSync(join(raw, seq, 'native.json'), JSON.stringify({ ...nativeProvenance, debugMessages: 1 }));
    assert.throws(() => exportReplay(raw, join(work, 'exported-debug')), /debug messages/);
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
});

test('native replay source runs the shared upscaler alone with balanced states and all nine narrow shaders', () => {
  const source = read('native-replay.cpp');
  const cmake = read('CMakeLists.txt');
  assert.match(source, /#include "\.\.\/\.\.\/\.\.\/raysynapse\/device\/passes\/fsr31\.hpp"/);
  assert.doesNotMatch(source, /pipeline\.hpp|upscale-part\.hpp|transport\.cpp|ffx_api/);
  assert.match(source, /Effects effects\(context, options\.shaders\);/);
  assert.match(source, /programs\.create\(effects, raysynapse::gpu::UpscaleFormatTier::narrow\);/);
  assert.match(source, /effects\.begin\(flight % Effects::flights\);/);
  assert.match(source, /view\.record\(effects, recorder, programs, \{[^}]*frame\.sceneSize, &exposure\}, constants\(frame\)\)/);
  assert.match(source, /context\.memory\(\)\.bytes == residentBytes/);
  assert.match(source, /SetUnhandledExceptionFilter\(crashed\)/);
  assert.match(cmake, /option\(KIT_CHECK_UPSCALING_NATIVE_REPLAY/);
  for (const pass of ['clear', 'prepare-inputs', 'luma-tile', 'luma-global', 'shading-pyramid', 'shading-change', 'prepare-reactivity', 'luma-instability', 'accumulate'])
    assert.ok(cmake.includes(pass), `CMakeLists.txt compiles ${pass}`);
});
