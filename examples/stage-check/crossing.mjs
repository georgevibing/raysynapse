// SPDX-License-Identifier: MIT
// node crossing.mjs --native <stage-check.exe> --web <player> --out <new folder>
// Each API gets a timed GPU play and separate GPU and CPU reference captures.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { PNG } from 'pngjs';

const shots = [29, 59, 60, 90, 119, 120, 179, 180, 239, 240, 280, 299];
const fields = ('tick block score width height calls feedCalls angle phase blue scene upload reserved retiring skin targets intervalMs callMs').split(' ');
const transitions = [60, 120, 180, 240];
const ticks = 300;
const save = (file, value) => writeFileSync(file, JSON.stringify(value, null, 2) + '\n');

function check(log, cpu, timed) {
  const frames = log.split(/\r?\n/).filter(line => line.startsWith('crossing ')).map((line, tick) => {
    const values = line.trim().split(/\s+/).slice(1).map(Number);
    assert(values.length === fields.length && values.every(Number.isFinite), line);
    const f = Object.fromEntries(fields.map((key, i) => [key, values[i]]));
    const reduced = tick >= 60 && tick < 180;
    assert.equal(f.tick, tick);
    assert.equal(f.block, Math.floor(tick / 60));
    assert.equal(f.score, Math.floor((tick + 20) / 60));
    assert.equal(f.blue, f.block % 2);
    assert.deepEqual([f.width, f.height], reduced ? [640, 360] : [960, 540]);
    assert(f.calls > 0 && f.feedCalls > 0, 'A camera submitted no objects at ' + tick);
    assert(cpu ? f.skin === 0 : f.skin > 0, 'Unexpected skinning mode at ' + tick);
    assert(f.scene > 0 && f.scene < (32 << 20) && f.targets > 0 && f.targets < (256 << 20));
    assert(f.reserved + f.retiring + f.skin < (96 << 20));
    return f;
  });
  assert.equal(frames.length, ticks);
  for (const tick of transitions) {
    const now = frames[tick], before = frames[tick - 1];
    assert(now.upload > 0 && now.blue !== before.blue, 'Missing block upload or costume swap at ' + tick);
    assert(Math.abs(now.angle - before.angle) > .01, 'Camera stopped during a transition');
    assert(now.phase !== before.phase, 'Frozen animation at ' + tick);
  }
  assert.equal(frames.at(-1).score, 5);
  assert.equal(new Set(frames.map(f => f.targets)).size, 1, 'Target memory changed during play');
  if (!timed) return { frames };
  // Frame N's interval spans submission N-1 to submission N. Capture runs have no timing claims.
  const intervals = frames.slice(30).map(f => f.intervalMs).sort((a, b) => a - b);
  const percentile = p => intervals[Math.ceil(p * intervals.length) - 1];
  const spikes = frames.slice(30).filter(f => f.intervalMs > 33 || f.callMs > 33).map(f => ({
    tick: f.tick, callMs: f.callMs, intervalMs: f.intervalMs, upload: f.upload, previousUpload: frames[f.tick - 1].upload,
  }));
  return {
    medianMs: percentile(.5), p95Ms: percentile(.95), p99Ms: percentile(.99), worstMs: intervals.at(-1),
    peakSceneBytes: Math.max(...frames.map(f => f.scene)),
    peakEditStorageBytes: Math.max(...frames.map(f => f.reserved + f.retiring + f.skin)),
    targetBytes: frames[0].targets, spikes, frames,
  };
}

function compare(folder) {
  const width = 960, height = 540;
  const read = (mode, tick) => {
    const image = PNG.sync.read(readFileSync(join(folder, mode, tick + '.png')));
    assert.deepEqual([image.width, image.height], [width, height]);
    return image.data;
  };
  const errors = [];
  for (const tick of shots) {
    const a = read('cpu', tick), b = read('gpu', tick);
    let differing = 0, total = 0, max = 0;
    for (let i = 0; i < a.length; i += 4) {
      let high = 0;
      for (let c = i; c < i + 3; ++c) {
        const d = Math.abs(a[c] - b[c]);
        total += d;
        high = Math.max(high, d);
      }
      if (high > 8) ++differing;
      max = Math.max(max, high);
    }
    const mean = total / (width * height * 3);
    errors.push({ tick, mean, max, differing });
    assert(mean < .25 && differing < width * height / 100, 'Inspect GPU/CPU pose and shadows at ' + tick + ': ' + JSON.stringify(errors.at(-1)));
  }
  // Inspect the monitor pixels themselves, away from the border and the status bar.
  const a = read('gpu', 29), b = read('gpu', 90);
  let changed = 0;
  for (let y = 21; y < 127; ++y)
    for (let x = 746; x < 938; ++x) {
      const i = (width * y + x) * 4;
      if (Math.abs(a[i] - b[i]) + Math.abs(a[i + 2] - b[i + 2]) > 24) ++changed;
    }
  assert(changed >= 300, 'The monitor did not show a changing scene');
  return { changed, errors };
}

function record(folder, mode, log) {
  writeFileSync(join(folder, mode + '.log'), log);
  const report = check(log, mode === 'cpu', mode === 'timed');
  save(join(folder, mode + '.json'), report);
  if (mode === 'timed') {
    const { frames, ...summary } = report;
    console.log(folder, JSON.stringify(summary));
  }
  return report;
}

function launchNative(exe, folder, mode) {
  const args = ['--crossing', ...(mode === 'timed' ? ['--route'] : ['--capture', join(folder, mode)]),
    ...(mode === 'cpu' ? ['--cpu'] : [])];
  const run = spawnSync(resolve(exe), args, { timeout: 90000, encoding: 'utf8' });
  const log = (run.stdout ?? '') + (run.stderr ?? '');
  writeFileSync(join(folder, mode + '.log'), log);
  if (run.error) throw run.error;
  assert.equal(run.status, 0, log.slice(-900));
  assert.match(log, /Crossing (?:GPU|CPU) .*4090/i);
  return record(folder, mode, log);
}

async function browserRuns(player, folder) {
  const port = await new Promise((ok, fail) => {
    const probe = createServer().listen(0, '127.0.0.1', () => {
      const { port } = probe.address();
      probe.close(() => ok(port));
    });
    probe.once('error', fail);
  });
  const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../website/serve.mjs'), String(port), resolve(player)]);
  let browser;
  try {
    const url = await new Promise((ok, fail) => {
      server.stdout.once('data', data => ok(String(data).trim()));
      server.once('error', fail);
      server.once('exit', code => fail(Error('HTTP server stopped ' + code)));
    });
    const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
    browser = await chromium.launch({ channel: 'chromium', headless: !process.env.STAGE_CHECK_HEADED,
      args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
        ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])] });
    const info = await (await browser.newBrowserCDPSession()).send('SystemInfo.getInfo');
    const active = info.gpu.devices[0].deviceString;
    assert.match(active, /NVIDIA.*4090/i);
    console.log('Chromium', browser.version(), active);
    let report;
    for (const mode of ['timed', 'gpu', 'cpu']) {
      const page = await browser.newPage({ viewport: { width: 960, height: 540 } });
      const lines = [];
      const deadline = setTimeout(() => page.close().catch(() => {}), 90000);
      page.on('console', message => lines.push(message.text()));
      try {
        await page.goto(url + '?crossing&route' + (mode === 'cpu' ? '&cpu' : ''));
        const adapter = await page.evaluate(() => window.ready);
        assert.equal(adapter.vendor, 'nvidia');
        save(join(folder, mode + '-adapter.json'), { active, version: browser.version(), adapter });
        if (mode === 'timed') await page.evaluate(() => window.route());
        else {
          mkdirSync(join(folder, mode));
          for (const tick of shots) {
            await page.evaluate(t => window.advance(t), tick);
            await page.screenshot({ path: join(folder, mode, tick + '.png') });
          }
        }
        assert.deepEqual(await page.evaluate(() => window.errors), []);
      } finally {
        clearTimeout(deadline);
        writeFileSync(join(folder, mode + '.log'), lines.join('\n'));
        await page.close();
      }
      const result = record(folder, mode, lines.join('\n'));
      if (mode === 'timed') report = result;
    }
    return report;
  } finally {
    await browser?.close();
    server.kill();
  }
}

const { values } = parseArgs({ options: {
  native: { type: 'string' }, web: { type: 'string' }, out: { type: 'string' }, strict: { type: 'boolean' },
} });
if (!values.out || !(values.native || values.web))
  throw Error('Use --native <stage-check.exe> and/or --web <web player> and --out <new directory> [--strict].');
const out = resolve(values.out);
mkdirSync(out);
const results = {};
for (const backend of ['native', 'web']) {
  if (!values[backend]) continue;
  const folder = join(out, backend);
  mkdirSync(folder);
  const timed = backend === 'web' ? await browserRuns(values.web, folder) : launchNative(values.native, folder, 'timed');
  if (backend === 'native') for (const mode of ['gpu', 'cpu']) launchNative(values.native, folder, mode);
  const result = { ...compare(folder), spikes: timed.spikes };
  results[backend] = result;
  console.log(backend, 'monitor pixels changed', result.changed, 'worst mean error', Math.max(...result.errors.map(e => e.mean)));
}
save(join(out, 'comparison.json'), results);
const count = Object.values(results).reduce((n, result) => n + result.spikes.length, 0);
console.log('Functional checks passed.', count ? count + ' frame(s) above 33 ms need review. See the timed logs.' : 'No frame over 33 ms after warmup.');
if (values.strict && count) process.exitCode = 1;
