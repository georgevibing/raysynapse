// SPDX-License-Identifier: MIT
// check.mjs --edits: a town after small changes (edits.hpp) against the same town drawn by a pipeline that never saw
// an edit. Chosen before the first run:
//  - every pair is the same byte for byte;
//  - changes of different kinds show different pictures, or a pair proves nothing.
// Chosen later: probe light does not repeat to the byte, not even between two pipelines without an edit. Its pairs lie
// 0.015 to 0.021 of 255 apart in the mean, with or without a renderer that keeps its trees. Where old trees stay by
// mistake they are 1.3 off, so PROBES catches that.
// check.mjs --edits --cost <player folder> times one change in each frame in the browser, as kit-check --edits-cost does on Windows.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const PROBES = .05; // Mean distance of a pixel, in steps of 255.

export function checkEdits(dir) {
  const { shots, equal } = JSON.parse(readFileSync(join(dir, 'edits.json'), 'utf8'));
  const images = new Map(shots.map((name) => [name, PNG.sync.read(readFileSync(join(dir, `${name}.png`))).data]));
  const apart = (a, b) => {
    const x = images.get(a), y = images.get(b);
    assert.equal(x.length, y.length);
    let count = 0;
    for (let i = 0; i < x.length; i += 4) count += x[i] !== y[i] || x[i + 1] !== y[i + 1] || x[i + 2] !== y[i + 2];
    return count;
  };
  const distance = (a, b) => {
    const x = images.get(a), y = images.get(b);
    let sum = 0;
    for (let i = 0; i < x.length; i += 4) sum += Math.max(...[0, 1, 2].map((c) => Math.abs(x[i + c] - y[i + c])));
    return sum / (x.length / 4);
  };
  const failures = [];
  let before;
  for (const [edited, fresh] of equal) {
    if (edited.endsWith('-probes')) {
      const mean = distance(edited, fresh);
      console.log(`${edited.padEnd(16)} ${mean.toFixed(3)} of 255 from a new pipeline`);
      if (!(mean <= PROBES)) failures.push(`${edited} is not the picture of a new pipeline: ${mean.toFixed(3)} of 255`);
      continue;
    }
    const count = apart(edited, fresh);
    console.log(`${edited.padEnd(16)} ${count} pixels differ from a new pipeline`);
    if (count) failures.push(`${edited} is not the picture of a new pipeline: ${count} pixels`);
    if (before?.setup === edited.split('-')[1] && apart(before.name, edited) < 100) failures.push(`${edited} shows what ${before.name} shows`);
    if (edited.endsWith('-plain')) before = { name: edited, setup: 'plain' };
  }
  assert(equal.length >= 20, 'pairs missing');
  assert.equal(failures.length, 0, `\n${failures.join('\n')}`);
  console.log(`edits: ${equal.length} pairs passed`);
}

// Runs in the page. The graphics card finishes between two frames, so only the calls themselves are timed. An edit over
// a millisecond is kept with what the page sent and which buffers it made until the edit was over.
async function time({ setup, change, frames, restart }) {
  const times = { edit: [], call: [], draw: [], late: [], made: 0, sent: 0, began: 0 };
  const watch = (device) => {
    const seen = [], { queue } = device, make = device.createBuffer, write = queue.writeBuffer;
    device.createBuffer = (about) => (seen.push({ at: performance.now(), made: about.size }), make.call(device, about));
    queue.writeBuffer = (buffer, offset, data, from = 0, size = undefined) => {
      const unit = data.BYTES_PER_ELEMENT ?? 1;
      seen.push({ at: performance.now(), sent: size === undefined ? data.byteLength - from * unit : size * unit });
      return write.call(queue, buffer, offset, data, from, ...(size === undefined ? [] : [size]));
    };
    return seen;
  };
  for (let i = 0; i < frames; ++i) {
    if (window.device && !window.device.seen) window.device.seen = watch(window.device);
    const seen = window.device?.seen ?? [], start = performance.now();
    seen.length = 0;
    const result = window.editsTime(setup, change, Number(restart && i === 0));
    if (!result) throw Error(window.errors.join('\n') || 'The town did not draw');
    const [edit, call, draw] = result.split(' ').map(Number);
    const inside = seen.filter(({ at }) => at <= start + call);
    if (restart && i === 0) times.began = seen.filter(({ made }) => made).length;
    await window.device.queue.onSubmittedWorkDone();
    if (i < 5) continue;
    const sent = inside.reduce((sum, { sent = 0 }) => sum + sent, 0), made = inside.filter(({ made }) => made).map(({ made }) => made);
    times.made += made.length, times.sent += sent;
    times.edit.push(edit), times.call.push(call), times.draw.push(draw);
    if (edit > 1) times.late.push({ i, edit, sent, made });
  }
  if (window.errors.length) throw Error(window.errors.join('\n'));
  return times;
}

export async function cost(serve, player, rounds = 10) {
  const { browser, open, close } = await serve(player);
  const setups = ['plain', 'full'], changes = ['nothing', 'one place', '100 vertices', 'one material', 'one draw in, one out'];
  try {
    const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
    // A page of its own gets a clock of 5 microseconds. Others have 100.
    await page.route('**/*', async (route) => {
      const response = await route.fetch();
      await route.fulfill({ response, headers: { ...response.headers(), 'cross-origin-opener-policy': 'same-origin', 'cross-origin-embedder-policy': 'require-corp' } });
    });
    await open(page, '?edits=cost');
    console.log(JSON.stringify(await page.evaluate(() => window.ready)), await page.evaluate(() => window.crossOriginIsolated) ? 'fine clock' : 'coarse clock');
    const of = (list, share) => list[Math.min(list.length - 1, Math.floor(share * list.length))].toFixed(3).padStart(9);
    for (const [setup, name] of setups.entries()) {
      const all = changes.map(() => ({ edit: [], call: [], draw: [] })), late = [];
      let restart = true, frame = 0, buffers = 0, bytes = 0, began = 0;
      for (let round = -1; round < rounds; ++round)
        for (let i = 0; i < changes.length; ++i) {
          const change = round % 2 ? changes.length - 1 - i : i;
          const run = await page.evaluate(time, { setup, change, frames: 105, restart });
          restart = false, began ||= run.began;
          for (const { i: at, edit, sent, made } of round < 0 ? [] : run.late)
            late.push(`      frame ${frame + at}, ${changes[change]}: ${edit.toFixed(3)} ms, ${sent} bytes sent, ${made.length ? `buffers made: ${made.join(', ')} bytes` : 'no buffer made'}`);
          frame += 105;
          if (round < 0) continue; // The first round does not count.
          buffers += run.made, bytes += run.sent;
          for (const key of ['edit', 'call', 'draw']) all[change][key].push(...run[key]);
        }
      console.log(`  ${name.padEnd(24)}  edit median  95%  longest  over 1 ms  call median  draw median (milliseconds of the page)`);
      for (const [i, t] of all.entries()) {
        const slow = t.edit.filter((ms) => ms > 1).length;
        for (const key of ['edit', 'call', 'draw']) t[key].sort((a, b) => a - b);
        console.log(`    ${changes[i].padEnd(24)}${of(t.edit, 0.5)}${of(t.edit, 0.95)}${of(t.edit, 1)}${String(slow).padStart(6)}${of(t.call, 0.5)}${of(t.draw, 0.5)}`);
      }
      console.log([`      all edits together: ${bytes} bytes sent, ${buffers} buffers made (${began} by the pipeline when it began)`, ...late].join('\n'));
    }
  } finally {
    await close();
  }
}
