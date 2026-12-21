// SPDX-License-Identifier: MIT
// node examples/starter/review/tiers.mjs <instrumented WebGPU player> [--pixels]
// The timing pass timestamps the queue around every submitted command list. The separate
// pixels pass checks the canvas before presentation and excludes readback from timing.
//
// node examples/starter/review/tiers.mjs <WebGPU player> --play <starter|district> [options]
// Plays a walk, a fast turn and the busiest view in a window at this display's size and prints
// frame intervals, GPU time by pass and image memory. The player needs no instrumentation.
//   --quality low,medium,high   presets to play, auto for what the page picks by itself, or
//                               switch to change the preset during play and time each change
//   --minutes 10                keep playing, then measure the warm machine
//   --browser chromium|webkit|Safari   --query "&district=wet"   --no-gpu   --json <file>
//   --crowd                     with auto, fill the view first: District's crowd or eight copies
//   --uncapped                  Chromium without the display's limit. A GPU with time to spare lowers
//                               its clock, so compare the cost of two settings this way
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { writeFileSync } from 'node:fs';
import { resolve } from 'node:path';

if (process.argv.includes('--play')) {
  const { measure } = await import('./play.mjs');
  const option = (name, other) => (process.argv.includes('--' + name) ? process.argv[process.argv.indexOf('--' + name) + 1] : other);
  const game = option('play');
  assert(['starter', 'district'].includes(game), 'Name the game: --play starter or --play district');
  const routes = game === 'starter' ? { walk: 360, turn: 360, busy: 360 } : { walk: 900, turn: 240, busy: 900 };
  const players = option('quality', 'low,medium,high').split(',').map((quality) => ({ name: `${game} ${quality}`, folder: resolve(process.argv[2]), game,
    quality, switches: quality === 'switch' ? ['medium', 'high', 'low', 'high', 'medium', 'low'] : undefined, routes, minutes: Number(option('minutes', 0)), auto: quality === 'auto' ? Math.max(20, 60 * Number(option('minutes', 0))) : 0, query: option('query', ''), crowd: process.argv.includes('--crowd') }));
  const results = await measure(players, { browser: option('browser', 'chromium'), gpu: !process.argv.includes('--no-gpu'),
    uncapped: process.argv.includes('--uncapped') });
  if (option('json')) writeFileSync(option('json'), JSON.stringify(results, null, 1) + '\n');
  process.exit(results.some((result) => result.error) ? 1 : 0);
}

function probe(pixels) {
  const request = GPUAdapter.prototype.requestDevice;
  const submit = GPUQueue.prototype.submit;
  const samples = [], marks = [], jobs = [];
  let previous, lastFrame, active = false;
  const tile = document.createElement('canvas');
  tile.width = 96;
  tile.height = 54;
  const ctx = tile.getContext('2d', { willReadFrequently: true });
  GPUAdapter.prototype.requestDevice = async function (options = {}) {
    const features = new Set(options.requiredFeatures);
    if (!pixels) features.add('timestamp-query');
    const device = await request.call(this, { ...options, requiredFeatures: [...features] });
    console.log('adapter', JSON.stringify([this.info.vendor, this.info.architecture, this.info.description]));
    device.addEventListener('uncapturederror', (event) => console.error(event.error.message));
    if (pixels) return device;
    const queue = device.queue;
    queue.submit = function (commands) {
      if (!active) return submit.call(queue, commands);
      const querySet = device.createQuerySet({ type: 'timestamp', count: 2 });
      const result = device.createBuffer({ size: 16, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC });
      const read = device.createBuffer({ size: 16, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST });
      const before = device.createCommandEncoder(), after = device.createCommandEncoder();
      before.beginComputePass({ timestampWrites: { querySet, endOfPassWriteIndex: 0 } }).end();
      after.beginComputePass({ timestampWrites: { querySet, beginningOfPassWriteIndex: 1 } }).end();
      after.resolveQuerySet(querySet, 0, 2, result, 0);
      after.copyBufferToBuffer(result, 0, read, 0, 16);
      submit.call(queue, [before.finish(), ...commands, after.finish()]);
      const index = samples.length;
      jobs.push(read.mapAsync(GPUMapMode.READ).then(() => {
        const [start, end] = new BigUint64Array(read.getMappedRange());
        marks[index] = (marks[index] ?? 0) + Number(end - start) / 1e6;
        read.unmap();
        read.destroy();
        result.destroy();
        querySet.destroy();
      }));
    };
    return device;
  };
  window.__rsProgress = () => {
    active = true;
    if (!pixels) {
      const now = performance.now();
      samples.push(lastFrame === undefined ? 0 : now - lastFrame);
      lastFrame = now;
      return;
    }
    const canvas = document.querySelector('#view');
    ctx.drawImage(canvas, 0, 0, 96, 54);
    const image = ctx.getImageData(0, 0, 96, 54).data;
    let lit = 0, changed = 0;
    for (let i = 0; i < image.length; i += 4) {
      if (Math.max(image[i], image[i + 1], image[i + 2]) > 8) ++lit;
      if (!previous || image[i] !== previous[i] || image[i + 1] !== previous[i + 1] || image[i + 2] !== previous[i + 2]) ++changed;
    }
    previous = image;
    samples.push({ lit, changed });
  };
  window.tierResult = async () => {
    await Promise.all(jobs);
    return { marks, samples };
  };
}

const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
const player = resolve(process.argv[2]);
const pixels = process.argv.includes('--pixels');
const port = await new Promise((done) => {
  const socket = createServer().listen(0, '127.0.0.1', () => {
    const { port } = socket.address();
    socket.close(() => done(port));
  });
});
const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../../website/serve.mjs'), String(port), player]);
let browser;
try {
  browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
    ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])] });
  for (const [width, height] of pixels ? [[1280, 720]] : [[1672, 941], [1920, 1080]]) {
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
    const lines = [], errors = [];
    await page.addInitScript(probe, pixels);
    page.on('pageerror', e => errors.push(e.message));
    page.on('console', m => {
      if (m.type() === 'error') errors.push(m.text());
      if (m.text().startsWith('tier ')) lines.push(m.text());
      else if (/^(adapter|retained profile)/.test(m.text())) console.log(m.text());
    });
    await page.goto('http://127.0.0.1:' + port + '/?quality=high&smoke=394');
    await page.waitForFunction(() => ['failed', 'done'].includes(window.game?.state), null, { timeout: 120000 });
    const state = await page.evaluate(() => [window.game.state, window.game.error]);
    assert.deepEqual(errors.slice(0, 5), []);
    assert.equal(state[0], 'done', state[1]);
    const { marks, samples } = await page.evaluate(() => window.tierResult());
    assert.equal(lines.length, 394);
    assert.equal(samples.length, 394);
    if (pixels) {
      for (const [i, sample] of samples.entries()) {
        assert(sample.lit > 500, 'dark frame ' + i);
        assert(sample.changed || samples[i - 1].changed, 'stale frame ' + i);
      }
      console.log('394 frames, minimum lit and changed', Math.min(...samples.map(s => s.lit)), Math.min(...samples.map(s => s.changed)));
    } else {
      for (const [i, text] of lines.entries()) {
        const fields = text.split(' ');
        assert.equal(Number(fields[1]), i);
        assert.equal(Number(fields[4]), width);
        assert.equal(Number(fields[5]), height);
        if (i > 0) assert(Number.isFinite(marks[i]) && marks[i] >= 0);
        fields[7] = marks[i] ?? 0;
        console.log(fields.join(' '), samples[i].toFixed(3));
      }
    }
    await page.close();
  }
} finally {
  if (browser) await browser.close();
  server.kill();
}
