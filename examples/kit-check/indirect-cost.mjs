// SPDX-License-Identifier: MIT
// Both backends replay Cost::draw, including camera, pose, High and the timing probes.
import assert from 'node:assert/strict';
import { appendFileSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const modes = ['off', 'shared', 'automatic', 'low'];
const base = (mode, moving) => (moving ? 'moving-' : 'still-') + mode;

// Bracket the command list with GPU timestamps. Prepare the markers before the
// CPU interval. Resolve and map all queries in one batch after playback.
async function time({ id, moving, samples, probe }) {
  const d = window.device, queue = d.queue, count = 360;
  const cpu = [], gpu = [];
  let active, firstMs;
  const original = queue.submit.bind(queue);
  const buffer = d.createBuffer.bind(d);
  const querySet = d.createQuerySet({ type: 'timestamp', count: 2 * count });
  const ends = Array.from({ length: 2 * count }, (_, i) => {
    const encoder = d.createCommandEncoder();
    const key = i % 2 ? 'beginningOfPassWriteIndex' : 'endOfPassWriteIndex';
    encoder.beginComputePass({ timestampWrites: { querySet, [key]: i } }).end();
    return encoder.finish();
  });
  let index = 0, bytes = 0, working = 0;
  // Cumulative buffer payload is an upper bound on the peak of those buffers.
  // It excludes textures, which have the same dimensions in the paired runs.
  d.createBuffer = desc => {
    bytes += Number(desc.size);
    return buffer(desc);
  };
  try {
    for (let i = 0; i < (probe ? 61 : 420); i++) {
      if (!probe && i === 60) {
        queue.submit = lists => {
          const a = ends[index++], b = ends[index++];
          original([a, ...lists, b]);
        };
      }
      const start = performance.now();
      const state = window.roomTime(id, samples, moving, i);
      const submitted = performance.now() - start;
      const selection = window.technique(state);
      working = Math.max(working, window.roomBytes());
      if (!selection || (active && active !== selection)) throw Error('Technique changed on frame ' + i);
      active = selection;
      if (!i) {
        await queue.onSubmittedWorkDone();
        firstMs = performance.now() - start;
      }
      if (!probe && i >= 60) cpu.push(submitted);
      // Keep at most six in flight. Backpressure is outside the submission interval.
      if ((i + 1) % 6 === 0) await queue.onSubmittedWorkDone();
    }
  } finally {
    queue.submit = original;
    d.createBuffer = buffer;
  }
  if (!probe) {
    if (index !== 2 * count) throw Error('Expected one submission per timing frame');
    const size = count * 16;
    const dest = buffer({ size, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC });
    const read = buffer({ size, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST });
    const encoder = d.createCommandEncoder();
    encoder.resolveQuerySet(querySet, 0, 2 * count, dest, 0);
    encoder.copyBufferToBuffer(dest, 0, read, 0, size);
    queue.submit([encoder.finish()]);
    await read.mapAsync(GPUMapMode.READ);
    const ticks = new BigUint64Array(read.getMappedRange());
    for (let i = 0; i < count; ++i) gpu.push(Number(ticks[2 * i + 1] - ticks[2 * i]) / 1e6);
    read.unmap();
    read.destroy();
    dest.destroy();
  }
  querySet.destroy();
  await queue.onSubmittedWorkDone();
  if (window.errors.length) throw Error(window.errors.join('\n'));
  return probe ? { active, firstMs, working } : { active, samples, moving, bytes, working, cpu, gpu };
}

function checkProbe(out, moving, mode) {
  function frame(which) {
    const image = PNG.sync.read(readFileSync(join(out, base(which, moving) + '.png')));
    assert.deepEqual([image.width, image.height], [1920, 1080]);
    return image.data;
  }
  const dark = frame('off'), lit = frame(mode);
  // Ceiling patches on either side of the panel at tick 60, same as the first timed pose.
  let gain = 0;
  for (let y = 110; y < 150; ++y)
    for (let x = 660; x < 1260; ++x) {
      const i = 4 * (1920 * y + x);
      gain += lit[i] - dark[i];
    }
  assert(gain / 24000 > 2, base(mode, moving) + ': timed view has no ceiling response');
}

export async function captureCost(serve, player, out) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: 1920, height: 1080 }, deviceScaleFactor: 1 });
    await open(page, '?indirect-cost');
    const info = await page.evaluate(() => window.ready);
    const session = await browser.newBrowserCDPSession();
    const { gpu } = await session.send('SystemInfo.getInfo');
    await session.detach();
    const cards = gpu.devices.filter(d => d.vendorId === 0x10de);
    assert.equal(info.vendor, 'nvidia');
    assert.equal(info.isFallbackAdapter, false);
    // Chromium can enumerate the same physical adapter twice. Verify the
    // selected device and require a unique model, preserving the raw inventory.
    console.log('WebGPU timing adapter', JSON.stringify({ info, devices: gpu.devices }));
    assert.equal(info.architecture, 'lovelace');
    assert.equal(gpu.featureStatus.webgpu, 'enabled');
    const identities = new Set(cards.map(d => JSON.stringify([d.deviceId, d.deviceString, d.driverVersion])));
    assert.equal(identities.size, 1, 'Expected an unambiguous NVIDIA model and driver');
    assert.match(cards[0].deviceString, /4090/);
    const log = row => appendFileSync(join(out, 'room.jsonl'), JSON.stringify(row) + '\n');
    for (const moving of [0, 1]) for (const [id, mode] of modes.entries()) {
      const result = await page.evaluate(time, { id, moving, samples: 8, probe: true });
      const probe = base(mode, moving);
      log({ probe, ...result, adapter: cards[0].deviceString, info, devices: gpu.devices, browser: browser.version() });
      await page.evaluate(() => new Promise(requestAnimationFrame));
      writeFileSync(join(out, probe + '.png'), await page.locator('#view').screenshot());
      if (id) checkProbe(out, moving, mode);
    }
    const run = async (id, moving, samples, repeat) => {
      const result = await page.evaluate(time, { id, moving, samples, probe: false });
      log({ ...result, mode: modes[id], repeat });
    };
    for (let repeat = 0; repeat < 3; repeat++) {
      for (const moving of [0, 1])
        for (let i = 0; i < modes.length; ++i) await run(repeat % 2 ? modes.length - i - 1 : i, moving, 8, repeat);
      for (const samples of [4, 16]) await run(1, 1, samples, repeat);
    }
    assert.deepEqual(await page.evaluate(() => window.errors), []);
  } finally { await close(); }
}

function stats(xs) {
  assert.equal(xs.length, 360);
  assert(xs.every(x => Number.isFinite(x) && x >= 0));
  const values = xs.toSorted((a, b) => a - b);
  return [(values[179] + values[180]) / 2, values[341], values[356], values[359]];
}

export function checkCost(out) {
  const rows = readFileSync(join(out, 'room.jsonl'), 'utf8').trim().split(/\r?\n/).map(line => JSON.parse(line));
  const failures = [];
  assert.equal(rows.length, 8 + 30);
  for (const row of rows.filter(r => r.probe)) {
    const [route, mode] = row.probe.split('-');
    console.log(JSON.stringify(row));
    if (mode !== 'off') checkProbe(out, route === 'moving', mode);
    if (row.firstMs > 1000) failures.push('first ' + row.probe);
  }
  const results = [];
  for (const row of rows.filter(r => !r.probe)) {
    const { mode, samples, moving, repeat, active, bytes } = row;
    const key = [base(mode, moving), samples, repeat].join('-');
    const probe = rows.find(p => p.probe === base(mode, moving));
    assert.equal(probe.active, active);
    if (mode === 'off') assert.equal(active, 'off');
    else if (mode !== 'automatic') assert.equal(active, 'surface');
    else assert(['surface', 'rayTraced'].includes(active));
    const off = rows.find(p => p.mode === 'off' && p.moving === moving && p.repeat === repeat);
    const gpu = stats(row.gpu), cpu = stats(row.cpu);
    const dg = gpu.map((v, i) => v - stats(off.gpu)[i]), dc = cpu[0] - stats(off.cpu)[0];
    const enhanced = active === 'rayTraced';
    const median = mode === 'low' ? .3 : enhanced ? (moving ? 3 : 2) : (moving ? 1 : .6);
    const spread = gpu[3] - gpu[0], addedBytes = row.working, allocationDelta = bytes - off.bytes;
    const pass = dg[0] <= median && dg[1] <= (enhanced ? moving ? 4 : 3 : moving ? 1.5 : 1)
      && spread <= (enhanced ? 3 : 2) && gpu[3] <= 16.67 && dc <= (enhanced ? .25 : .15)
      // Keep both gates. A small explicit working set can still activate substantial
      // process-local driver allocations when DXR first runs.
      && Math.max(addedBytes, allocationDelta) <= (enhanced ? 96e6 : 32e6);
    if (mode !== 'off' && !pass && samples === 8) failures.push(key);
    const result = { key, active, gpu, cpu, addedGpu: dg, addedCPU: dc, addedBytes, allocationDelta, spread, pass };
    results.push(result);
    console.log(JSON.stringify(result, (_, v) => typeof v === 'number' ? +v.toFixed(5) : v));
  }
  writeFileSync(join(out, 'timing.json'), JSON.stringify(results, null, 2) + '\n');
  if (failures.length) throw Error('Room cost misses: ' + failures.join(', '));
}
