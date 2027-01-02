// SPDX-License-Identifier: MIT
// Play fixed routes in a browser window at the size a player gets, one frame per refresh, and
// measure them. tiers.mjs --play calls this. The routes step the game at 60 Hz, so two builds and
// two presets draw the same frames. Works in any browser that can open an address.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createReadStream, readFileSync, statSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve, sep } from 'node:path';
import { gzipSync } from 'node:zlib';

// Runs in the page before host.js.
function probe(plan) {
  const bit = (name) => 1 << ['w', 'a', 's', 'd', 'up', 'left', 'down', 'right', 'q', 'e', 'space', 'enter', 'shift',
    'backtick', '1', '2', '3', '4', '5', '6', 'c'].indexOf(name);
  const nothing = { held: 0, edges: 0, look: 0 };
  // A full turn in two seconds each way, from the free camera.
  const turn = (i, count) => ({ held: 0, edges: i === 0 || i === count - 1 ? bit('backtick') : 0, look: i % 240 < 120 ? .0524 : -.0524 });
  const routes = {
    starter: {
      walk: (i) => ({ ...nothing, held: bit('wdsa'[(i / 60 | 0) % 4]) }),
      turn,
      // Eight copies around the player, all with the wobble or dissolve look.
      busy: (i, count) => ({ ...nothing, held: bit('wdsa'[(i / 30 | 0) % 4]),
        edges: (i < 80 && i % 10 === 0 ? bit('space') : 0) | (i === 1 ? bit('3') : 0) | (i === count - 1 ? bit('1') : 0) }),
    },
    district: {
      // Once around a block. The game's own script takes the same streets.
      walk: (i) => ({ ...nothing, held: bit('w') | (i % 225 >= 180 ? bit('a') : 0) }),
      turn,
      busy: (i, count) => ({ ...nothing, held: bit('w') | (i % 225 >= 180 ? bit('a') : 0),
        edges: i === 0 || i === count - 1 ? bit('1') : 0 }), // 120 more robots.
    },
  }[plan.game];
  let stamp = 0, gpuFrame = null;
  const raf = window.requestAnimationFrame.bind(window);
  // The page asks for the next refresh as soon as it has submitted a frame.
  window.requestAnimationFrame = (call) => {
    if (gpuFrame) window.__gpuEnd(gpuFrame), gpuFrame = null;
    return raf((now) => { stamp = now; call(now); window.__afterFrame?.(now); });
  };

  // GPU time of every pass, from its first vertex to its last pixel. Passes can overlap, so a
  // frame counts the time at least one of them ran.
  const pool = [], reads = new Set(), capacity = 512;
  const describe = (kind) => function (original) {
    return function (desc = {}) {
      if (!gpuFrame || gpuFrame.labels.length * 2 + 2 > capacity || desc.timestampWrites) return original.call(this, desc);
      const at = gpuFrame.labels.push(desc.label || kind) * 2 - 2;
      return original.call(this, { ...desc, timestampWrites: { querySet: gpuFrame.slot.set, beginningOfPassWriteIndex: at, endOfPassWriteIndex: at + 1 } });
    };
  };
  if (plan.gpu && window.GPUAdapter) {
    const request = GPUAdapter.prototype.requestDevice;
    GPUAdapter.prototype.requestDevice = async function (options = {}) {
      const timed = this.features.has('timestamp-query');
      const device = await request.call(this, timed ? { ...options, requiredFeatures: [...options.requiredFeatures ?? [], 'timestamp-query'] } : options);
      if (!timed) return device;
      for (let i = 0; i < 12; ++i)
        pool.push({ set: device.createQuerySet({ type: 'timestamp', count: capacity }),
          resolve: device.createBuffer({ size: capacity * 8, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC }),
          read: device.createBuffer({ size: capacity * 8, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }) });
      for (const [name, kind] of [['beginRenderPass', 'Render'], ['beginComputePass', 'Compute']])
        GPUCommandEncoder.prototype[name] = describe(kind)(GPUCommandEncoder.prototype[name]);
      window.__gpuEnd = (frame) => {
        const { slot, labels } = frame;
        if (!labels.length) return void pool.push(slot);
        const encoder = device.createCommandEncoder();
        encoder.resolveQuerySet(slot.set, 0, labels.length * 2, slot.resolve, 0);
        encoder.copyBufferToBuffer(slot.resolve, 0, slot.read, 0, labels.length * 16);
        device.queue.submit([encoder.finish()]);
        const job = slot.read.mapAsync(GPUMapMode.READ).then(() => {
          const times = new BigUint64Array(slot.read.getMappedRange());
          const passes = labels.map((label, i) => [label, Number(times[i * 2]) / 1e6, Number(times[i * 2 + 1]) / 1e6]);
          slot.read.unmap();
          pool.push(slot);
          let end = -Infinity;
          frame.sample.gpu = 0;
          for (const [label, from, to] of passes.sort((a, b) => a[2] - b[2])) {
            const own = Math.max(0, to - Math.max(from, end));
            end = Math.max(end, to);
            frame.sample.gpu += own;
            frame.sample.passes[label] = (frame.sample.passes[label] ?? 0) + own;
          }
        });
        reads.add(job);
        job.finally(() => reads.delete(job));
      };
      return device;
    };
  }

  const middle = (values, part = .5) => (values.length ? [...values].sort((a, b) => a - b)[Math.min(values.length - 1, Math.floor(values.length * part))] : null);
  const round = (value) => (value === null ? null : Math.round(value * 1000) / 1000);
  function summarize(samples, refresh) {
    const intervals = samples.map((s) => s.interval), gpu = samples.filter((s) => s.gpu !== undefined);
    const passes = {};
    for (const label of new Set(gpu.flatMap((s) => Object.keys(s.passes))))
      passes[label] = round(middle(gpu.map((s) => s.passes[label] ?? 0)));
    return { frames: samples.length, median: round(middle(intervals)), p95: round(middle(intervals, .95)), longest: round(Math.max(...intervals)),
      late: round(intervals.filter((ms) => ms > 1.5 * refresh).length / intervals.length),
      cpu: round(middle(samples.map((s) => s.cpu))), gpu: round(middle(gpu.map((s) => s.gpu))), gpu95: round(middle(gpu.map((s) => s.gpu), .95)), passes };
  }
  const send = (body) => fetch('/result', { method: 'POST', body: JSON.stringify(body) });
  async function route(name, count, refresh) {
    const samples = [];
    let before = stamp;
    for (let i = 0; i < count; ++i) {
      const { held, edges, look } = routes[name](i, count);
      const sample = { passes: {} };
      if (pool.length && plan.gpu) gpuFrame = { slot: pool.pop(), labels: [], sample };
      sample.cpu = await window.game.step(1 / 60, held, edges, look, 0, false);
      if (sample.cpu === -1) throw Error(window.game.error);
      sample.interval = stamp - before;
      before = stamp;
      if (i > 5) samples.push(sample); // The first frames follow whatever came before the route.
    }
    await Promise.all(reads);
    return summarize(samples, refresh);
  }
  async function play() {
    const game = window.game;
    const until = async (test) => { while (!test()) { if (game.state === 'failed') throw Error(game.error); await new Promise((go) => setTimeout(go, 4)); } };
    const result = { name: plan.name, agent: navigator.userAgent, window: [innerWidth, innerHeight], screen: [screen.width, screen.height], ratio: devicePixelRatio };
    await until(() => game.state === 'script' || game.state === 'playing');
    if (plan.switches) {
      // Ordinary play with the quality box. Once for time, then once reading every frame's picture.
      await until(() => game.frames > 30);
      const box = document.getElementById('tier'), view = document.getElementById('view');
      const tile = new OffscreenCanvas(96, 54).getContext('2d', { willReadFrequently: true });
      const eye = async () => (await game.snapshot())?.camera?.eye ?? null; // District has no camera in its state.
      let ahead = false;
      result.switches = [];
      for (const looking of [false, true])
        for (const tier of plan.switches) {
          const from = game.resolution.tier, frames = [], before = looking ? null : await eye();
          // Forward and back, so the walk never ends at a wall.
          window.dispatchEvent(new KeyboardEvent('keyup', { code: ahead ? 'KeyW' : 'KeyS' }));
          window.dispatchEvent(new KeyboardEvent('keydown', { code: (ahead = !ahead) ? 'KeyW' : 'KeyS' }));
          let last = 0;
          window.__afterFrame = (now) => {
            const frame = { ms: last ? now - last : 0 };
            last = now;
            if (looking) {
              tile.drawImage(view, 0, 0, 96, 54);
              const { data } = tile.getImageData(0, 0, 96, 54);
              let lit = 0;
              for (let i = 0; i < data.length; i += 4) lit += Math.max(data[i], data[i + 1], data[i + 2]) > 8;
              frame.lit = lit / (96 * 54);
            }
            frames.push(frame);
          };
          await until(() => frames.length > 20);
          box.value = tier;
          box.dispatchEvent(new Event('change'));
          const at = frames.length;
          await until(() => frames.length > at + 60);
          window.__afterFrame = null;
          const after = looking ? null : await eye();
          if (looking) result.switches.find((one) => one.to === tier && one.from === from && one.lit === undefined).lit = round(Math.min(...frames.slice(1).map((f) => f.lit)));
          else result.switches.push({ from, to: tier, in: game.resolution.tier, longest: round(Math.max(...frames.slice(at, at + 5).map((f) => f.ms))),
            before: round(Math.max(...frames.slice(1, at).map((f) => f.ms))), after: round(Math.max(...frames.slice(at + 5).map((f) => f.ms))),
            moved: before && after ? round(Math.hypot(after[0] - before[0], after[2] - before[2])) : null });
        }
      result.adapter = game.adapter;
      return result;
    }
    if (plan.auto) {
      // Ordinary play. The page measures a quality step behind the cover and changes it from measured frames.
      await until(() => game.frames > 3 && document.getElementById('cover').hidden);
      result.firstFrame = round(performance.now());
      result.started = structuredClone(game.resolution);
      const target = performance.now() + plan.auto * 1000, held = ['KeyW', 'KeyD', 'KeyS', 'KeyA'];
      result.steps = [];
      if (plan.crowd) { // The busiest view: District's crowd, or eight copies of the player in the yard.
        const code = plan.game === 'district' ? 'Digit1' : 'Space';
        for (let i = 0; i < (code === 'Space' ? 8 : 1); ++i) {
          window.dispatchEvent(new KeyboardEvent('keydown', { code }));
          await new Promise((go) => setTimeout(go, 120));
          window.dispatchEvent(new KeyboardEvent('keyup', { code }));
          await new Promise((go) => setTimeout(go, 120));
        }
      }
      for (let k = 0; performance.now() < target; ++k) {
        if (game.resolution.step !== (result.steps.at(-1) ?? result.started).step)
          result.steps.push({ tier: game.resolution.tier, step: game.resolution.step, scene: game.resolution.scene, seconds: round(performance.now() / 1000), reason: game.resolution.reason });
        const code = plan.game === 'district' ? (k % 4 === 3 ? 'KeyA' : 'KeyW') : held[k % 4];
        window.dispatchEvent(new KeyboardEvent('keydown', { code }));
        await new Promise((go) => setTimeout(go, 750));
        window.dispatchEvent(new KeyboardEvent('keyup', { code }));
        await until(() => true);
      }
      Object.assign(result, { resolution: structuredClone(game.resolution), hint: document.getElementById('hint').textContent, frameMs: game.frameMs, adapter: game.adapter,
        rendering: (await game.snapshot()).rendering });
      return result;
    }
    // The refresh interval of the display, before anything heavy is drawn.
    const ticks = [];
    for (let i = 0; i < 40; ++i) await new Promise((go) => requestAnimationFrame(() => go(ticks.push(stamp))));
    result.refresh = round(middle(ticks.slice(1).map((t, i) => t - ticks[i])));
    await game.step(1 / 60, 0, 0, 0, 0, true);
    result.firstFrame = round(performance.now());
    for (let i = 0; i < 60; ++i) await game.step(1 / 60, 0, 0, 0, 0, false);
    const lap = async () => {
      const all = {};
      for (const [name, count] of Object.entries(plan.routes)) all[name] = await route(name, count, result.refresh);
      return all;
    };
    result.cold = await lap();
    if (plan.minutes) {
      const end = performance.now() + plan.minutes * 60000;
      result.minutes = plan.minutes;
      while (performance.now() < end) {
        result.warm = await lap();
        send({ name: plan.name, progress: round((performance.now() - end) / 60000 + plan.minutes), walk: result.warm.walk });
      }
      result.warm = await lap();
    }
    await game.step(1 / 60, 0, 0, 0, 0, true);
    const state = await game.snapshot();
    return { ...result, canvas: state.renderSize, quality: state.quality, rendering: state.rendering, stats: state.stats, adapter: game.adapter };
  }
  window.addEventListener('load', () => setTimeout(async () => {
    let result;
    try { result = await play(); } catch (error) { result = { name: plan.name, error: String(error?.message ?? error) }; }
    await send({ ...result, done: true });
    const { next } = await (await fetch('/next')).json();
    if (next) location.replace(next);
    else document.body.textContent = 'Measured. You can close this page.';
  }));
}

const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.wasm': 'application/wasm' };
const FILES = ['index.html', 'host.js', 'support.js', 'game.js', 'game.wasm', 'game.data'];

// players: [{ name, folder, game, quality, routes, minutes, auto, query }]. Returns one result each.
export async function measure(players, { browser = 'chromium', gpu = true, uncapped = false, log = console.log } = {}) {
  const results = [];
  let index = 0, finish, fail;
  const finished = new Promise((done, broken) => { finish = done; fail = broken; });
  const address = (i) => (players[i] ? `/${i}/?${players[i].switches ? 'quality=low' : players[i].auto ? 'quality=auto' : 'script=1&quality=' + players[i].quality}${players[i].query ?? ''}` : null);
  const server = createServer(async (request, reply) => {
    const { pathname } = new URL(request.url, 'http://127.0.0.1');
    if (pathname === '/result') {
      let body = '';
      for await (const part of request) body += part;
      reply.end();
      const { done, ...result } = JSON.parse(body);
      if (!done) return log(`  ${result.name}: ${result.progress.toFixed(1)} min, walk ${result.walk.median} ms, gpu ${result.walk.gpu ?? '-'} ms`);
      const files = FILES.map((file) => readFileSync(join(players[index].folder, file)));
      result.download = { bytes: files.reduce((n, f) => n + f.length, 0), packed: files.reduce((n, f) => n + gzipSync(f, { level: 9 }).length, 0) };
      results.push(result);
      log(line(result));
      if (++index === players.length) setTimeout(finish, 300);
      return;
    }
    if (pathname === '/next') return void reply.end(JSON.stringify({ next: address(index) }));
    const [, at, name] = pathname.split('/');
    const folder = players[at] && resolve(players[at].folder), file = folder && resolve(folder, name || 'index.html');
    if (!file?.startsWith(folder + sep) || !statSync(file, { throwIfNoEntry: false })?.isFile()) return void reply.writeHead(404).end();
    reply.writeHead(200, { 'Content-Type': TYPES[extname(file)] ?? 'application/octet-stream', 'Cache-Control': 'no-store' });
    if (extname(file) !== '.html') return void createReadStream(file).pipe(reply);
    const { folder: _, ...plan } = players[at];
    reply.end(readFileSync(file, 'utf8').replace('<head>', `<head><script>(${probe})(${JSON.stringify({ ...plan, gpu })})</script>`));
  });
  await new Promise((go) => server.listen(0, '127.0.0.1', go));
  const start = `http://127.0.0.1:${server.address().port}${address(0)}`;
  let window;
  try {
    if (browser === 'chromium' || browser === 'chrome' || browser === 'webkit') {
      const { createRequire } = await import('node:module');
      const playwright = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
      window = browser === 'webkit' ? await playwright.webkit.launch({ headless: false }) :
        await playwright.chromium.launch({ channel: browser, headless: false, args: ['--window-position=0,0', '--window-size=4000,3000',
          '--disable-dawn-features=timestamp_quantization', ...(uncapped ? ['--disable-gpu-vsync', '--disable-frame-rate-limit'] : [])] });
      const page = await (await window.newContext({ viewport: null })).newPage();
      page.on('pageerror', (error) => fail(error));
      page.on('close', () => fail(Error('The window was closed')));
      await page.goto(start);
    } else {
      // Safari has no driver without a change to its settings. It opens the address like a link.
      assert.equal(process.platform, 'darwin', 'Only a Mac opens other browsers by name');
      assert.equal(spawnSync('open', ['-a', browser, start]).status, 0, 'Cannot open ' + browser);
    }
    await finished;
  } finally {
    server.closeAllConnections();
    server.close();
    await window?.close().catch(() => {});
  }
  return results;
}

export function line(r) {
  if (r.error) return `${r.name}: FAILED ${r.error}`;
  if (r.switches) return `${r.name}:\n` + r.switches.map((s, i) =>
    `    ${s.from} to ${s.to}, ${r.switches.findIndex((o) => o.to === s.to) === i ? 'first' : 'later'} visit: longest frame ${s.longest} ms (${s.before} before, ${s.after} after), least lit share ${s.lit}, moved ${s.moved} m`).join('\n');
  if (r.resolution) return `${r.name}: Auto started at ${r.started.tier} and holds ${r.resolution.tier} at ${r.resolution.width} x ${r.resolution.height}, scene at ${r.resolution.scene}%, ${r.frameMs} ms. ` +
    r.steps.map((step) => `${step.tier}, scene at ${step.scene}%, after ${step.seconds} s: ${step.reason}`).join(' ');
  const mib = (r.rendering.imageBytes / 2 ** 20).toFixed(1);
  const row = (kind, all) => Object.entries(all).map(([name, s]) =>
    `    ${kind} ${name.padEnd(5)} ${String(s.median).padStart(7)} ms, p95 ${s.p95}, longest ${s.longest}, late ${(s.late * 100).toFixed(1)}%, cpu ${s.cpu}, gpu ${s.gpu ?? '-'} p95 ${s.gpu95 ?? '-'}`);
  return [`${r.name}: ${r.quality} ${r.canvas.width} x ${r.canvas.height}, scene ${r.rendering.internalSize.width} x ${r.rendering.internalSize.height}, ${r.rendering.temporal}, ` +
    `reflections ${r.rendering.reflectionTechnique}, images ${mib} MiB, first frame ${r.firstFrame} ms, refresh ${r.refresh} ms, download ${(r.download.packed / 1e6).toFixed(2)} MB packed`,
    ...row('cold', r.cold), ...(r.warm ? row('warm', r.warm) : [])].join('\n');
}
