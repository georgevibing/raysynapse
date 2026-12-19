// Launch the two isolated test builds. No changes to the ordinary viewer or its assets.
import { createRequire } from 'node:module';
import { createServer } from 'node:http';
import { createReadStream, readFileSync, readdirSync, writeFileSync, mkdirSync, existsSync } from 'node:fs';
import { join, resolve, extname, relative } from 'node:path';
import { parseArgs } from 'node:util';
import { spawnSync } from 'node:child_process';
import assert from 'node:assert/strict';
import { width, height, variants, sha, parseStage, path, checkFrame, checkNormals, checkMipPalette, pixels, summary, budgets } from './verify.mjs';

const require = createRequire(import.meta.url);
const { PNG } = require('pngjs');
const { values: options } = parseArgs({ options: {
  ...Object.fromEntries(['native', 'web', 'pack', 'stage', 'rig', 'out', 'mode', 'variants', 'api', 'samples', 'frames',
    'warm', 'trials', 'route', 'poses', 'adapter', 'looks', 'capture-at', 'surface-stage', 'proof-at', 'normal-center'].map(k => [k, { type: 'string' }])),
  trace: { type: 'boolean' },
  headed: { type: 'boolean' },
} });
if (!options.pack || !options.out)
  throw Error('Pass --pack SCENE.pack --out FRESH --mode capture|preflight|timing|control [--api native|web|both] [--variants default,cinema]');
const destination = resolve(options.out);
const mode = options.mode ?? 'preflight';
const backend = options.api ?? 'both';
if (options.trace) assert(backend !== 'native' && ['preflight','timing'].includes(mode),
  '--trace requires --api web|both and --mode preflight|timing');
const native = resolve(options.native ?? 'win/player');
const web = resolve(options.web ?? 'web/player');
const pack = resolve(options.pack);
const stagePath = options.stage ? resolve(options.stage) : null;
const rigPath = options.rig ? resolve(options.rig) : null;
assert(!rigPath || stagePath, '--rig requires --stage');
const stage = stagePath ? parseStage(readFileSync(stagePath, 'utf8')) : null;
const surfacePath = options['surface-stage'] ? resolve(options['surface-stage']) : null;
if (surfacePath) {
  assert(stage && rigPath && stage.surfaceDraw == null, 'Start with an uncorrected stage and a rig');
  const { surfaceDraw, ...control } = parseStage(readFileSync(surfacePath, 'utf8'));
  assert(surfaceDraw != null, 'Supply a matching stage with rig-surface');
  assert.deepEqual(control, stage, 'Only the rig surface may change');
  const withoutSurface = text => text.split(/\r?\n/).map(x => x.trim())
    .filter(x => x && !x.startsWith('#') && !x.startsWith('rig-surface '));
  assert.deepEqual(withoutSurface(readFileSync(surfacePath, 'utf8')), withoutSurface(readFileSync(stagePath, 'utf8')));
}
const samples = +(options.samples ?? (stage ? 4 : 1));
assert(!stage || samples === 4, 'A stage must use 4x photometric rendering');
const warm = +(options.warm ?? (mode === 'capture' ? 0 : 60));
const frames = +(options.frames ?? (mode === 'capture' ? 1 : 360));
const trials = +(options.trials ?? (mode === 'timing' || mode === 'control' ? 3 : 1));
const proofAt = +(options['proof-at'] ?? Math.min(7, warm + frames - 1));
assert(Number.isInteger(proofAt) && proofAt >= 0 && proofAt < warm + frames, 'Invalid proof tick');
const route = options.route ?? 'orbit';
const looks = options.looks ? JSON.parse(readFileSync(options.looks)) : { ...variants };
if (surfacePath) looks.surface = { ...looks.viewer, surface: true };
const requested = (options.variants ?? 'default,cinema').split(',');
const normalCenter = options['normal-center']?.split(',').map(s => s.trim() ? Number(s) : NaN);
if (normalCenter) {
  assert(mode !== 'capture' && requested.some(name => looks[name]?.debug === 6),
    '--normal-center requires normal inspection in preflight, control or timing mode');
  assert(normalCenter.length === 3 && Math.abs(Math.hypot(...normalCenter) - 1) < 1e-5,
    '--normal-center expects a unit world normal x,y,z at the proof frame');
}
if (surfacePath) assert.deepEqual(requested, ['viewer', 'surface'], 'Pair --variants viewer,surface');
const compareGPU = options.adapter ?? '4090';
const captures = options['capture-at']?.split(',').map(Number);
const custom = options.poses ? JSON.parse(readFileSync(options.poses)) : null;
const apis = backend === 'both' ? ['native', 'web'] : [backend];
const hashFile = p => sha(readFileSync(p));
function writeJson(file, record) {
  writeFileSync(file, JSON.stringify(record, null, 2) + '\n', { flag: 'wx' });
}
assert(['capture', 'preflight', 'timing', 'control'].includes(mode));
assert(['orbit', 'light', 'take'].includes(route));
assert([1, 4].includes(samples));
assert(['native', 'web', 'both'].includes(backend));
assert(Number.isInteger(frames) && frames >= 1 && frames <= 3600);
assert(Number.isInteger(warm) && warm >= 0 && warm <= 600);
assert(Number.isInteger(trials) && trials >= 1 && trials <= 12);
assert(!captures || (mode === 'capture' && captures.length &&
  captures.every(k => Number.isInteger(k) && k >= 0 && k < frames)));
assert.equal(new Set(requested).size, requested.length);
assert.deepEqual(looks.default, variants.default, 'Control look must remain unchanged');
for (const name of requested) {
  assert(/^[a-z0-9][a-z0-9-]{0,40}$/.test(name) && Object.hasOwn(looks, name), 'Unknown look ' + name);
  const x = looks[name];
  assert(!x.surface || (name === 'surface' && surfacePath));
  assert(typeof x.studio === 'boolean' && typeof x.filmic === 'boolean');
  assert([x.temperature, x.contrast, x.saturation, x.bloom, x.debug].every(Number.isFinite));
  assert(Number.isInteger(x.debug));
}
assert(compareGPU.length >= 3 && !existsSync(destination), 'Supply a new output directory and explicit GPU model');
const programs = {};
const sources = {};
for (const api of apis) {
  const files = api === 'web' ? ['perf.js', 'perf.data', 'perf.wasm', 'web.mjs', 'queue-trace.mjs', 'index.html', 'probes.mjs']
    : ['viewer-metrics.exe', ...readdirSync(join(native, 'shaders')).map(f => 'shaders/' + f)];
  const dir = api === 'web' ? web : native;
  const sourceFile = join(dir, 'sources.sha256');
  if (existsSync(sourceFile)) {
    const manifest = readFileSync(sourceFile, 'utf8');
    const inputs = manifest.trimEnd().split(/\r?\n/).map(line => {
      const digest = line.slice(0, 64);
      const file = line.slice(65);
      const current = hashFile(resolve(dir, file));
      return { file, digest, current };
    });
    const outdated = inputs.filter(({ digest, current }) => digest !== current);
    assert(!outdated.length, 'Rebuild after changing ' + outdated.map(e => e.file).join(', '));
    sources[api] = { build: sha(manifest), fresh: !outdated.length, inputs };
    files.push('sources.sha256');
  } else assert(!stage, 'Rebuild with stage and source digest support');
  programs[api] = Object.fromEntries(files.map(f => [f, hashFile(join(dir, f))]));
}
const packHash = hashFile(pack);
if (sources.native && sources.web) assert.deepEqual(sources.native.inputs.map(x => x.digest),
  sources.web.inputs.map(x => x.digest), 'Player source digests do not match');
const surfaceHash = surfacePath ? hashFile(surfacePath) : null;
const stageHash = stagePath ? hashFile(stagePath) : null;
const rigHash = rigPath ? hashFile(rigPath) : null;
const routeSteps = path(warm + frames, route, custom, stage);
const resolvePng = (dir, i) => join(dir, i + '.png');
const hashRoute = sha(JSON.stringify(routeSteps));
mkdirSync(destination);
writeJson(join(destination, 'inputs.json'), { mode, trace: !!options.trace, samples, warm, frames, trials, route, width, height,
  requested, looks, apis, packHash, hashRoute, programs, sources, routeSteps, normalCenter,
  proofAt, surfaceHash, surfacePath: surfacePath ? relative(destination, surfacePath) : null,
  stage, stagePath: stagePath ? relative(destination, stagePath) : null, stageHash,
  rigPath: rigPath ? relative(destination, rigPath) : null, rigHash,
  native: relative(destination, native), web: relative(destination, web), pack: relative(destination, pack) });

function nativeRun(dir, steps, look, profile) {
  const input = [[samples, steps.length, +look.studio, +look.filmic, look.temperature,
    look.contrast, look.saturation, look.bloom, look.debug, look.focal ?? 0, look.sensor ?? 24, look.ev ?? 0],
    ...steps.map(s => [s.tick, s.yaw, s.pitch, s.zoom, s.light, +!!s.capture, +s.cut, +!!s.take])];
  const files = [look.surface ? surfacePath : stagePath, rigPath].filter(Boolean);
  const result = spawnSync(join(native, 'viewer-metrics.exe'), ['--perf', pack, dir, profile, ...files], {
    input: input.map(line => line.join(' ')).join('\n') + '\n',
    windowsHide: true, timeout: 1_800_000, encoding: 'utf8', maxBuffer: 64 * 1024 * 1024,
  });
  writeFileSync(join(dir, 'native.log'), (result.stdout ?? '') + (result.stderr ?? ''));
  if (result.error) throw result.error;
  assert.equal(result.status, 0, 'Native viewer failed: ' + result.stderr);
  const lines = result.stdout.split(/\r?\n/);
  const adapter = lines.find(s => s.startsWith('Adapter '))?.slice(8);
  assert(adapter?.includes(compareGPU), 'Unexpected native adapter ' + adapter);
  return { adapter, setupMs: Number(lines.find(s => s.startsWith('Setup '))?.slice(6)),
    rows: lines.filter(line => line.startsWith('Frame ')).map(line => JSON.parse(line.slice(6))) };
}

async function browserRun(dir, steps, look, profile) {
  const playwright = require(process.env.VIEWER_PLAYWRIGHT ?? '@playwright/test');
  const files = new Map(Object.keys(programs.web).map(f => ['/' + f, join(web, f)]));
  files.set('/input.pack', pack);
  if (stagePath) files.set('/input.stage', look.surface ? surfacePath : stagePath);
  if (rigPath) files.set('/input.rig', rigPath);
  const mime = { '.html': 'text/html', '.js': 'application/javascript', '.mjs': 'application/javascript',
    '.wasm': 'application/wasm' };
  const server = createServer((req, res) => {
    const file = files.get(req.url);
    if (!file || req.method !== 'GET') return res.writeHead(404).end();
    res.writeHead(200, {
      'Content-Type': mime[extname(file)] ?? 'application/octet-stream',
      'Cache-Control': 'no-store', 'Cross-Origin-Opener-Policy': 'same-origin',
      'Cross-Origin-Embedder-Policy': 'require-corp', 'Cross-Origin-Resource-Policy': 'same-origin',
    });
    createReadStream(file).on('error', () => res.destroy()).pipe(res);
  });
  await new Promise((ok, fail) => server.once('error', fail).listen(0, '127.0.0.1', ok));
  let browser;
  const messages = [];
  try {
    browser = await playwright.chromium.launch({ headless: !options.headed, channel: 'chromium',
      args: ['--disable-background-timer-throttling', '--disable-renderer-backgrounding',
        '--disable-backgrounding-occluded-windows', '--force-high-performance-gpu'] });
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
    const errors = [];
    page.on('console', item => messages.push(item.type() + ' ' + item.text()));
    page.on('pageerror', err => errors.push(err.message));
    await page.goto('http://127.0.0.1:' + server.address().port + '/index.html');
    const data = await page.evaluate(params => window.prepare(params),
      { samples, mode: profile, look, hasStage: !!stage, hasRig: !!rigPath, trace: !!options.trace });
    const cdp = await browser.newBrowserCDPSession();
    const { gpu } = await cdp.send('SystemInfo.getInfo');
    const adapter = data.adapter;
    const active = gpu.devices[0];
    const label = active?.deviceString ?? '';
    writeJson(join(dir, 'hardware.json'), { ...data, devices: gpu.devices, browser: browser.version() });
    assert(adapter.vendor === 'nvidia' && adapter.fallback === false &&
      (label.includes(compareGPU) || adapter.description?.includes(compareGPU)),
      'Expected NVIDIA ' + compareGPU + ' on active device, got ' + JSON.stringify({ adapter, active }));
    const rows = [];
    // Make one crossing per group of draws, never use CDP time to infer GPU throughput.
    for (let i = 0; i < steps.length;) {
      const count = steps[i].capture ? 1 : Math.min(60, steps.length - i);
      const slice = steps.slice(i, i + count);
      const firstCapture = slice.findIndex(s => s.capture);
      if (firstCapture > 0) slice.length = firstCapture;
      const batch = await page.evaluate(async list => {
        const batch = [];
        for (const step of list) batch.push(await window.render(step));
        return batch;
      }, slice);
      for (const row of batch) {
        if (row.rgba) {
          const data = Buffer.from(row.rgba, 'base64');
          assert.equal(data.length, width * height * 4);
          writeFileSync(resolvePng(dir, rows.length), PNG.sync.write({ data, width, height }));
          delete row.rgba;
        }
        rows.push(row);
      }
      i += slice.length;
      assert.equal(errors.length, 0, errors.join('\n'));
    }
    return { ...data, rows, browser: browser.version(), active };
  } finally {
    writeFileSync(join(dir, 'console.log'), messages.join('\n'));
    if (browser) await browser.close();
    server.closeAllConnections();
    server.close();
  }
}

async function run(api, name, profile, steps, label, warmup) {
  const look = looks[name];
  const dir = join(destination, api + '-' + name + '-' + label);
  mkdirSync(dir);
  const output = api === 'web' ? await browserRun(dir, steps, look, profile) : nativeRun(dir, steps, look, profile);
  const { rows } = output;
  writeJson(join(dir, 'frames.json'), output);
  assert.equal(rows.length, steps.length);
  assert(Number.isFinite(output.setupMs) && output.setupMs >= 0);
  const captures = [];
  for (let i = 0; i < rows.length; i++) {
    checkFrame(rows[i], steps[i], look, samples, profile === 'timing', stage);
    if (options.trace && api === 'web' && profile === 'timing') {
      const q = rows[i].queue;
      assert(q?.submitCalls === 1 && q.writeInvalidCalls === 0 && q.writeBytes > 0 && q.writeCalls > 0,
        'Invalid queue accounting at frame ' + i + ': ' + JSON.stringify(q));
      assert(q.writeMs + q.submitMs <= rows[i].cpuMs + .05);
    }
    if (rigPath) {
      const { rigVertices, firstPackedDraw, moteLive, moteDraw } = rows[i].view;
      assert(rigVertices > 0, 'Missing actor');
      assert.equal(rows[i].view.surfaceSpan > 0, !!look.surface || stage.surfaceDraw != null, 'Rig surface mismatch');
      if (stage.fx) assert.equal(moteLive, 256, 'Missing live particles');
      if (look.studio) {
        assert(Number.isInteger(firstPackedDraw), 'Missing packed actor motion');
        if (stage.fx) assert.equal(firstPackedDraw, moteDraw + 1, 'Incorrect packing boundary');
      } else assert.equal(firstPackedDraw, null);
    }
    if (steps[i].capture) {
      const image = PNG.sync.read(readFileSync(resolvePng(dir, i)));
      assert(image.width === width && image.height === height);
      // Only preflight compares decoded pixels in memory. Long takes keep their PNGs on disk.
      captures.push({ i, rgba: mode === 'capture' ? undefined : image.data, digest: sha(image.data) });
    }
  }
  const stats = summary(rows.slice(warmup));
  const result = { api, name, label, profile, warmup, sampleCount: rows.length - warmup, setupMs: output.setupMs,
    output: captures.map(({i, digest}) => ({i, digest})), stats, failures: budgets(stats) };
  writeJson(join(dir, 'summary.json'), result);
  console.log(api, name, label, 'CPU p95', stats.cpuMs.p95, 'GPU p95', stats.gpuMs?.p95 ?? 'unmeasured',
    result.failures?.join(', ') || '');
  return { result, captures, rows };
}

const preflight = [];
const reports = [];
for (const api of apis) {
  if (mode === 'capture') {
    for (const name of requested) {
      const steps = routeSteps.map((s, i) => ({ ...s, capture: i >= warm && (!captures || captures.includes(i - warm)) }));
      reports.push((await run(api, name, 'capture', steps, 'capture', warm)).result);
    }
    continue;
  }
  // Proof on the same entry point, same pack and same view as timed runs, prior to scaling up.
  // Never reuse a warmed process between variants. Capture during proof only.
  const steps = routeSteps.slice(0, proofAt + 1).map(step => ({ ...step }));
  steps.at(-1).capture = true;
  const tick = steps.at(-1).tick;
  // Two independent sensitivity pairs. Keep time and light fixed during the first.
  // In the second, the actual rotor moves against static camera and static lighting.
  // Scenes without a moving element use a key-light sweep instead.
  const base = { ...steps.at(-1), tick: 0, cut: true, take: false };
  const timePose = stage?.speed ? { ...base, ...stage.view, yaw: stage.view.yaw - .014 } : null;
  steps.push({ ...base, yaw: base.yaw + (stage ? .012 : .05) }, { ...base, yaw: base.yaw + (stage ? .047 : .48) },
    timePose ?? { ...base, light: base.light - .35 },
    timePose ? { ...timePose, tick: 300 } : { ...base, tick: 60, light: base.light + .95 });
  let off;
  for (const name of new Set(['default', ...requested])) {
    const clean = await run(api, name, 'capture', steps, 'clean', 0);
    const probe = await run(api, name, mode === 'control' ? 'control' : 'timing', steps, 'check', 0);
    assert.deepEqual(clean.rows.map(s => s.view), probe.rows.map(s => s.view), 'Probe and clean camera differ');
    const a = clean.captures[0], b = probe.captures[0];
    const delta = pixels(a.rgba, b.rgba);
    if (name === 'default') off = probe;
    const activation = pixels(off.captures[0].rgba, b.rgba);
    const [main, cameraA, cameraB, timeA, timeB] = probe.captures;
    const witnesses = {
      frame: main.i, camera: [cameraA.i, cameraB.i], tick: [timeA.i, timeB.i],
      cameraDelta: pixels(cameraA.rgba, cameraB.rgba), tickDelta: pixels(timeA.rgba, timeB.rgba),
    };
    preflight.push({ api, name, tick, witnesses, clean: a.digest, probe: b.digest,
      off: off.captures[0].digest, delta, activation });
    if (surfacePath && name === 'viewer') off = probe;
    writeFileSync(join(destination, 'preflight.json'), JSON.stringify(preflight, null, 2));
    assert.deepEqual(clean.captures.map(c => c.digest), probe.captures.map(c => c.digest),
      'Timing changed rendered pixels. Examine clean/check PNGs');
    if (name === 'default') {
      assert(witnesses.cameraDelta.max >= 4, 'Camera did not change display');
      assert(witnesses.tickDelta.max >= 4, 'Clock or moving light did not change display');
    }
    if (looks[name].debug === 7) {
      checkMipPalette(main.rgba);
      assert(witnesses.cameraDelta.max >= 4, 'Mip view ignored the camera. Pick a visible edge');
      if (!stage) assert.equal(witnesses.tickDelta.changed, 0, 'Light changed a static mip view');
    }
    if (looks[name].debug === 6) {
      // The final pair changes only light and clock for static GLBs.
      checkNormals(main.rgba, normalCenter);
      assert(witnesses.cameraDelta.max >= 4, 'Normal view ignored the camera. Pick a visible edge');
      if (!stage) assert.equal(witnesses.tickDelta.changed, 0, 'Light changed a static normal view');
    }
    assert(name === 'default' || activation.changed >= 100, 'Insensitive view or stale effect. Choose a better route');
  }
}
if (mode === 'timing' || mode === 'control') {
  for (const api of apis) {
    for (let trial = 0; trial < trials; ++trial) {
      const order = trial % 2 ? [...requested].reverse() : requested;
      for (const name of order) {
        const { result } = await run(api, name, mode, routeSteps, 'trial-' + trial, warm);
        reports.push(result);
        writeFileSync(join(destination, 'trials.json'), JSON.stringify(reports, null, 2));
      }
    }
  }
}
for (const api of apis) {
  for (const [file, hash] of Object.entries(programs[api])) {
    assert.equal(hashFile(join(api === 'native' ? native : web, file)), hash, 'Player changed during test');
  }
}
assert.equal(hashFile(pack), packHash, 'Scene changed during test');
if (surfacePath) assert.equal(hashFile(surfacePath), surfaceHash, 'Surface stage changed during test');
if (stagePath) assert.equal(hashFile(stagePath), stageHash, 'Stage changed during test');
if (rigPath) assert.equal(hashFile(rigPath), rigHash, 'Rig changed during test');
const failures = reports.filter(r => r.failures?.length);
writeJson(join(destination, 'results.json'), { mode, preflight, reports, failures: failures.length });
if (failures.length) process.exitCode = 1;
