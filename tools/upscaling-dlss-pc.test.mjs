// SPDX-License-Identifier: MIT
// CPU-only tests for examples/kit-check/upscaling/dlss-pc.mjs: fresh-checkout
// preflight, SDK/runtime discovery, zero-dependency PNG codec, D3D12 timing
// extraction, image/temporal comparison, combined 4x-crop sheet, PASS/FAIL
// verdicts, <=60-line report.txt formatting, and C++ host contracts.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, realpathSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { PNG } from 'pngjs';
import {
  ALL_MODES,
  MAX_REPORT_LINES,
  NVIDIA_DLLS,
  NVIDIA_LICENCES,
  NVIDIA_SIGNER,
  PROOF_SCENES,
  REQUIRED_CONTROLS,
  STREAMLINE_HEADER_PINS,
  compareRgbaPictures,
  compareSequenceQuality,
  compareTemporalRgba,
  decodePng,
  decodeReference64,
  discoverNvidiaSdk,
  encodePng,
  evaluateDlssPcResults,
  extractTimings,
  formatReportTxt,
  formatSequenceLines,
  makeComparisonSheet,
  makeSideBySide,
  parseDlssPcArgs,
  parseNvidiaDriverVersion,
  prepareTempRuntime,
  resolveScenePlan,
  runPreflight,
  stageFaultyRuntime,
} from '../examples/kit-check/upscaling/dlss-pc-lib.mjs';
import { catalogEffectNames } from '../examples/kit-check/upscaling/effect-list.mjs';

const root = resolve(import.meta.dirname, '..');

function tempDir(t) {
  const dir = realpathSync(mkdtempSync(join(tmpdir(), 'rs-dlss-pc-')));
  t.after(() => rmSync(dir, { recursive: true, force: true, maxRetries: 5 }));
  return dir;
}

function makeFakeSdk(baseDir, { includeDev = true, includeNotices = true, nested = 'bin/x64', slVersion = '2.14.16.0', dlssVersion = '3.7.20.0' } = {}) {
  const dllDir = join(baseDir, nested);
  mkdirSync(dllDir, { recursive: true });
  for (const name of NVIDIA_DLLS) {
    writeFileSync(join(dllDir, name), JSON.stringify({
      trusted: true,
      signer: NVIDIA_SIGNER,
      version: name === 'nvngx_dlss.dll' ? dlssVersion : slVersion,
      release: true,
      name,
    }));
  }
  if (includeDev) {
    const devDir = join(dllDir, 'development');
    mkdirSync(devDir, { recursive: true });
    for (const name of NVIDIA_DLLS) {
      writeFileSync(join(devDir, name), JSON.stringify({
        trusted: false, signer: '', version: dlssVersion, release: false, name,
      }));
    }
  }
  if (includeNotices) {
    writeFileSync(join(baseDir, 'license.txt'), 'Streamline MIT licence text\n');
    writeFileSync(join(baseDir, 'DLSS-LICENSE.txt'), 'NVIDIA DLSS licence text\n');
  }
  return baseDir;
}

test('STREAMLINE_HEADER_PINS stays synchronized with raysynapse/device/d3d12/upscale/streamline.cmake', () => {
  const cmake = readFileSync(join(root, 'raysynapse/device/d3d12/upscale/streamline.cmake'), 'utf8');
  const pins = [...cmake.matchAll(/^streamline_header\(([^ ]+) ([a-f0-9]{64})\)/gm)].map(m => [m[1], m[2]]);
  assert.deepEqual(STREAMLINE_HEADER_PINS, pins);
});

test('dlss-pc.mjs and dlss-pc-lib.mjs have zero external npm imports so fresh checkouts run preflight', () => {
  for (const rel of ['examples/kit-check/upscaling/dlss-pc.mjs', 'examples/kit-check/upscaling/dlss-pc-lib.mjs']) {
    const src = readFileSync(join(root, rel), 'utf8');
    const imports = [...src.matchAll(/from\s+['"]([^'"]+)['"]/g)].map(m => m[1]);
    for (const spec of imports) {
      assert.ok(spec.startsWith('node:') || spec.startsWith('.'), `${rel} must not import npm package "${spec}"`);
    }
  }
});

test('parseDlssPcArgs enforces --sdk, <=15-minute post-build timeout, and up to 1000 frames', () => {
  assert.throws(() => parseDlssPcArgs([]), /--sdk <folder> is required/);
  assert.equal(parseDlssPcArgs(['--help']).help, true);
  const defaults = parseDlssPcArgs(['--sdk', '/sdk']);
  assert.equal(defaults.launcher, null);
  assert.equal(parseDlssPcArgs(['--sdk', '/sdk', '--launcher', 'queue.mjs']).launcher, 'queue.mjs');
  assert.throws(() => parseDlssPcArgs(['--sdk', '/sdk', '--launcher']), /Missing value/);
  assert.equal(defaults.scenes, 'proof');
  assert.ok(defaults.timeoutSeconds < 900, 'default post-build timeout must be under 15 minutes');
  const parsed = parseDlssPcArgs([
    '--sdk', '/sdk', '--size', '2560x1440', '--frames', '500', '--other-frames', '12',
    '--modes', 'native,quality', '--scenes', 'starter,sharpen', '--app-id', '1234', '--timeout', '600', '--fetch-slang',
  ]);
  assert.equal(parsed.frames, 500);
  assert.equal(parsed.fetchSlang, true);
  assert.equal(parseDlssPcArgs(['--sdk', '/sdk', '--no-effects']).scenes, 'starter');

  for (const bad of [
    ['--sdk'],
    ['--sdk', '/sdk', '--size', '1920'],
    ['--sdk', '/sdk', '--size', '64x64'],
    ['--sdk', '/sdk', '--frames', '4'],
    ['--sdk', '/sdk', '--frames', '1200'],
    ['--sdk', '/sdk', '--modes', 'quality,quality'],
    ['--sdk', '/sdk', '--modes', 'bogus'],
    ['--sdk', '/sdk', '--project-id', '00000000-0000-0000-0000-000000000000'],
    ['--sdk', '/sdk', '--app-id', '0'],
    ['--sdk', '/sdk', '--timeout', '5'],
    ['--sdk', '/sdk', '--timeout', '1200'],
    ['--sdk', '/sdk', '--unknown'],
  ]) assert.throws(() => parseDlssPcArgs(bad), JSON.stringify(bad));
});

test('runPreflight checks every prerequisite up front and reports each missing item on its own line', (t) => {
  const work = tempDir(t);
  const sdk = makeFakeSdk(join(work, 'sdk'));
  const fakeRoot = join(work, 'repo');
  for (const pkg of ['@gltf-transform/core', 'meshoptimizer', 'mikktspace', 'pngjs']) {
    mkdirSync(join(fakeRoot, 'node_modules', pkg), { recursive: true });
    writeFileSync(join(fakeRoot, 'node_modules', pkg, 'package.json'), '{"name":"ok"}');
  }
  const inspect = file => JSON.parse(readFileSync(file, 'utf8'));
  const ok = runPreflight({
    platform: 'win32',
    arch: 'x64',
    root: fakeRoot,
    sdk,
    outDir: work,
    findVisualStudio: () => 'C:\\VS2022',
    which: name => (name === 'cmake' || name === 'ninja') ? `C:\\bin\\${name}.exe` : null,
    bundledTools: () => ({}),
    findSlang: () => 'C:\\tools\\slangc.exe',
    discoverSdk: dir => discoverNvidiaSdk(dir, 'darwin'),
    inspectSignature: inspect,
    queryGpuDriver: () => ({ gpuName: 'NVIDIA GeForce RTX 4090', driverVersion: '32.0.15.6094' }),
    queryFreeSpace: () => 20 * 1024 ** 3,
  });
  assert.equal(ok.ok, true, ok.missing.join('; '));
  assert.equal(ok.info.driverVersion, '560.94');
  assert.equal(ok.info.streamlineVersion, '2.14.16.0');
  assert.equal(ok.info.dlssVersion, '3.7.20.0');

  assert.deepEqual(parseNvidiaDriverVersion('566.36'), { text: '566.36', tuple: [566, 36] });
  assert.deepEqual(parseNvidiaDriverVersion('32.0.15.6094'), { text: '560.94', tuple: [560, 94] });

  // Missing everything at once reports every missing requirement in one pass.
  const emptyRoot = join(work, 'fresh-checkout');
  mkdirSync(emptyRoot, { recursive: true });
  const badSdk = makeFakeSdk(join(work, 'old-sdk'), { slVersion: '2.1.0.0', dlssVersion: '2.5.0.0' });
  const bad = runPreflight({
    platform: 'win32',
    arch: 'x64',
    root: emptyRoot,
    sdk: badSdk,
    outDir: work,
    findVisualStudio: () => null,
    which: () => null,
    bundledTools: () => ({}),
    findSlang: () => null,
    discoverSdk: dir => discoverNvidiaSdk(dir, 'darwin'),
    inspectSignature: inspect,
    queryGpuDriver: () => ({ gpuName: 'NVIDIA GeForce RTX 4090', driverVersion: '512.15' }),
    queryFreeSpace: () => 1 * 1024 ** 3,
  });
  assert.equal(bad.ok, false);
  for (const pattern of [/MSVC/, /CMake/, /Ninja/, /pnpm install/, /Slang/, /Streamline version/, /DLSS version/, /driver 512\.15/, /free disk space/]) {
    assert.ok(bad.missing.some(line => pattern.test(line)), `Missing preflight line matching ${pattern}: ${bad.missing.join(' | ')}`);
  }
});

test('discoverNvidiaSdk and prepareTempRuntime reject development/unsigned/tampered DLLs and stage faulty sets', (t) => {
  const work = tempDir(t);
  const sdk = makeFakeSdk(join(work, 'streamline-sdk'));
  const found = discoverNvidiaSdk(sdk, 'darwin');
  for (const name of NVIDIA_DLLS) {
    assert.equal(found.dlls[name], join(sdk, 'bin', 'x64', name));
    assert.ok(!found.dlls[name].includes('development'));
  }
  const inspect = file => JSON.parse(readFileSync(file, 'utf8'));
  const runtimeDir = join(work, 'runtime/nvidia');
  const staged = prepareTempRuntime(found, runtimeDir, { inspect });
  assert.equal(staged.dlssVersion, '3.7.20.0');
  assert.equal(staged.streamlineVersion, '2.14.16.0');

  const missingDir = stageFaultyRuntime('missing-file', join(work, 'faulty-missing'));
  assert.equal(existsSync(join(missingDir, 'nvngx_dlss.dll')), false);
  assert.equal(existsSync(join(missingDir, 'upscale-runtime.json')), true);

  const wrongDir = stageFaultyRuntime('wrong-file', join(work, 'faulty-wrong'));
  assert.equal(existsSync(join(wrongDir, 'nvngx_dlss.dll')), true);
  const wrongLock = JSON.parse(readFileSync(join(wrongDir, 'upscale-runtime.json'), 'utf8'));
  assert.equal(wrongLock.files.length, 4);

  const devOnly = join(work, 'dev-only');
  mkdirSync(join(devOnly, 'bin/x64/development'), { recursive: true });
  for (const name of NVIDIA_DLLS) writeFileSync(join(devOnly, 'bin/x64/development', name), 'unsigned');
  writeFileSync(join(devOnly, 'license.txt'), 'MIT\n');
  assert.throws(() => discoverNvidiaSdk(devOnly, 'darwin'), /Missing required signed release DLL/);
  assert.throws(() => discoverNvidiaSdk('\\\\server\\share\\sdk', 'win32'), /network share/);

  const linked = join(work, 'linked-sdk');
  try {
    symlinkSync(sdk, linked, 'dir');
    assert.throws(() => discoverNvidiaSdk(linked, 'darwin'), /without symbolic links/);
  } catch (error) {
    if (error.code !== 'EPERM') throw error;
  }

  for (const bad of [
    () => ({ trusted: false, signer: NVIDIA_SIGNER, version: '3.7.20.0' }),
    () => ({ trusted: true, signer: 'Other Corp', version: '3.7.20.0' }),
    () => ({ trusted: true, signer: NVIDIA_SIGNER, version: '3.7' }),
    file => { const r = inspect(file); writeFileSync(file, 'tampered'); return r; },
  ]) {
    assert.throws(() => prepareTempRuntime(found, join(work, 'bad-' + Math.random()), { inspect: bad }),
      /signature|version|changed during signature verification/);
  }
});

test('SDK discovery ignores unrelated dependency notices', t => {
  const sdk = makeFakeSdk(join(tempDir(t), 'sdk'), { includeNotices: false });
  const bin = join(sdk, 'bin/x64');
  mkdirSync(join(sdk, 'external/other'), { recursive: true });
  writeFileSync(join(sdk, 'external/other/license.txt'), 'unrelated');
  writeFileSync(join(bin, 'nis.license.txt'), 'unrelated');
  writeFileSync(join(sdk, 'license.txt'), 'Streamline');
  assert.throws(() => discoverNvidiaSdk(sdk), /DLSS-LICENSE/);
  writeFileSync(join(bin, 'nvngx_dlss.license.txt'), 'DLSS');
  assert.deepEqual(discoverNvidiaSdk(sdk).licences, {
    'Streamline-LICENSE.txt': join(sdk, 'license.txt'),
    'DLSS-LICENSE.txt': join(bin, 'nvngx_dlss.license.txt'),
  });
});

test('GPU medians exclude the extra draws used to collect timestamps after the final capture', () => {
  const pass = (name, ts, dur) => ({ ph: 'X', tid: 0, name, ts, dur });
  const traceEvents = [
    { ph: 'X', tid: 100000, name: 'Hitch', ts: 0, dur: 3000 },
    pass('Opaque', 250, 1000), pass('Last pass', 1250, 100),
    pass('Opaque', 3100, 50), pass('Last pass', 3150, 5),
  ];
  const result = extractTimings({ traceEvents }, [{ cpuMs: 3 }]);
  assert.equal(result.gpuFrames, 1);
  assert.equal(result.frameGpuMedianMs, 1.1);
});

test('zero-dependency PNG codec interoperates with pngjs across all filters and comparison sheet builds 6 panels', () => {
  const w = 48, h = 24;
  const data = Buffer.alloc(w * h * 4);
  for (let y = 0; y < h; ++y) {
    for (let x = 0; x < w; ++x) {
      const i = (y * w + x) * 4;
      data[i] = (x * 5 + y * 3) & 255;
      data[i + 1] = ((x > 16 && x < 32 && y > 6 && y < 18) ? 240 : 20);
      data[i + 2] = (y * 9) & 255;
      data[i + 3] = 255;
    }
  }
  // Built-in encode -> pngjs decode and pngjs encode (every filter type 0..4) -> built-in decode.
  const encoded = encodePng({ width: w, height: h, data });
  const viaPngjs = PNG.sync.read(encoded);
  assert.equal(viaPngjs.width, w);
  assert.equal(viaPngjs.height, h);
  assert.deepEqual(viaPngjs.data, data);

  for (const filterType of [0, 1, 2, 3, 4]) {
    const pngjsBytes = PNG.sync.write({ width: w, height: h, data }, { filterType });
    const decoded = decodePng(pngjsBytes);
    assert.deepEqual(decoded.data, data, `PNG filter ${filterType} round-trip mismatch`);
  }

  // Combined 6-panel comparison sheet with 4x crop decodes cleanly in pngjs.
  const img = { width: w, height: h, data };
  const sheet = makeComparisonSheet([{ label: 'starter/quality', native: img, fsr: img, dlss: img }], {
    panelWidth: 32, panelHeight: 16, zoom: 4, gap: 2,
  });
  assert.equal(sheet.width, 6 * 32 + 5 * 2);
  assert.equal(sheet.height, 16);
  const parsedSheet = PNG.sync.read(encodePng(sheet));
  assert.equal(parsedSheet.width, sheet.width);
  assert.equal(parsedSheet.height, sheet.height);

  const strip = decodePng(encodePng(makeSideBySide([img, img])));
  assert.equal(strip.width, w * 2);
});

test('extractTimings uses real D3D12 pass names, splits fast <2ms frames, and handles explicit and gap DLSS timing', () => {
  // Two fast RTX 4090 frames (each ~1.4 ms, well under 50 ms) with real D3D12 pass names.
  const explicitTrace = {
    traceEvents: [
      { ph: 'X', tid: 0, name: 'Shadow page', ts: 1000, dur: 150 },
      { ph: 'X', tid: 0, name: 'Opaque', ts: 1150, dur: 500 },
      { ph: 'X', tid: 0, name: 'Transparent', ts: 1650, dur: 100 },
      { ph: 'X', tid: 0, name: 'Upscale compose', ts: 1750, dur: 50 },
      { ph: 'X', tid: 0, name: 'Vendor DLSS', ts: 1800, dur: 450 },
      { ph: 'X', tid: 0, name: 'Upscale spatial finish', ts: 2250, dur: 80 },
      { ph: 'X', tid: 0, name: 'Last pass', ts: 2330, dur: 20 },
      { ph: 'X', tid: 0, name: 'Shadow page', ts: 3000, dur: 170 },
      { ph: 'X', tid: 0, name: 'Opaque', ts: 3170, dur: 550 },
      { ph: 'X', tid: 0, name: 'Transparent', ts: 3720, dur: 130 },
      { ph: 'X', tid: 0, name: 'Upscale compose', ts: 3850, dur: 50 },
      { ph: 'X', tid: 0, name: 'Vendor DLSS', ts: 3900, dur: 550 },
      { ph: 'X', tid: 0, name: 'Upscale spatial finish', ts: 4450, dur: 80 },
      { ph: 'X', tid: 0, name: 'Last pass', ts: 4530, dur: 20 },
    ],
  };
  const frames = [{ cpuMs: 0.8 }, { cpuMs: 1.0 }];
  const tExplicit = extractTimings(explicitTrace, frames, null, 'dlss');
  assert.equal(tExplicit.gpuFrames, 2, 'fast frames must not merge into one bucket');
  assert.equal(tExplicit.sceneGpuMedianMs, 0.8); // (0.75 + 0.85) / 2
  assert.equal(tExplicit.upscaleGpuMedianMs, 0.63); // ((50+450+80) + (50+550+80)) / 2000
  assert.equal(tExplicit.frameGpuMedianMs, 1.45);
  assert.equal(tExplicit.dlssPassExplicit, true);

  // Without Vendor DLSS TimedPass, pre-finish GPU queue gap still captures DLSS execution.
  const gapTrace = {
    traceEvents: explicitTrace.traceEvents.filter(e => e.name !== 'Vendor DLSS'),
  };
  const tGap = extractTimings(gapTrace, frames, null, 'dlss');
  assert.equal(tGap.gpuFrames, 2);
  assert.equal(tGap.upscaleGpuMedianMs, 0.63);
  assert.equal(tGap.frameGpuMedianMs, 1.45);
  assert.equal(tGap.dlssPassExplicit, false);
});

test('compareRgbaPictures, compareTemporalRgba and compareSequenceQuality catch spatial, edge-1% and temporal regressions', () => {
  const mk = (fn) => {
    const data = Buffer.alloc(16 * 16 * 4);
    for (let p = 0; p < 256; ++p) {
      const [r, g, b] = fn(p);
      data.set([r, g, b, 255], p * 4);
    }
    return { width: 16, height: 16, data };
  };
  const ref = mk(() => [100, 100, 100]);
  const fsr = mk(p => (p < 3 ? [110, 100, 100] : [102, 100, 100]));
  const goodDlss = mk(p => (p < 3 ? [106, 100, 100] : [101, 100, 100]));
  const badEdgeDlss = mk(p => (p < 3 ? [140, 100, 100] : [100, 100, 100]));

  const fsrM = compareRgbaPictures(fsr, ref);
  const goodM = compareRgbaPictures(goodDlss, ref);
  const badEdgeM = compareRgbaPictures(badEdgeDlss, ref);
  assert.equal(compareSequenceQuality(goodM, fsrM, 'seq').ok, true);
  assert.equal(compareSequenceQuality(badEdgeM, fsrM, 'seq').ok, false);

  const refPrev = mk(() => [90, 90, 90]);
  const jitterBadPrev = mk(() => [80, 80, 80]);
  const temporalErr = compareTemporalRgba(jitterBadPrev, goodDlss, refPrev, ref);
  assert.ok(temporalErr > 5);
  assert.equal(
    compareSequenceQuality({ ...goodM, temporalRmsCode: temporalErr }, { ...fsrM, temporalRmsCode: 1.0 }, 'seq').ok,
    false,
  );
});

test('resolveScenePlan supports proof, all, and custom subsets while rejecting unknown scenes', () => {
  const effects = catalogEffectNames(join(root, 'examples/kit-check/upscaling'));
  assert.equal(effects.length, 53);
  assert.deepEqual(resolveScenePlan('proof', effects), PROOF_SCENES.map(s => s.id));
  const all = resolveScenePlan('all', effects);
  assert.equal(all[0], 'starter');
  assert.equal(all.length, 54);
  assert.deepEqual(resolveScenePlan('starter,sharpen', effects), ['starter', 'sharpen']);
  assert.throws(() => resolveScenePlan('starter,unknown-scene', effects), /Unknown scene/);
});

function buildSyntheticPassingInput() {
  const dimsFor = (w, h) => ({
    native: [w, h],
    quality: [Math.round(w / 1.5), Math.round(h / 1.5)],
    balanced: [Math.round(w / 1.7), Math.round(h / 1.7)],
    performance: [Math.round(w / 2), Math.round(h / 2)],
    ultraPerformance: [Math.round(w / 3), Math.round(h / 3)],
  });
  const makeEntry = (label, active, mode, {
    width = 1920, height = 1080, count = 12, fallback = null,
    hasTarget = false, cutObserved = false, resizeObserved = false,
    dxgiUsed = 240 * 1024 * 1024,
  } = {}) => {
    const dims = dimsFor(width, height);
    const [rw, rh] = mode ? dims[mode] : [0, 0];
    const isDlss = active === 'dlss';
    const isOff = active === 'off';
    const memory = {
      tracked: true,
      bytes: isOff ? 100 * 1024 * 1024 : 180 * 1024 * 1024,
      peak: 220 * 1024 * 1024,
      used: dxgiUsed,
      uses: isDlss && !fallback ? [{ name: 'DLSS vendor history', bytes: 32 * 1024 * 1024 }] : [],
    };
    const state = {
      active: fallback ? 'stock' : active,
      reason: fallback ?? 'none',
      detail: '',
      width: fallback ? width : rw,
      height: fallback ? height : rh,
      outputWidth: isOff ? 0 : width,
      outputHeight: isOff ? 0 : height,
      sceneSamples: isOff ? 4 : 1,
      preparing: false,
      heldLastPicture: false,
    };
    const targetState = hasTarget ? { ...state } : undefined;
    const frames = Array.from({ length: count }, (_, i) => ({
      frame: i + 1, views: 1, cloudsComing: false,
      allocations: 0, compilations: 0, rootSignatures: 0,
      rasterSamples: isOff ? 4 : 1,
      state, ...(hasTarget ? { targetState } : {}), memory,
    }));
    return {
      label, settled: true, held: 0, state, ...(hasTarget ? { targetState } : {}), memory, frames,
      cutObserved, resizeMidObserved: resizeObserved, resizeBackObserved: resizeObserved,
      pictures: [`${label}-${count}.png`],
      timings: {
        cpuMedianMs: 1.1,
        sceneGpuMedianMs: isOff ? 2.5 : 1.2,
        upscaleGpuMedianMs: isOff ? null : (isDlss ? 0.45 : 0.65),
        frameGpuMedianMs: isOff ? 2.8 : (isDlss ? 1.7 : 1.9),
      },
    };
  };
  const makeScene = (spec) => {
    const name = spec.id;
    const modes = spec.modes;
    return {
      name,
      fallback: null,
      modes,
      width: 1920,
      height: 1080,
      hdrOff: Boolean(spec.hdrOff),
      reversedDepth: Boolean(spec.reversedDepth),
      expectCut: Boolean(spec.expectCut),
      expectResize: Boolean(spec.expectResize),
      expectTarget: Boolean(spec.expectTarget),
      runs: [
        {
          provider: 'native', debugMessages: 0, outputHdr: false, reversedDepth: Boolean(spec.reversedDepth),
          entries: [
            makeEntry(`${name}-native-4x`, 'off', null, { cutObserved: Boolean(spec.expectCut), resizeObserved: Boolean(spec.expectResize) }),
            ...(spec.checkOneSample ? [makeEntry(`${name}-native-1x`, 'off', null)] : []),
          ],
        },
        {
          provider: 'fsr', debugMessages: 0, outputHdr: false, reversedDepth: Boolean(spec.reversedDepth),
          entries: modes.map(m => makeEntry(`${name}-fsr-${m}`, 'fsr31', m, {
            hasTarget: Boolean(spec.expectTarget), cutObserved: Boolean(spec.expectCut), resizeObserved: Boolean(spec.expectResize),
          })),
        },
        {
          provider: 'dlss', debugMessages: 0, outputHdr: false, reversedDepth: Boolean(spec.reversedDepth),
          entries: [
            ...modes.map(m => makeEntry(`${name}-dlss-${m}`, 'dlss', m, {
              hasTarget: Boolean(spec.expectTarget), cutObserved: Boolean(spec.expectCut), resizeObserved: Boolean(spec.expectResize),
            })),
            ...(spec.checkAutomatic ? [
              makeEntry(`${name}-dlss-automatic-quality`, 'dlss', 'quality'),
              makeEntry(`${name}-dlss-off`, 'off', null),
              makeEntry(`${name}-dlss-back`, 'dlss', 'quality'),
            ] : []),
          ],
        },
      ],
    };
  };
  const pictureMetrics = {};
  for (const spec of PROOF_SCENES) {
    pictureMetrics[spec.id] = {};
    for (const m of spec.modes) {
      pictureMetrics[spec.id][m] = {
        frame: spec.frames,
        dlssVsNative4x: { rmsCode: 1.8, worst1PctRmsCode: 5.2, temporalRmsCode: 0.9 },
        fsrVsNative4x: { rmsCode: 2.6, worst1PctRmsCode: 7.4, temporalRmsCode: 1.5 },
        dlssVsFixed64: { rmsCode: 1.1, worst1PctRmsCode: 4, temporalRmsCode: 0.8 },
        fsrVsFixed64: { rmsCode: 1.2, worst1PctRmsCode: 5, temporalRmsCode: 1 },
      };
    }
  }
  const controls = REQUIRED_CONTROLS.map(control => ({
    control,
    debugMessages: 0,
    controlIntercepts: 12,
    entry: makeEntry(`control-${control}-dlss-quality`, 'dlss', 'quality'),
    dlssVsNative4x: { rmsCode: 5.5, worst1PctRmsCode: 18.0, temporalRmsCode: 4.2 },
    fsrVsNative4x: { rmsCode: 2.6, worst1PctRmsCode: 7.4, temporalRmsCode: 1.5 },
  }));
  const fallbacks = [
    {
      name: 'missing-file', expectedReason: 'filesMissing', debugMessages: 0,
      entry: {
        state: { active: 'fsr31', reason: 'filesMissing', support: { dlss: { reason: 'filesMissing' } } },
        pictures: ['fallback-missing-file-08.png'],
      },
    },
    {
      name: 'wrong-file', expectedReason: 'signatureRejected', debugMessages: 0,
      entry: {
        state: { active: 'fsr31', reason: 'signatureRejected', support: { dlss: { reason: 'signatureRejected' } } },
        pictures: ['fallback-wrong-file-08.png'],
      },
    },
  ];
  const memorySoak = {
    debugMessages: 0,
    entry: makeEntry('memory-500-dlss-quality', 'dlss', 'quality', { count: 500 }),
  };
  const makeTiming = (tag, w, h, dxgiUsed) => ({
    runs: [
      {
        provider: 'native', debugMessages: 0,
        entries: [
          makeEntry(`timing-${tag}-native-4x`, 'off', null, { width: w, height: h, dxgiUsed }),
          makeEntry(`timing-${tag}-native-1x`, 'off', null, { width: w, height: h, dxgiUsed }),
        ],
      },
      { provider: 'fsr', debugMessages: 0, entries: [makeEntry(`timing-${tag}-fsr-quality`, 'fsr31', 'quality', { width: w, height: h, dxgiUsed })] },
      { provider: 'dlss', debugMessages: 0, entries: [makeEntry(`timing-${tag}-dlss-quality`, 'dlss', 'quality', { width: w, height: h, dxgiUsed })] },
    ],
  });
  return {
    adapter: 'NVIDIA GeForce RTX 4090',
    driverVersion: '560.94',
    streamlineVersion: '2.14.16.0',
    dlssVersion: '3.7.20.0',
    width: 1920,
    height: 1080,
    modes: ALL_MODES,
    scenes: PROOF_SCENES.map(makeScene),
    pictureMetrics,
    controls,
    fallbacks,
    memorySoak,
    resolutionTimings: {
      '1440p': makeTiming('1440p', 2560, 1440, 420 * 1024 * 1024),
      // 4K DXGI CurrentUsage legitimately exceeds 1 GiB without failing.
      '4k': makeTiming('4k', 3840, 2160, 1500 * 1024 * 1024),
    },
    outDir: 'out/dlss-pc/run-test',
  };
}

test('fixed-time reference keeps fractional display values for both spatial and temporal error', () => {
  const bytes = Buffer.alloc(8);
  for (let i = 0; i < 3; ++i) bytes.writeUInt16LE(65, i * 2);
  bytes.writeUInt16LE(255 * 64, 6);
  const mean = decodeReference64(bytes, 1, 1);
  const one = { width: 1, height: 1, data: Buffer.from([1, 1, 1, 255]) };
  assert.equal(mean.data[0], 1 + 1 / 64);
  assert.equal(compareRgbaPictures(one, mean).rmsCode, 0.016);
  assert.equal(compareTemporalRgba(one, one, one, mean), 0.016);
  assert.throws(() => decodeReference64(bytes, 2, 1), /reference size/);
  bytes.writeUInt16LE(255 * 64 + 1);
  assert.throws(() => decodeReference64(bytes, 1, 1), /reference sum/);
});

test('both references cover every sequence and only native 4x decides image quality', () => {
  const input = buildSyntheticPassingInput();
  const metrics = input.pictureMetrics.particles.quality;
  metrics.dlssVsFixed64.temporalRmsCode = 2;
  const result = evaluateDlssPcResults(input);
  assert.equal(result.ok, true, result.summaryLine);
  const text = formatReportTxt({ verdict: result });
  assert.match(text, /first run failed 10 of 12/);
  assert.match(text, /particles\/quality .*native 4x PASS .*fixed 64 FAIL/);
  const rows = formatSequenceLines(result).slice(2);
  assert.equal(rows.length, PROOF_SCENES.flatMap(s => s.modes).length);
  for (const row of rows) assert.match(row, /native 4x PASS .*fixed 64 (PASS|FAIL)/);
  metrics.dlssVsFixed64.temporalRmsCode = 1;
  metrics.dlssVsNative4x.rmsCode = 3;
  const miss = evaluateDlssPcResults(input);
  assert.equal(miss.ok, false);
  assert.match(formatReportTxt({ verdict: miss }), /particles\/quality .*native 4x FAIL .*fixed 64 PASS/);
  const many = { ...miss, sequenceChecks: Array(100).fill(miss.sequenceChecks[0]) };
  assert.equal(formatSequenceLines(many).length, 102);
  const short = formatReportTxt({ verdict: many });
  assert.match(short, /sequences.txt for all 100/);
  assert.ok(short.trimEnd().split('\n').length <= MAX_REPORT_LINES);
});

test('evaluateDlssPcResults gates image quality, GPU timings, hud-feed target, controls, fallbacks, 500-frame soak, 1440p/4K, and report.txt <= 60 lines', () => {
  const clean = evaluateDlssPcResults(buildSyntheticPassingInput());
  assert.equal(clean.ok, true, clean.summaryLine);
  assert.match(clean.summaryLine, /^PASS: 8 scene\(s\), 5 mode\(s\) \(DLSS 3\.7\.20\.0 on NVIDIA GeForce RTX 4090/);
  assert.equal(clean.memoryDelta500Bytes, 0);

  const reportTxt = formatReportTxt({ verdict: clean, elapsedSeconds: 210.5 });
  const reportLines = reportTxt.trimEnd().split('\n');
  assert.equal(reportLines[0], 'PASS');
  assert.ok(reportLines.length <= MAX_REPORT_LINES, `report.txt has ${reportLines.length} lines > ${MAX_REPORT_LINES}`);
  assert.match(reportTxt, /GPU 1440P/);
  assert.match(reportTxt, /GPU 4K/);
  assert.match(reportTxt, /500-frame memory delta: 0 bytes/);
  assert.match(reportTxt, /wrong-jitter-sign: CAUGHT/);
  assert.match(reportTxt, /wrong-motion-scale: CAUGHT/);
  assert.match(reportTxt, /wrong-depth-direction: CAUGHT/);

  const mutations = [
    ['shutdown timeout', x => { x.shutdownFailures = ['starter-moving-dlss']; }, /starter-moving-dlss: RUN FAIL: dlss-pc pipeline shutdown timed out/],
    ['WARP adapter', x => { x.adapter = 'Microsoft Basic Render Driver'; }, /NVIDIA RTX hardware adapter/],
    ['mid-run fallback', x => { x.scenes[0].runs[2].entries[0].frames[2].state = { active: 'fsr31' }; }, /frame 3: expected a completed dlss/],
    ['target fallback', x => { x.scenes.find(s => s.name === 'hud-feed').runs[2].entries[0].frames[3].targetState = { active: 'fsr31' }; }, /frame 4: render-target active=fsr31/],
    ['missing negative control', x => { x.controls[0].dlssVsNative4x = null; }, /control wrong-jitter-sign: missing image comparison/],
    ['incomplete control', x => { delete x.controls[0].dlssVsNative4x.temporalRmsCode; }, /control wrong-jitter-sign: missing image comparison/],
    ['missing temporal reference', x => { delete x.pictureMetrics.particles.quality.fsrVsNative4x.temporalRmsCode; }, /particles\/quality: missing image comparison/],
    ['missing fixed reference', x => { delete x.pictureMetrics.particles.quality.fsrVsFixed64; }, /particles\/quality fixed 64: missing image comparison/],
    ['debug message', x => { x.scenes[0].runs[2].debugMessages = 2; }, /D3D12 debug layer/],
    ['DLSS worse RMS than FSR', x => { x.pictureMetrics['starter-moving'].quality.dlssVsNative4x.rmsCode = 4.9; }, /starter-moving\/quality: DLSS rms 4\.9 > FSR 2\.6/],
    ['DLSS worse edge-1% than FSR', x => { x.pictureMetrics['blended-glass'].quality.dlssVsNative4x.worst1PctRmsCode = 9.9; }, /blended-glass\/quality: DLSS edge-1%/],
    ['DLSS worse temporal than FSR', x => { x.pictureMetrics['particles'].quality.dlssVsNative4x.temporalRmsCode = 2.5; }, /particles\/quality: DLSS temporal/],
    ['missing image metric', x => { delete x.pictureMetrics['starter-still'].quality; }, /starter-still\/quality: missing image comparison/],
    ['missing GPU frame timing', x => { x.scenes[0].runs[2].entries[1].timings.frameGpuMedianMs = null; }, /missing GPU frame timing/],
    ['missing GPU upscale timing', x => { x.scenes[0].runs[2].entries[1].timings.upscaleGpuMedianMs = null; }, /missing GPU upscale timing/],
    ['hud-feed render-target silent fallback', x => { x.scenes.find(s => s.name === 'hud-feed').runs[2].entries[0].targetState.active = 'fsr31'; }, /render-target active=fsr31, expected dlss/],
    ['HDR output unexpectedly active', x => { x.scenes[0].runs[2].outputHdr = true; }, /HDR output was active/],
    ['mid-sequence cut missing', x => { x.scenes.find(s => s.name === 'starter-cut').runs[2].entries[0].cutObserved = false; }, /mid-sequence cut was not observed/],
    ['live resize missing', x => { x.scenes.find(s => s.name === 'starter-resize').runs[2].entries[0].resizeMidObserved = false; }, /live resize/],
    ['Off->DLSS recovery failed', x => { x.scenes[0].runs[2].entries.at(-1).state.active = 'fsr31'; }, /Off->DLSS recovery failed/],
    ['control passed image gate', x => { x.controls[0].dlssVsNative4x = { rmsCode: 1.5, worst1PctRmsCode: 4.0, temporalRmsCode: 0.7 }; }, /control wrong-jitter-sign: deliberately wrong input unexpectedly passed/],
    ['control zero intercepts', x => { x.controls[1].controlIntercepts = 0; }, /intercepted only 0/],
    ['missing-file fallback wrong reason', x => { x.fallbacks[0].entry.state.reason = 'evaluationFailed'; }, /fallback missing-file/],
    ['500-frame memory growth', x => { x.memorySoak.entry.frames[499].memory = { ...x.memorySoak.entry.frames[499].memory, bytes: 181 * 1024 * 1024 }; }, /memory-500: tracked GPU memory grew/],
    ['missing 4K timing', x => { x.resolutionTimings['4k'].runs[2].entries = []; }, /timing-4k: missing dlss-quality/],
  ];
  for (const [label, mutate, expected] of mutations) {
    const copy = structuredClone(buildSyntheticPassingInput());
    mutate(copy);
    const verdict = evaluateDlssPcResults(copy);
    assert.equal(verdict.ok, false, `${label} must fail`);
    assert.match(verdict.summaryLine, /^FAIL: /, `${label} starts with FAIL:`);
    assert.match(verdict.summaryLine, expected, `${label} names its reason`);
    const failReport = formatReportTxt({ verdict });
    const failLines = failReport.trimEnd().split('\n');
    assert.match(failLines[0], /^FAIL: /);
    assert.ok(failLines.length <= MAX_REPORT_LINES, `${label} fail report exceeded ${MAX_REPORT_LINES} lines`);
  }
});

test('dlss-pc.mjs CLI stops by itself with --help or preflight MISSING + FAIL on non-Windows', () => {
  const script = join(root, 'examples/kit-check/upscaling/dlss-pc.mjs');
  const help = spawnSync(process.execPath, [script, '--help'], { encoding: 'utf8', timeout: 30000 });
  assert.ifError(help.error);
  assert.equal(help.status, 0, help.stderr);
  assert.match(help.stdout, /--sdk <folder>/);

  const fail = spawnSync(process.execPath, [script, '--sdk', '/nonexistent-dlss-sdk'], { encoding: 'utf8', timeout: 30000 });
  assert.ifError(fail.error);
  assert.equal(fail.status, 1);
  const lines = fail.stdout.trim().split(/\r?\n/);
  assert.ok(lines.some(l => l.startsWith('MISSING: ')), 'preflight must print MISSING lines');
  assert.match(lines.at(-1), /^FAIL: /);
});

test('dlss-pc.cpp, window-capture.hpp, upscale-fallbacks.hpp and effects-blend.hpp preserve native contracts', () => {
  const dlssCpp = readFileSync(join(root, 'examples/kit-check/upscaling/dlss-pc.cpp'), 'utf8');
  const dlssCmake = readFileSync(join(root, 'examples/kit-check/upscaling/dlss-pc.cmake'), 'utf8');
  const captureHpp = readFileSync(join(root, 'examples/kit-check/upscaling/window-capture.hpp'), 'utf8');
  const fallbacksHpp = readFileSync(join(root, 'examples/kit-check/upscaling/upscale-fallbacks.hpp'), 'utf8');
  const blendHpp = readFileSync(join(root, 'examples/kit-check/upscaling/effects-blend.hpp'), 'utf8');

  // dlss-pc.cpp: no pre-Pipeline DXGI/D3D12, safe RAII Watchdog (join before CloseHandle),
  // all 3 negative controls, render-target state, reversedDepth, resize, cut, Off->DLSS, profiler.json.
  assert.doesNotMatch(dlssCpp, /CreateDXGIFactory|D3D12CreateDevice/);
  assert.match(dlssCpp, /class Watchdog[\s\S]*SetEvent\(event\);[\s\S]*worker\.join\(\);[\s\S]*CloseHandle\(event\);/);
  assert.match(dlssCpp, /class ControlHook[\s\S]*wrongJitterSign[\s\S]*wrongMotionScale[\s\S]*wrongDepthDirection/);
  assert.match(dlssCpp, /pipeline\.upscaleState\(0\)/);
  assert.match(dlssCpp, /profiler\.json\(\)/);
  assert.match(dlssCpp, /referenceSamples = 64;[\s\S]*view\.period = referenceSamples;[\s\S]*effects\.feedback = 0;/);
  const sr = readFileSync(join(root, 'raysynapse/device/d3d12/upscale/upscale.cpp'), 'utf8');
  assert.doesNotMatch(sr, /sl::DLSSPreset::/);
  assert.match(dlssCpp, /dlss-back/);
  assert.match(dlssCpp, /\.reversedDepth = opt\.reversedDepth/);
  assert.match(dlssCmake, /raysynapse_stage_upscaling\(game\)/);
  assert.match(dlssCmake, /raysynapse_stage_upscale_notices\(game\)/);
  assert.doesNotMatch(dlssCmake, /RAYSYNAPSE_UPSCALE_TESTING/);

  // window-capture.hpp undefs near/far/small after Win32 headers and provides readPngRgba.
  const wrlIdx = captureHpp.indexOf('#include <wrl/client.h>');
  const undefIdx = captureHpp.indexOf('#undef near');
  assert.ok(wrlIdx > 0 && undefIdx > wrlIdx, 'window-capture.hpp must undef near/far/small after <wrl/client.h>');
  assert.match(captureHpp, /#undef far/);
  assert.match(captureHpp, /#undef small/);
  assert.match(captureHpp, /readPngRgba/);
  assert.match(captureHpp, /\[26\]/);

  // upscale-fallbacks.hpp proves all 4 failure reasons, live non-held Part B fallback + non-blank PNG, and 0 leaks.
  for (const token of ['filesMissing', 'signatureRejected', 'hardwareUnsupported', 'memoryRefused',
                       'requireLiveDraw', '!state.heldLastPicture', 'readPngRgba(refusedPng)',
                       'ResourceTracker::live.load() == 0', 'spawnSelfCase']) {
    assert.ok(fallbacksHpp.includes(token), `upscale-fallbacks.hpp missing ${token}`);
  }
  assert.match(blendHpp, /UpscaleActive::dlss/, 'virtual-mirrors accepts DLSS as active super-resolution');
});
