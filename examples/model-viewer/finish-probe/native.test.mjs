import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, readFileSync, unlinkSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';
import test from 'node:test';
import {
  buildReferenceSuite,
  evaluateProbe,
  opticalBloomAt,
} from '../finish-oracle.mjs';
import { FIELD_SLANG, PROBE_SLANG } from './compile.mjs';
import {
  MODE_BLOOM,
  MODE_COLOUR,
  PARAMS_BYTE_LENGTH,
  PROBE_HEIGHT,
  PROBE_WIDTH,
  buildBloomField,
  buildSwatchField,
  buildUniformBuffer,
} from './harness.mjs';
import {
  captureNativeProbe,
  NVIDIA_VENDOR_ID,
  PROTOCOL_VERSION,
  REQ_MAGIC,
  RSP_MAGIC,
  assembleNativePayload,
  buildClArgs,
  buildNativeSlangArgs,
  decodeNativeResponse,
  encodeNativeRequest,
  parseNativeArgs,
  resolveNativeHardware,
} from './native.mjs';

function buildSyntheticResponseBuffer(reference, {
  adapter = 'NVIDIA GeForce RTX 4090',
  driver = '32.0.16.1692',
  vendorId = NVIDIA_VENDOR_ID,
  deviceId = 0x2684,
  sampleCount = 4,
  laneTag = 0x4321,
} = {}) {
  const { width, height } = reference.dimensions;
  const pixelCount = width * height;
  const vec4Bytes = pixelCount * 16;
  const colourCases = Object.values(reference.colour).flat();
  const bloomCases = Object.values(reference.bloom).flat();
  const adapterBuf = Buffer.from(adapter, 'utf8');
  const driverBuf = Buffer.from(driver, 'utf8');
  const metaBytes = 44 + adapterBuf.length + driverBuf.length;
  const padBytes = (4 - (metaBytes % 4)) % 4;
  const dataStart = metaBytes + padBytes;
  const totalBytes = dataStart + (colourCases.length * 3 + bloomCases.length) * vec4Bytes;
  const buf = Buffer.alloc(totalBytes);

  buf.writeUInt32LE(RSP_MAGIC, 0);
  buf.writeUInt32LE(PROTOCOL_VERSION, 4);
  buf.writeUInt32LE(width, 8);
  buf.writeUInt32LE(height, 12);
  buf.writeUInt32LE(sampleCount, 16);
  buf.writeUInt32LE(colourCases.length, 20);
  buf.writeUInt32LE(bloomCases.length, 24);
  buf.writeUInt32LE(vendorId, 28);
  buf.writeUInt32LE(deviceId, 32);
  buf.writeUInt32LE(adapterBuf.length, 36);
  buf.writeUInt32LE(driverBuf.length, 40);
  adapterBuf.copy(buf, 44);
  driverBuf.copy(buf, 44 + adapterBuf.length);

  let cursor = dataStart;
  const writeF32 = (arr) => {
    Buffer.from(arr.buffer, arr.byteOffset, arr.byteLength).copy(buf, cursor);
    cursor += vec4Bytes;
  };
  const writeU32 = (arr) => {
    Buffer.from(arr.buffer, arr.byteOffset, arr.byteLength).copy(buf, cursor);
    cursor += vec4Bytes;
  };

  for (const sw of colourCases) {
    const linear = new Float32Array(pixelCount * 4);
    const disabled = new Uint32Array(pixelCount * 4);
    const finished = new Uint32Array(pixelCount * 4);
    const dCodes = sw.disabledEncoded.map((v) => Math.round(v * 255));
    const fCodes = sw.finishedEncoded.map((v) => Math.round(v * 255));
    for (let i = 0; i < pixelCount; i++) {
      const o = i * 4;
      linear[o] = sw.disabledLinear[0];
      linear[o + 1] = sw.disabledLinear[1];
      linear[o + 2] = sw.disabledLinear[2];
      linear[o + 3] = laneTag;
      disabled[o] = dCodes[0];
      disabled[o + 1] = dCodes[1];
      disabled[o + 2] = dCodes[2];
      disabled[o + 3] = 255;
      finished[o] = fCodes[0];
      finished[o + 1] = fCodes[1];
      finished[o + 2] = fCodes[2];
      finished[o + 3] = 255;
    }
    writeF32(linear);
    writeU32(disabled);
    writeU32(finished);
  }

  for (const item of bloomCases) {
    const input = buildBloomField(item, width, height);
    const fieldFn = (x, y) => {
      const o = (y * width + x) * 4;
      return [input[o], input[o + 1], input[o + 2]];
    };
    const bloomOut = new Float32Array(pixelCount * 4);
    for (let y = 0; y < height; y++) {
      for (let x = 0; x < width; x++) {
        const [r, g, b] = opticalBloomAt(fieldFn, width, height, x, y, reference.exposure);
        const o = (y * width + x) * 4;
        bloomOut[o] = r;
        bloomOut[o + 1] = g;
        bloomOut[o + 2] = b;
        bloomOut[o + 3] = laneTag;
      }
    }
    writeF32(bloomOut);
  }

  return { buf, dataStart };
}

test('CLI parsing, DXIL Slang flags, and MSVC C++23 flags match native build rules', () => {
  const parsed = parseNativeArgs([
    '--out', 'out/finish-probe/custom-d3d12.json',
    '--build-dir', 'out/finish-probe/custom-native',
    '--slangc', 'slangc',
    '--cl', 'cl.exe',
    '--revision', '0123456789abcdef0123456789abcdef01234567',
    '--driver', '32.0.16.1692',
    '--adapter', 'RTX 4090',
    '--debug',
    '--eval',
  ]);
  assert.equal(parseNativeArgs(['--compile-only']).compileOnly, true);
  assert.throws(() => parseNativeArgs(['--compile-only', '--eval']), RangeError);
  assert.throws(() => parseNativeArgs(['--compile-only', '--debug']), RangeError);
  assert.equal(parsed.debug, true);
  assert.equal(parsed.evaluate, true);
  assert.equal(parsed.driver, '32.0.16.1692');
  assert.equal(parsed.adapter, 'RTX 4090');
  assert.throws(() => parseNativeArgs(['--bogus']), RangeError);
  assert.throws(() => parseNativeArgs(['--out']), RangeError);
  assert.throws(() => parseNativeArgs(['--build-dir', '--eval']), RangeError);

  const csArgs = buildNativeSlangArgs({
    source: PROBE_SLANG,
    stage: 'compute',
    entry: 'csProbe',
    outPath: 'out/finish-probe/native/csProbe.dxil',
  });
  assert.equal(csArgs[0], PROBE_SLANG);
  assert.ok(csArgs.includes('-target') && csArgs.includes('dxil'));
  assert.ok(csArgs.includes('-profile') && csArgs.includes('sm_6_5'));
  assert.ok(csArgs.includes('-matrix-layout-column-major'));
  assert.ok(csArgs.includes('-O2'));
  assert.ok(csArgs.includes('-DPHOTOMETRIC=1') && csArgs.includes('-DFOUR_SAMPLES=1'));
  assert.equal(csArgs.includes('-DWEB=1'), false);

  const vsArgs = buildNativeSlangArgs({
    source: FIELD_SLANG,
    stage: 'vertex',
    entry: 'vsField',
    outPath: 'out/finish-probe/native/vsField.dxil',
  });
  assert.equal(vsArgs[0], FIELD_SLANG);
  assert.ok(vsArgs.includes('vertex') && vsArgs.includes('vsField'));

  const cl = buildClArgs({ buildDir: 'out/finish-probe/native' });
  assert.ok(cl.args.includes('/std:c++latest'));
  assert.ok(cl.args.includes('/W4'));
  assert.ok(cl.args.includes('/EHsc'));
  assert.ok(cl.args.includes('d3d12.lib') && cl.args.includes('dxgi.lib'));
  assert.ok(cl.args.some((a) => a.startsWith('/Fo') && a.endsWith('native.obj')));
  assert.ok(cl.args.some((a) => a.startsWith('/Fe') && a.endsWith('native.exe')));
});

test('offline x64 build validates request and DXIL without opening a device', {
  skip: process.env.FINISH_NATIVE_BUILD !== '1' && 'set FINISH_NATIVE_BUILD=1 in x64 developer PowerShell',
}, () => {
  const result = captureNativeProbe(parseNativeArgs(['--compile-only']));
  const { buildDir, requestPath, exePath, compiled } = result;
  assert.equal(result.mode, 'offline-build');
  assert.equal(result.hardwarePassed, false);
  assert.equal(result.payload, undefined);
  assert.equal(existsSync(resolve(buildDir, 'response.bin')), false);
  for (const file of [compiled.vsPath, compiled.psPath, compiled.csPath])
    assert.equal(readFileSync(file).toString('ascii', 0, 4), 'DXBC');
  const bytes = readFileSync(requestPath);
  const bad = resolve(buildDir, 'invalid-request.bin');
  for (const [mutate, expected] of [
    [b => b.writeUInt32LE(4096, 8), /request header/],
    [b => b.writeUInt32LE(0, 20), /request header/],
    [b => b.writeFloatLE(NaN, 24), /screen or probe mode/],
    [b => b.writeFloatLE(0, 24 + PARAMS_BYTE_LENGTH + 8), /screen or probe mode/],
  ]) {
    const corrupt = Buffer.from(bytes);
    mutate(corrupt);
    writeFileSync(bad, corrupt, { flag: 'wx' });
    try {
      const check = spawnSync(exePath, ['--check-request', bad], { encoding: 'utf8', timeout: 30000 });
      assert.equal(check.status, 1);
      assert.match(check.stderr, expected);
    } finally {
      unlinkSync(bad);
    }
  }
});

test('binary request encoding and response decoding preserve exact floats, lane tags, and baseline oracle defects', () => {
  const ref = buildReferenceSuite();
  const { width, height } = ref.dimensions;
  const colourCases = Object.values(ref.colour).flat();
  const bloomCases = Object.values(ref.bloom).flat();
  assert.equal(colourCases.length, 35);
  assert.equal(bloomCases.length, 41);

  const colourUniforms = buildUniformBuffer({
    width, height, mode: MODE_COLOUR, finish: ref.finish, exposure: ref.exposure,
  });
  const bloomUniforms = buildUniformBuffer({
    width, height, mode: MODE_BLOOM, finish: ref.finish, exposure: ref.exposure,
  });
  const colourFields = colourCases.map((c) => buildSwatchField(c.inputLinear, width, height));
  const bloomFields = bloomCases.map((c) => buildBloomField(c, width, height));

  const valid = { width, height, colourUniforms, bloomUniforms, colourFields, bloomFields };
  for (const bad of [{ width: 4096 }, { height: 0 }, { colourFields: [colourFields[0]] },
    { bloomFields: bloomFields.slice(1) }, { bloomUniforms: new ArrayBuffer(16) }]) {
    assert.throws(() => encodeNativeRequest({ ...valid, ...bad }), RangeError);
  }
  const req = encodeNativeRequest({
    width, height, colourUniforms, bloomUniforms, colourFields, bloomFields,
  });
  const vec4Bytes = width * height * 16;
  assert.equal(req.length, 24 + 2 * PARAMS_BYTE_LENGTH + 76 * vec4Bytes);
  assert.equal(req.readUInt32LE(0), REQ_MAGIC);
  assert.equal(req.readUInt32LE(4), PROTOCOL_VERSION);
  assert.equal(req.readUInt32LE(8), PROBE_WIDTH);
  assert.equal(req.readUInt32LE(12), PROBE_HEIGHT);
  assert.equal(req.readUInt32LE(16), 35);
  assert.equal(req.readUInt32LE(20), 41);
  assert.equal(req.readFloatLE(24 + 8), MODE_COLOUR);
  assert.equal(req.readFloatLE(24 + PARAMS_BYTE_LENGTH + 8), MODE_BLOOM);
  const fieldsStart = 24 + 2 * PARAMS_BYTE_LENGTH;
  for (const [i, field] of [...colourFields, ...bloomFields].entries())
    assert.deepEqual(req.subarray(fieldsStart + i*vec4Bytes, fieldsStart + (i+1)*vec4Bytes),
      Buffer.from(field.buffer));

  const { buf, dataStart } = buildSyntheticResponseBuffer(ref);
  const decoded = decodeNativeResponse(buf, { width, height, colourCases, bloomCases });
  assert.equal(decoded.sampleCount, 4);
  assert.equal(decoded.verifiedLanePixels, 76 * width * height);
  assert.equal(decoded.colourReadbacks.length, 35);
  assert.equal(decoded.bloomReadbacks.length, 41);

  // Feed baseline-equivalent readbacks into assembleNativePayload + evaluateProbe:
  // all 35 colours pass, while the 28 known baseline bloom phase defects must fail honestly.
  const payload = assembleNativePayload({
    reference: ref,
    device: {
      backend: 'd3d12',
      adapter: decoded.adapter,
      isFallbackAdapter: false,
      samples: decoded.sampleCount,
      verifiedLanePixels: decoded.verifiedLanePixels,
      driver: decoded.driver,
      revision: 'a'.repeat(40),
      revisionSource: 'supplied-unverified',
      extractedSha256: 'd'.repeat(64),
      shaderSha256: 'b'.repeat(64),
      playerSha256: 'c'.repeat(64),
      harness: 'msaa4-raster-compute',
    },
    colourReadbacks: decoded.colourReadbacks,
    bloomReadbacks: decoded.bloomReadbacks,
  });
  assert.equal(payload.schemaVersion, 2);
  const report = evaluateProbe(payload);
  assert.equal(report.hardwarePassed, false);
  assert.equal(report.numericPassed, false);
  assert.equal(report.failures.length, 28);
  assert.ok(report.failures.every((msg) => /^bloom_phase_\d+ energy err /.test(msg)));

  // Corrupting a single pixel's 0x4321 lane tag must fail closed.
  const badLane = Buffer.from(buf);
  badLane.writeFloatLE(0x1111, dataStart + 12);
  assert.throws(
    () => decodeNativeResponse(badLane, { width, height, colourCases, bloomCases }),
    /Missing 4x/,
  );

  const badBloomLane = Buffer.from(buf);
  badBloomLane.writeFloatLE(0x4320, buf.length - 4);
  assert.throws(() => decodeNativeResponse(badBloomLane, { width, height, colourCases, bloomCases }), /Missing 4x/);

  // Truncated or wrong sampleCount response must fail closed.
  assert.throws(
    () => decodeNativeResponse(buf.subarray(0, buf.length - 4), { width, height, colourCases, bloomCases }),
    RangeError,
  );
  const badSamples = buildSyntheticResponseBuffer(ref, { sampleCount: 1 }).buf;
  assert.throws(
    () => decodeNativeResponse(badSamples, { width, height, colourCases, bloomCases }),
    RangeError,
  );
});

test('hardware provenance and D3D12 payload assembly reject spoofed or incomplete metadata', () => {
  const hw = {
    adapter: 'NVIDIA GeForce RTX 4090',
    driver: '32.0.16.1692',
    vendorId: NVIDIA_VENDOR_ID,
    deviceId: 0x2684,
  };
  assert.deepEqual(resolveNativeHardware(hw), {
    adapter: 'NVIDIA GeForce RTX 4090',
    driver: '32.0.16.1692',
  });
  assert.deepEqual(resolveNativeHardware(hw, { adapter: 'RTX 4090', driver: '32.0.16.1692' }), {
    adapter: 'NVIDIA GeForce RTX 4090',
    driver: '32.0.16.1692',
  });

  for (const bad of [
    { vendorId: 0x1414 },
    { deviceId: 0 },
    { driver: 'unknown' },
    { adapter: 'NVIDIA GeForce RTX 4090 Laptop GPU' },
    { adapter: 'Microsoft Basic Render Driver' },
    { adapter: 'NVIDIA GeForce RTX 3060' },
    { adapter: 'Synthetic RTX 4090' },
    { driver: '' },
    { driver: '0.0.0.0' },
  ]) {
    assert.throws(() => resolveNativeHardware({ ...hw, ...bad }), RangeError);
  }
  assert.throws(() => resolveNativeHardware(hw, { driver: '99.0.0.0' }), RangeError);
  assert.throws(() => resolveNativeHardware(hw, { adapter: 'RTX 5090' }), RangeError);

  const ref = buildReferenceSuite();
  const validDevice = {
    backend: 'd3d12',
    adapter: 'NVIDIA GeForce RTX 4090',
    isFallbackAdapter: false,
    samples: 4,
    verifiedLanePixels: 76 * PROBE_WIDTH * PROBE_HEIGHT,
    driver: '32.0.16.1692',
    revision: 'a'.repeat(40),
    revisionSource: 'supplied-unverified',
    extractedSha256: 'd'.repeat(64),
    shaderSha256: 'b'.repeat(64),
    playerSha256: 'c'.repeat(64),
    harness: 'msaa4-raster-compute',
  };
  const cases = {
    reference: ref,
    colourReadbacks: Object.values(ref.colour).flat(),
    bloomReadbacks: Object.values(ref.bloom).flat(),
  };
  assert.deepEqual(assembleNativePayload({ ...cases, device: validDevice }).device, validDevice);
  for (const mutate of [
    { backend: 'webgpu' },
    { isFallbackAdapter: true },
    { adapter: 'WARP RTX 4090' },
    { driver: '' },
    { revision: 'short' },
    { revisionSource: 'guessed' },
    { extractedSha256: '' },
    { shaderSha256: 'not-hex' },
    { samples: 1 },
    { verifiedLanePixels: 0 },
    { harness: 'compute-only-single-sample' },
  ]) {
    assert.throws(
      () => assembleNativePayload({ ...cases, device: { ...validDevice, ...mutate } }),
      RangeError,
    );
  }
});
