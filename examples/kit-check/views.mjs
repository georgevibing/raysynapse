// SPDX-License-Identifier: MIT
// A window drawn beside the render targets that its HUD shows (views.hpp, docs/display.md).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const W = 960, H = 540;

export function check(dir) {
  const log = JSON.parse(readFileSync(join(dir, 'views.json'), 'utf8'));
  const [left, top, wide, high] = log.box;
  const image = (name) => {
    const png = PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
    assert.deepEqual([png.width, png.height], [W, H], name);
    return png.data;
  };
  const inBox = (x, y) => x >= left && x < left + wide && y >= top && y < top + high;
  // The worst channel difference and how many pixels differ, over the pixels that `where` takes.
  const compare = (a, b, where = () => true) => {
    let worst = 0, count = 0;
    for (let y = 0; y < H; ++y)
      for (let x = 0; x < W; ++x) {
        if (!where(x, y)) continue;
        const i = (y * W + x) * 4;
        const d = Math.max(Math.abs(a[i] - b[i]), Math.abs(a[i + 1] - b[i + 1]), Math.abs(a[i + 2] - b[i + 2]));
        worst = Math.max(worst, d), count += d > 0;
      }
    return { worst, count };
  };
  const outside = (x, y) => !inBox(x, y);
  const lines = [], failures = [];
  const same = (label, a, b, where, most = 0, few = W * H) => {
    const { worst, count } = compare(image(a), image(b), where);
    lines.push(`${label}: largest difference ${worst} in ${count} pixels`);
    if (worst > most || count > few) failures.push(lines.at(-1));
  };
  const moved = (label, a, b) => {
    const { count } = compare(image(a), image(b), inBox);
    lines.push(`${label}: ${count} pixels changed`);
    if (count < 2000) failures.push(lines.at(-1));
  };

  const setups = [...new Set(log.shots.filter((name) => name.includes('-alone-')).map((name) => name.split('-')[0]))];
  assert.equal(setups.length, 7);
  // The probe field differs by one code in up to 500 pixels between two runs of the same window.
  const probes = ['bounce', 'starter'];
  for (const setup of setups) {
    // The window's own picture does not know that a target exists, is drawn, is held or goes away.
    for (const frame of [9, 10, 19, 24, 26, 33, 39])
      same(`${setup} frame ${frame}, the window with and without a target`, `${setup}-alone-${frame}`, `${setup}-beside-${frame}`,
        frame < 10 || frame > 33 ? undefined : outside, ...(probes.includes(setup) ? [1, 1000] : []));
    same(`${setup}, a target left out keeps its picture`, `${setup}-beside-19`, `${setup}-beside-24`, inBox);
    moved(`${setup}, the target moves while it is drawn`, `${setup}-beside-10`, `${setup}-beside-19`);
    moved(`${setup}, the target moves on after it was held`, `${setup}-beside-24`, `${setup}-beside-33`);
  }
  for (const setup of setups.filter((name) => log.shots.includes(`${name}-swapped-19`)))
    for (const frame of [9, 39]) // A target of the window's size draws what a window draws, history and exposure included.
      same(`${setup} frame ${frame}, a target against a window of its size`, `${setup}-alone-${frame}`, `${setup}-swapped-${frame}`,
        (x, y) => y < 490, 2);

  assert.deepEqual(Object.keys(log.refusals), ['undeclared', 'undrawn', 'changed', 'removed']);
  assert.match(log.refusals.undeclared, /render target 3, but setTargets declared 1/);
  assert.match(log.refusals.undrawn, /render target 0, which has no picture yet/);
  assert.match(log.refusals.changed, /render target 0, which has no picture yet/);
  assert.match(log.refusals.removed, /render target 0, but setTargets declared 0/);
  same('a refused draw keeps the last picture', 'refused-undrawn', 'plain-beside-9');
  same('the same frame draws after the target got its picture', 'refused-recovered', 'plain-beside-10');
  same('a refused draw after a changed set keeps the last picture', 'changed-refused', 'refused-recovered');
  same('a changed set leaves the history of the window alone', 'changed-recovered', 'plain-alone-19', outside);
  same('a refused draw after the set was removed keeps the last picture', 'removed-refused', 'changed-recovered');
  same('the window goes on through a removed and a new set', 'removed-recovered', 'plain-beside-33');
  same('a target keeps its picture when the window changes size', 'resized', 'removed-recovered', inBox);
  for (const line of lines) console.log(line);
  assert.deepEqual(failures, [], 'views');
  console.log(`views: ${setups.length} setups, refusals and recovery passed`);
}

// GPU timestamps around everything a frame submits, and what the calls take on the CPU.
async function time({ setup, menu }) {
  const d = window.device, queue = d.queue, count = 240, skip = 60;
  const original = queue.submit.bind(queue);
  const querySet = d.createQuerySet({ type: 'timestamp', count: 2 * count });
  const mark = (i) => {
    const encoder = d.createCommandEncoder();
    encoder.beginComputePass({ timestampWrites: { querySet, [i % 2 ? 'beginningOfPassWriteIndex' : 'endOfPassWriteIndex']: i } }).end();
    return encoder.finish();
  };
  // Both marks go into the submissions of the frame. Between submissions of their own the card would wait for the browser
  // to record the frame, and the wait would count.
  let timed = -1, first = false;
  queue.submit = (commands) => {
    original(timed < 0 ? commands : [...(first ? [mark(2 * timed)] : []), ...commands, mark(2 * timed + 1)]);
    first = false;
  };
  const cpu = [];
  for (let i = 0; i < skip + count; ++i) {
    timed = i - skip;
    first = timed >= 0;
    const start = performance.now();
    if (!window.viewsTime(setup, menu, i === 0 ? 1 : 0)) throw Error(window.errors.join('\n'));
    if (timed >= 0) cpu.push(performance.now() - start);
    timed = -1;
    await queue.onSubmittedWorkDone(); // One frame at a time, without pauses that slow the clock down.
  }
  queue.submit = original;
  const size = 16 * count;
  const resolved = d.createBuffer({ size, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC });
  const read = d.createBuffer({ size, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST });
  const encoder = d.createCommandEncoder();
  encoder.resolveQuerySet(querySet, 0, 2 * count, resolved, 0);
  encoder.copyBufferToBuffer(resolved, 0, read, 0, size);
  original([encoder.finish()]);
  await read.mapAsync(GPUMapMode.READ);
  const stamps = new BigUint64Array(read.getMappedRange());
  const gpu = Array.from({ length: count }, (_, i) => Number(stamps[2 * i + 1] - stamps[2 * i]) / 1e6);
  if (window.errors.length) throw Error(window.errors.join('\n'));
  return { cpu, gpu };
}

export async function cost(serve, player, rounds = 3) {
  const { browser, open, close } = await serve(player);
  const setups = [[0, 'plain'], [2, 'looks'], [5, 'starter']], menus = ['no target', 'closed', 'open'];
  try {
    const page = await browser.newPage({ viewport: { width: 1920, height: 1080 }, deviceScaleFactor: 1 });
    await open(page, '?views=cost');
    console.log(JSON.stringify(await page.evaluate(() => window.ready)));
    const summary = (list) => {
      const t = list.sort((a, b) => a - b);
      return `${t[Math.floor(t.length / 10)].toFixed(3)}  ${t[t.length >> 1].toFixed(3)}`; // Fastest tenth and median.
    };
    for (const [setup, name] of setups) {
      const all = menus.map(() => ({ cpu: [], gpu: [] }));
      for (let round = 0; round < rounds; ++round)
        for (let m = 0; m < menus.length; ++m) {
          const menu = (m + round) % menus.length;
          const run = await page.evaluate(time, { setup, menu });
          all[menu].cpu.push(...run.cpu), all[menu].gpu.push(...run.gpu);
        }
      for (const [menu, t] of all.entries())
        console.log(`  ${name}, ${menus[menu]}  GPU ${summary(t.gpu)}  calls ${summary(t.cpu)}`);
    }
  } finally {
    await close();
  }
}
