import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import test from 'node:test';
import { lacks, slangc } from '../../../tools/shader-tools.mjs';
import { buildReferenceSuite } from '../finish-oracle.mjs';
import {
  PROBE_SLANG,
  REPO_ROOT,
  buildSlangArgs,
  hashSharedShaders,
  extractResolve,
  compileProbeShader,
} from './compile.mjs';
import {
  MODE_BLOOM,
  MODE_COLOUR,
  PARAMS_BYTE_LENGTH,
  PROBE_HEIGHT,
  PROBE_WIDTH,
  assembleProbePayload,
  buildBloomField,
  buildSwatchField,
  buildUniformBuffer,
  extractFieldRGB,
  extractPixelRGB,
  extractPixelUnorm8,
  requireFourLanes,
} from './harness.mjs';
import {
  createProbeServer,
  parseArgs,
  resolveHardware,
  resolveRevision,
} from './capture.mjs';

test('resolve functions come verbatim from the selected engine, not a local equation', () => {
  const shader = readFileSync(resolve(REPO_ROOT, 'raysynapse/device/shaders/resolve.slang'), 'utf8').replaceAll('\r\n', '\n');
  const generated = extractResolve(shader);
  for (const fn of ['sceneUnits', 'readScene', 'bloomPixel', 'coveredBloom', 'opticalBloom']) {
    const start = shader.indexOf(' ' + fn + '(');
    assert.ok(start > 0);
    const body = shader.slice(shader.lastIndexOf('\n', start)+1, shader.indexOf('\n}',start)+2);
    assert.ok(generated.includes(body), fn + ' must exactly match production');
  }
  assert.ok(generated.includes('exposed+=opticalBloom(pixel,bloomCenter)*(frame.finishBloom.x*.25);'));
  assert.throws(() => extractResolve(shader.replace('float3 opticalBloom(', 'float3 changed(')), /anchor/);
  assert.throws(() => extractResolve(shader+shader), /anchor/);
  const probe = readFileSync(PROBE_SLANG, 'utf8');
  assert.match(probe, /#include "raysynapse\/device\/shaders\/display.slang"/);
  assert.match(probe, /#include "resolve-probe.generated.slang"/);
  assert.doesNotMatch(probe, /float3 (?:opticalBloom|bloomPixel|toFinishedDisplay)\(/);
});

test('Slang emits real raster and compute paths', {skip: lacks('Slang')}, () => {
  const { wgslSource, vertex, fragment } = compileProbeShader({
    outPath: resolve(REPO_ROOT,'out/finish-probe/qa/probe.wgsl'), slangc,
  });
  assert.match(vertex, /@vertex/);
  assert.match(fragment, /@builtin\(sample_index\)/);
  assert.equal(wgslSource.match(/texture_multisampled_2d/g)?.length, 2);
  assert.match(wgslSource, /@compute/);
  assert.match(wgslSource, /textureLoad/);
});

test('compile helpers produce deterministic shared shader hashes and WGSL slangc flags', () => {
  const digestA = hashSharedShaders(REPO_ROOT);
  const digestB = hashSharedShaders(REPO_ROOT);
  assert.match(digestA, /^[a-f0-9]{64}$/);
  assert.equal(digestA, digestB);

  const args = buildSlangArgs({ outPath: 'out/finish-probe/probe.wgsl' });
  assert.equal(args[0], PROBE_SLANG);
  assert.ok(args.includes('-stage') && args.includes('compute'));
  assert.ok(args.includes('-entry') && args.includes('csProbe'));
  assert.ok(args.includes('-target') && args.includes('wgsl'));
  assert.ok(args.includes('-matrix-layout-column-major'));
  assert.ok(args.includes('-DWEB=1'));
  assert.ok(args.includes('-DFOUR_SAMPLES=1') && args.includes('-DPHOTOMETRIC=1'));
});

test('coverage carries area independently of colour and leaves the post-coverage control available', () => {
  const ref = buildReferenceSuite(), mode = MODE_BLOOM, finish = ref.finish;
  for (const item of [...ref.bloom.phases32, ...ref.bloom.centerEdge]) {
    const field = buildBloomField(item);
    const [x,y] = item.coord;
    let area = 0;
    for (let i=0; i<field.length; i+=4) {
      const px = i/4 % PROBE_WIDTH, py = Math.floor(i/4 / PROBE_WIDTH);
      const weight = Math.max(0, 1 - Math.abs(px - x)) * Math.max(0, 1 - Math.abs(py - y));
      assert.ok(Math.abs(field[i+3] - weight) < 1e-6);
      area += field[i+3];
      for (let c=0; c<3; ++c) assert.ok(Math.abs(field[i+c] - item.inputLinear[c]*weight) < 1e-5);
    }
    assert.ok(Math.abs(area - 1) < 1e-6);
  }
  assert.equal(buildSwatchField([0,0,0])[3], 1);
  assert.equal(new Float32Array(buildUniformBuffer({ mode, finish }))[10], 1);
  assert.equal(new Float32Array(buildUniformBuffer({ mode, finish, coverageBloom: true }))[10], 2);
  assert.equal(parseArgs(['--coverage-bloom']).coverageBloom, true);
  assert.throws(() => parseArgs(['--geometry', 'nominal', '--coverage-bloom']), /geometry/);
});

test('uniform buffer and input field packing match shader layout and bilinear coverage', () => {
  const ref = buildReferenceSuite();
  const buf = buildUniformBuffer({
    width: PROBE_WIDTH,
    height: PROBE_HEIGHT,
    mode: MODE_COLOUR,
    finish: ref.finish,
    exposure: ref.exposure,
  });
  assert.equal(buf.byteLength, PARAMS_BYTE_LENGTH);
  assert.equal(buf.byteLength,112);
  const f32 = new Float32Array(buf);
  assert.deepEqual([...f32.slice(0, 4)], [21, 16, MODE_COLOUR, 0]);
  assert.equal(f32[4], 1);
  assert.equal(f32[5], 0);
  assert.equal(f32[6], 1);
  assert.equal(f32[7], 1);
  assert.ok(Math.abs(f32[8] - 0.12) < 1e-6);
  assert.equal(f32[9], 0);
  assert.equal(f32[10], 1);
  assert.equal(f32[11], 0);
  assert.equal(f32[15], 1);
  assert.equal(f32[27], 1);

  const bloomBuf = buildUniformBuffer({ mode: MODE_BLOOM, finish: ref.finish, exposure: 1 });
  assert.equal(new Float32Array(bloomBuf)[2], MODE_BLOOM);

  const swatch = buildSwatchField([12, 4, 0.5]);
  assert.equal(swatch.length, PROBE_WIDTH * PROBE_HEIGHT * 4);
  assert.deepEqual(extractPixelRGB(swatch, 0, 0), [12, 4, 0.5]);
  assert.deepEqual(extractPixelRGB(swatch, PROBE_WIDTH - 1, PROBE_HEIGHT - 1), [12, 4, 0.5]);

  for (const item of [...ref.bloom.phases32, ...ref.bloom.centerEdge]) {
    const field = buildBloomField(item);
    let sumR = 0, sumG = 0, sumB = 0;
    for (let i = 0; i < field.length; i += 4) {
      sumR += field[i];
      sumG += field[i + 1];
      sumB += field[i + 2];
    }
    assert.ok(Math.abs(sumR - item.inputLinear[0]) < 1e-5, item.id);
    assert.ok(Math.abs(sumG - item.inputLinear[1]) < 1e-5, item.id);
    assert.ok(Math.abs(sumB - item.inputLinear[2]) < 1e-5, item.id);
  }

  const pixelCount = PROBE_WIDTH * PROBE_HEIGHT;
  const laneTest = new Float32Array(pixelCount*4);
  for (let i=0;i<pixelCount;i++) laneTest[i*4+3]=0x4321;
  requireFourLanes(laneTest,pixelCount);
  laneTest[3] = 0x1111;
  assert.throws(() => requireFourLanes(laneTest,pixelCount), /Missing 4x/);
  assert.throws(() => requireFourLanes(laneTest,pixelCount+1), /Incomplete/);
  const halfPhase = buildBloomField(ref.bloom.phases32[4]);
  assert.deepEqual(extractPixelRGB(halfPhase, 6, 8), [4, 4, 4]);
  assert.deepEqual(extractPixelRGB(halfPhase, 7, 8), [4, 4, 4]);
  assert.deepEqual(extractPixelRGB(halfPhase, 5, 8), [0, 0, 0]);

  const flat2 = buildBloomField(ref.bloom.constantGrey[1]);
  assert.deepEqual(extractPixelRGB(flat2, 0, 0), [2, 2, 2]);
  assert.deepEqual(extractPixelRGB(flat2, 20, 15), [2, 2, 2]);

  const empty = buildBloomField(ref.bloom.emptyField);
  assert.equal(empty.every((v) => v === 0), true);

  assert.throws(() => buildBloomField({ kind: 'phase', coord: [21, 8], inputLinear: [8, 8, 8] }), RangeError);
});

test('readback extraction and schema 2 payload assembly enforce provenance and bounds', () => {
  const uint4 = new Uint32Array(PROBE_WIDTH * PROBE_HEIGHT * 4);
  const offset = (2 * PROBE_WIDTH + 5) * 4;
  uint4[offset] = 109;
  uint4[offset + 1] = 200;
  uint4[offset + 2] = 0;
  uint4[offset + 3] = 255;
  assert.deepEqual(extractPixelUnorm8(uint4, 5, 2), [109 / 255, 200 / 255, 0]);

  uint4[offset] = 256;
  assert.throws(() => extractPixelUnorm8(uint4, 5, 2), RangeError);

  const float4 = new Float32Array(PROBE_WIDTH * PROBE_HEIGHT * 4);
  float4[0] = 0.25;
  float4[1] = 0.5;
  float4[2] = 0.75;
  const rgb = extractFieldRGB(float4);
  assert.equal(rgb.length, PROBE_WIDTH * PROBE_HEIGHT * 3);
  assert.deepEqual(rgb.slice(0, 3), [0.25, 0.5, 0.75]);

  const ref = buildReferenceSuite();
  const validDevice = {
    backend: 'webgpu',
    adapter: 'NVIDIA GeForce RTX 4090',
    isFallbackAdapter: false,
    samples: 4,
    driver: '566.36',
    browser: 'Chromium 135.0.0.0',
    revision: 'a'.repeat(40),
    shaderSha256: 'b'.repeat(64),
    playerSha256: 'c'.repeat(64),
    harness: 'msaa4-raster-compute',
    verifiedLanePixels:76*21*16,
  };
  const cases = { reference:ref, colourReadbacks:Object.values(ref.colour).flat(),
    bloomReadbacks:Object.values(ref.bloom).flat() };
  const make = device => assembleProbePayload({ ...cases, device });
  assert.equal(make(validDevice).schemaVersion, 2);
  for (const change of [{ isFallbackAdapter:true }, { revision:'short' }, { adapter:'Other GPU' },
    { samples:1 }, { verifiedLanePixels:0 }, { harness:'compute-only-single-sample' }])
    assert.throws(() => make({...validDevice, ...change}), RangeError);
  assert.throws(() => assembleProbePayload({...cases, device: validDevice, colourReadbacks: []}),RangeError);
});

test('exports are labelled unverified and checkout hashes require both shared shaders from HEAD', () => {
  const sha='a'.repeat(40);
  assert.throws(() => resolveRevision(undefined, REPO_ROOT, null), /provide --revision/);
  assert.deepEqual(resolveRevision(sha, REPO_ROOT, null), {revision:sha, revisionSource:'supplied-unverified'});
  const reads=[];
  const git=(command, ref) => {
    if(command === 'rev-parse') return sha+'\n';
    assert.equal(command,'show');
    assert.match(ref,/^HEAD:/);
    reads.push(ref);
    return readFileSync(resolve(REPO_ROOT,ref.slice(5)),'utf8').replace(/\r?\n/g,'\r\n');
  };
  assert.deepEqual(resolveRevision(undefined, REPO_ROOT, git),{revision:sha, revisionSource:'verified-head-shaders'});
  assert.deepEqual(reads,['HEAD:raysynapse/device/shaders/display.slang','HEAD:raysynapse/device/shaders/resolve.slang']);
  assert.throws(() => resolveRevision('b'.repeat(40), REPO_ROOT, git), /does not match HEAD/);
  assert.throws(() => resolveRevision(sha, REPO_ROOT, (command,ref) =>
    ref.endsWith('resolve.slang') ? 'changed' : git(command,ref)), /differs from HEAD/);
});

test('CLI parsing, provenance helpers, and loopback probe server enforce constraints', async () => {
  const parsed = parseArgs([
    '--out', 'out/custom.json',
    '--revision', '0123456789abcdef0123456789abcdef01234567',
    '--driver', '566.36',
    '--adapter', 'NVIDIA GeForce RTX 4090',
    '--channel', 'chromium',
    '--headed',
    '--eval',
  ]);
  assert.equal(parsed.headless, false);
  assert.equal(parsed.evaluate, true);
  assert.equal(parsed.channel, 'chromium');
  assert.equal(resolveRevision(parsed.revision, REPO_ROOT, null).revision, parsed.revision);
  assert.throws(() => resolveRevision('not-a-sha'), RangeError);
  assert.throws(() => parseArgs(['--unknown']), RangeError);
  assert.throws(() => parseArgs(['--out']), RangeError);

  const info = { description: '', vendor:'nvidia', isFallbackAdapter:false };
  const hardware = { deviceString:'NVIDIA GeForce RTX 4090', driverVersion:'32.0.16.1692' };
  const actual = resolveHardware(info, hardware);
  assert.equal(actual.adapter, hardware.deviceString);
  assert.equal(actual.driver,hardware.driverVersion);
  assert.throws(() => resolveHardware({...info,isFallbackAdapter:true}, hardware));
  assert.throws(() => resolveHardware({...info,description:'NVIDIA 3060'}, hardware));
  assert.throws(() => resolveHardware(info, {...hardware,driverVersion:''}));
  assert.throws(() => resolveHardware(info, {...hardware,deviceString:'Other GPU'}, {adapter:'RTX 4090'}));
  assert.throws(() => resolveHardware(info, hardware,{driver:'spoofed'}));
  assert.throws(() => parseArgs(['--wgsl','unverified.wgsl']));

  const server = await createProbeServer();
  try {
    const rootRes = await fetch(server.url);
    assert.equal(rootRes.status, 200);
    assert.ok((await rootRes.text()).includes('runWebGpuProbe'));

    const runnerRes = await fetch(`${server.url}webgpu-runner.mjs`);
    assert.equal(runnerRes.status, 200);

    const missingRes = await fetch(`${server.url}missing.js`);
    assert.equal(missingRes.status, 404);

    const postRes = await fetch(server.url, { method: 'POST' });
    assert.equal(postRes.status, 405);
  } finally {
    await server.close();
  }
});
