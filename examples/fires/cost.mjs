// SPDX-License-Identifier: MIT
// GPU time of the scripted views of Fires. The views take turns in two rounds, so that other load on the GPU affects
// all of them alike.
//   node cost.mjs <player folder> <view> [view ...]          Windows, D3D12. Build with -DFIRES_COST=ON
//   node cost.mjs --web <player folder> <view> [view ...]    Chromium, WebGPU. The time from the first pass of a frame
//                                                            to the end of the last. Needs Playwright (PLAYWRIGHT_PATH)
// A view is any words of main.cpp, such as yard,off. SIZE=1920x1080 and QUALITY=high unless the environment says more.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';

const web = process.argv[2] === '--web';
const [folder, ...views] = process.argv.slice(web ? 3 : 2);
assert(folder && views.length, 'Usage: node cost.mjs [--web] <player folder> <view> [view ...]');
const player = resolve(folder), size = process.env.SIZE || '1920x1080', quality = process.env.QUALITY || 'high';
const [width, height] = size.split('x').map(Number), first = 60, count = 301;

// Runs in the page before the game. Two timestamps around each pass, resolved after the frame.
function observe() {
  const seen = window.costs = { frames: [], done: Promise.resolve() };
  const request = GPUAdapter.prototype.requestDevice;
  GPUAdapter.prototype.requestDevice = async function (descriptor = {}) {
    const device = await request.call(this, { ...descriptor, requiredFeatures: [...(descriptor.requiredFeatures ?? []), 'timestamp-query'] });
    const most = 256, pool = [];
    let now = null;
    const take = () => pool.pop() ?? {
      set: device.createQuerySet({ type: 'timestamp', count: most }),
      from: device.createBuffer({ size: most * 8, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC }),
      to: device.createBuffer({ size: most * 8, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }),
    };
    for (const name of ['beginRenderPass', 'beginComputePass']) {
      const begin = GPUCommandEncoder.prototype[name];
      GPUCommandEncoder.prototype[name] = function (desc) {
        now ??= { ...take(), used: 0 };
        if (now.used + 2 > most) return begin.call(this, desc);
        const timestampWrites = { querySet: now.set, beginningOfPassWriteIndex: now.used, endOfPassWriteIndex: now.used + 1 };
        now.used += 2;
        return begin.call(this, { ...desc, timestampWrites });
      };
    }
    const submit = GPUQueue.prototype.submit;
    GPUQueue.prototype.submit = function (buffers) {
      submit.call(this, buffers);
      if (!now) return;
      const frame = now, place = seen.frames.push(null) - 1;
      now = null;
      const encoder = device.createCommandEncoder();
      encoder.resolveQuerySet(frame.set, 0, frame.used, frame.from, 0);
      encoder.copyBufferToBuffer(frame.from, 0, frame.to, 0, frame.used * 8);
      submit.call(this, [encoder.finish()]);
      const read = frame.to.mapAsync(GPUMapMode.READ).then(() => {
        const t = new BigUint64Array(frame.to.getMappedRange()).slice(0, frame.used);
        frame.to.unmap();
        pool.push(frame);
        let low = t[0], high = t[0];
        for (const v of t) low = v < low ? v : low, high = v > high ? v : high;
        seen.frames[place] = Number(high - low) / 1e6;
      });
      seen.done = Promise.all([seen.done, read]);
    };
    return device;
  };
}

let browser, server, port;
if (web) {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => {
      const { port } = probe.address();
      probe.close(() => done(port));
    });
  });
  server = spawn(process.execPath, [resolve(import.meta.dirname, '../../tools/serve.mjs'), String(port), player]);
  browser = await chromium.launch({
    channel: 'chromium',
    headless: true,
    args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu', '--enable-webgpu-developer-features',
      ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])],
  });
}
async function frames(view) {
  if (!web) {
    const run = spawnSync(join(player, 'fires.exe'), ['--smoke', String(count), '--quality', quality, '--size', size],
      { env: { ...process.env, FIRES: `${view},bare` }, encoding: 'utf8' });
    assert.equal(run.status, 0, `fires.exe ${view} failed\n${run.stdout}${run.stderr}`);
    const line = run.stdout.split(/\r?\n/).findLast((line) => line.startsWith('cost '));
    assert(line, 'No times. Build with -DFIRES_COST=ON');
    return line.slice(5);
  }
  const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
  await page.addInitScript(observe);
  for (let tries = 0; ; ++tries) {
    try {
      await page.goto(`http://127.0.0.1:${port}/?smoke=${count}&quality=${quality}&fires=${view},bare`);
      break;
    } catch (error) {
      if (tries === 20) throw error;
      await new Promise((done) => setTimeout(done, 100));
    }
  }
  await page.waitForFunction(() => ['done', 'failed'].includes(window.game?.state), null, { timeout: 120000 });
  const state = await page.evaluate(() => window.game);
  assert.equal(state.state, 'done', `The page stopped. ${state.error}`);
  const all = await page.evaluate(async () => (await window.costs.done, window.costs.frames));
  await page.close();
  const times = all.slice(-(count - first)).filter(Number.isFinite).sort((a, b) => a - b);
  const at = (share) => times[Math.floor(share * (times.length - 1))].toFixed(2);
  return `median ${at(.5)} ms, 95% ${at(.95)} ms of ${times.length} frames`;
}
try {
  for (const round of [1, 2])
    for (const view of views) console.log(`${round} ${view.padEnd(20)} ${await frames(view)}`);
} finally {
  await browser?.close();
  server?.kill();
}
