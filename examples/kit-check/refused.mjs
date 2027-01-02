// SPDX-License-Identifier: MIT
// check.mjs --refused: a browser that has no memory for a buffer of virtual geometry or of occlusion culling, for the
// images and buffers of a fire, for shadow pages of another size or for a window of another size. The page takes the place
// of the browser: each one that a shot asks for is refused once, and then it and all after it.
// A shot draws a scene that stays or one that grows while it runs. The limits:
//  - the browser reports no error, so nothing ever uses a refused buffer, and every buffer is asked for in an error scope;
//  - no frame is without a model or shows it coarse: of its blocks of 8 by 8 pixels at most 0.1% differ by more than 16 codes
//    from the same frame of the simpler versions and from that of a run with enough memory;
//  - at the end the state of the one or of the other gives the reason, or the last picture is the same byte for byte as with
//    enough memory. A shot that got its memory later than that goes on with a cut and 64 frames, so that no colour from before
//    is left, and then it may differ by NOISE. Runs with enough memory differ as well, since the card does not draw the
//    triangles in the same order each time;
//  - a run with enough memory can have a fault of its own, such as a hole in a shadow. So one scene, in which a wall goes away
//    in the last frame, ends beside a picture of every triangle, with the limits of clusters.mjs;
//  - when the simpler versions draw at the end, no buffer of virtual geometry is left;
//  - what the shot asks for with enough memory is asked for at most twice as often, not in every frame.
// A card that stays full is asked again after PAUSE frames, as on the native backends, and at once when the scene changes.
// A shot that goes on for hundreds of frames counts the frames in which the page asks.
// After that a run without a refusal has to look like the first one. It has a new pipeline, which asks afresh.
// Then the device goes while the browser owes an answer. The next frame must fail and nothing may wait for ever.
//
// A fire starts again with fewer cells after a refusal, so its pictures differ from those with enough memory. Its limits:
//  - the browser reports no error, and everything is asked for in an error scope;
//  - after one refusal the fire burns in the reduced version, and after two there is none. VolumeState::reason says why;
//  - without a fire every frame shows the scene as a shot that never had one, and it asks no more.
import assert from 'node:assert/strict';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

// Pixels that may differ by one code: twice the most between two of 12 runs with enough memory. None of those had a pixel two
// codes off, so none may be.
const NOISE = { 'still-on': 2, 'crowd-on': 4, 'near-on': 0, 'more-on': 4 };
const REASON = 'too little free memory';
// A walk can end in one of the few frames in which the browser owes an answer: after a refusal the lists are only as long as
// needed, so every further object takes a new request. The shot that goes on from there has to cull again.
const WAITS = 'The browser has not allocated the memory for occlusion culling yet'; // raysynapse/device/webgpu/transport.cpp
const NEXT = { 'plain-walk': 'plain-further', 'clusters-walk': 'clusters-further', 'drag-further': 'drag-turn' };
const PAUSE = 300; // MemoryWait::pause in raysynapse/device/passes/visibility.hpp
const ANSWER = 8; // Frames that a browser may take to say no. What it asks for within them belongs to one attempt.
const BUFFERS = { createBuffer: ['Virtual geometry', 'Depth bounds', 'Occlusion culling', 'Occlusion culling list', 'Readback'] };
// The cells of a fire, what it counts, its layer and the scene behind its heat.
const FIRE = {
  createBuffer: ['Flame sums', 'Flame light', 'Sparks'],
  createTexture: ['Gas flow', 'Gas', 'Gas pressure', 'Light on smoke', 'Solids in gas', 'Depth of the smoke layer', 'Smoke layer', 'Bend of the smoke layer', 'Scene behind the heat'],
};
const NO_CELLS = 'The browser has no graphics memory left for more cells'; // raysynapse/device/webgpu/transport.cpp
const LONG = {
  clusters: { still: ['still', ...Array(10).fill('still-on')], edit: ['crowd'], edited: 10 },
  culling: { still: ['plain-walk', ...Array(60).fill('plain-further')] },
  bodies: { still: ['near', ...Array(10).fill('near-on')] },
};
const CASES = {
  clusters: [[['still'], ['still-levels'], 'still-on'], [['crowd'], ['crowd-levels'], 'crowd-on'], [['reveal'], ['reveal-levels'], '', 'reveal-full']],
  culling: [[['plain-walk'], ['plain-walk-off']], [['clusters-walk'], ['clusters-walk-off']], [['drag-walk', 'drag-further'], ['drag-walk-off', 'drag-further-off']]],
  bodies: [[['near'], ['near-levels'], 'near-on'], [['more'], ['more-levels'], 'more-on']],
};

// Runs in the page before its own script. `watched` has the labels to refuse for each function that makes something. A plan
// has the numbers of the first and the last request to refuse, or in `each` how many of each label. `late` has the frames
// until the answer for a label comes, and `broken` the label of a pass that is wrong in the first frame.
function hook(watched) {
  const destroy = GPUBuffer.prototype.destroy, owned = new WeakMap(), push = GPUDevice.prototype.pushErrorScope, pop = GPUDevice.prototype.popErrorScope, scopes = [];
  const small = Object.assign(document.createElement('canvas'), { width: 960, height: 540 }).getContext('2d', { willReadFrequently: true });
  window.asks = [], window.frames = [], window.plan = { from: 0, to: 0 }, window.held = { bytes: 0 };
  GPUBuffer.prototype.destroy = function () {
    const { held, size } = owned.get(this) ?? {};
    if (held) held.bytes -= size;
    owned.delete(this);
    return destroy.call(this);
  };
  GPUDevice.prototype.pushErrorScope = function (kind) { scopes.push({ kind }); return push.call(this, kind); };
  GPUDevice.prototype.popErrorScope = function () {
    const scope = scopes.pop();
    return pop.call(this).then(async (error) => {
      while (window.frames.length < scope?.until) await new Promise((done) => { setTimeout(done, 1); });
      return error ?? (scope?.refused ? new GPUOutOfMemoryError('Refused by the check') : null);
    });
  };
  const begin = GPUCommandEncoder.prototype.beginRenderPass;
  GPUCommandEncoder.prototype.beginRenderPass = function (desc) {
    if (window.plan.broken && desc.label === window.plan.broken && !window.frames.length) this.popDebugGroup(); // There is none.
    return begin.call(this, desc);
  };
  for (const [create, labels] of Object.entries(watched)) {
    const make = GPUDevice.prototype[create], images = create === 'createTexture';
    GPUDevice.prototype[create] = function (desc) {
      if (!labels.includes(desc.label)) return make.call(this, desc);
      const scope = scopes.findLast((one) => one.kind === 'out-of-memory'), nth = window.asks.length + 1, { each = {}, late = {} } = window.plan;
      const refused = (nth >= window.plan.from && nth <= window.plan.to) || each[desc.label]-- > 0;
      window.asks.push({ label: desc.label, size: images ? [desc.size.width, desc.size.height, desc.size.depthOrArrayLayers].join(' x ') : desc.size, frame: window.frames.length, refused, scoped: Boolean(scope) });
      if (late[desc.label]) for (const one of scopes) one.until = window.frames.length + late[desc.label];
      if (nth === window.plan.lose) queueMicrotask(() => this.destroy()); // After this frame has asked.
      if (!refused) {
        const made = make.call(this, desc);
        if (desc.label === 'Virtual geometry') owned.set(made, { held: window.held, size: desc.size }), window.held.bytes += desc.size;
        return made;
      }
      if (scope) scope.refused = true;
      else window.errors.push(`Nobody asks whether there is memory for ${desc.label}`);
      push.call(this, 'validation');
      const bad = make.call(this, { ...desc, ...(images ? { usage: 0 } : { size: 2 ** 40 }) }); // A use of it is an error, as of one that the browser refused. An image still tells its size.
      void pop.call(this);
      return bad;
    };
  }
  // The mean colours of the blocks of a frame, in the task that drew it.
  window.frameDrawn = (canvas) => {
    small.clearRect(0, 0, 960, 540); // An empty canvas hides nothing.
    small.drawImage(canvas, 0, 0, 960, 540);
    const { data } = small.getImageData(0, 0, 960, 540), sums = new Float32Array(120 * 67 * 3);
    for (let y = 0; y < 536; ++y) for (let x = 0; x < 960; ++x) for (let k = 0; k < 3; ++k) sums[3 * (120 * (y >> 3) + (x >> 3)) + k] += data[4 * (960 * y + x) + k];
    window.frames.push(sums.map((sum) => sum / 64));
  };
  // Draws shots one after the other. `like` names kept runs. A block counts if it differs from all of them. After the last frame
  // of a kept run that one stands for the rest.
  const kept = {};
  window.run = async (shots, plan, like, keep) => {
    window.asks = [], window.frames = [], window.plan = plan, window.held = { bytes: 0 };
    let threw = '';
    try { for (const shot of shots) await window.draw(shot); } catch (error) { threw = String(error.message).slice(0, 300); }
    if (keep) kept[keep] = window.frames;
    const worst = { share: 0, frame: 0 };
    for (const [i, frame] of window.frames.entries()) {
      let over = 0;
      for (let b = 0; b < frame.length; b += 3)
        over += like.every((name) => [0, 1, 2].some((k) => Math.abs(frame[b + k] - (kept[name][i] ?? kept[name].at(-1))[b + k]) > 16)) ? 1 : 0;
      const share = (300 * over) / frame.length;
      if (share > worst.share) Object.assign(worst, { share, frame: i });
    }
    const errors = window.errors.splice(0).map((text) => text.slice(0, 200));
    return { asks: window.asks, count: window.frames.length, worst, threw, errors, held: window.held.bytes };
  };
}

function apart(one, other) {
  const [a, b] = [one, other].map((file) => PNG.sync.read(file).data);
  let pixels = 0, codes = 0;
  for (let i = 0; i < a.length; i += 4) {
    const step = Math.max(...[0, 1, 2].map((k) => Math.abs(a[i + k] - b[i + k])));
    pixels += step > 0, codes = Math.max(codes, step);
  }
  return [pixels, codes];
}

// The share of the blocks of 8 by 8 pixels that differ by more than 2 codes, and the most that one differs.
function blocks(one, other) {
  const [a, b] = [one, other].map((file) => PNG.sync.read(file)), wide = a.width >> 3, high = a.height >> 3, sums = new Float64Array(3 * wide * high);
  for (let y = 0; y < 8 * high; ++y) for (let x = 0; x < 8 * wide; ++x) for (let k = 0; k < 3; ++k)
    sums[3 * ((y >> 3) * wide + (x >> 3)) + k] += (a.data[4 * (y * a.width + x) + k] - b.data[4 * (y * a.width + x) + k]) / 64;
  const each = Array.from({ length: wide * high }, (_, i) => Math.max(...[0, 1, 2].map((k) => Math.abs(sums[3 * i + k]))));
  return { share: (100 * each.filter((step) => step > 2).length) / each.length, most: Math.max(...each) };
}

// Nothing has memory from the first buffer on. The frames in which the page begins to ask.
async function attempts(page, shots, names) {
  const run = await page.evaluate(([shots, plan]) => window.run(shots, plan, []), [names.map((name) => shots.indexOf(name)), { from: 1, to: Infinity }]);
  const begins = [];
  let last = -Infinity;
  for (const { frame } of run.asks) {
    if (frame > last + ANSWER) begins.push(frame);
    last = frame;
  }
  return { ...run, begins };
}
async function rests(open, browser, kind, failures) {
  const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
  await page.addInitScript(hook, BUFFERS);
  await open(page, kind === 'bodies' ? '' : `?${kind}`);
  await page.evaluate(() => window.ready);
  const { shots } = JSON.parse(await page.evaluate(() => window.shotLog())), { still, edit, edited } = LONG[kind];
  const report = (name, { begins, asks, count, threw, errors }, right) => {
    console.log(`${right ? '' : 'WRONG '}${kind}, ${name} on a full card: ${count} frames, asked for ${asks.length} buffers in the frames from ${begins.join(', ')}`);
    if (!right || threw || errors.length) failures.push(`${kind}, ${name} on a full card asks in the frames from ${begins}. ${threw} ${errors}`);
  };
  const long = await attempts(page, shots, still), gaps = long.begins.slice(1).map((frame, i) => frame - long.begins[i]);
  report('a scene that stays', long, gaps.length >= 1 && gaps.length === Math.floor((long.count - 1 - long.begins[0]) / (PAUSE + 1)) && gaps.every((gap) => gap >= PAUSE && gap <= PAUSE + ANSWER));
  if (edit) {
    const run = await attempts(page, shots, edit);
    report('a scene that changes', run, run.begins.length === 2 && run.begins[1] >= edited && run.begins[1] <= edited + 1);
  }
  await page.close();
}

// Glass before a fire with heat, and the same without the fire.
async function fires(open, browser, out, failures) {
  const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
  await page.addInitScript(hook, FIRE);
  await open(page, '?clusters');
  await page.evaluate(() => window.ready);
  const { shots } = JSON.parse(await page.evaluate(() => window.shotLog()));
  const draw = async (name, plan, like, keep) => {
    const run = await page.evaluate(([shot, plan, like, keep]) => window.run([shot], plan, like, keep), [shots.indexOf(name), plan, like, keep]);
    const picture = await page.locator('#view').screenshot(), { fire } = JSON.parse(await page.evaluate(() => window.shotLog())).states[name];
    return { ...run, picture, fire };
  };
  const never = { from: 0, to: 0 }, none = await draw('smoke-none', never, [], 'none'), whole = await draw('smoke-levels', never, ['none']);
  for (const [name, { picture }] of Object.entries({ none, whole })) writeFileSync(join(out, `smoke-${name}.png`), picture);
  const burns = (run) => blocks(run.picture, none.picture).most > 8; // Codes. The heart of the flame has 74 of them, and 19 in the reduced version, which has only 4096 cells here.
  const report = (name, run, technique) => {
    const { fire, asks, count, worst, threw, errors } = run, wrong = [], lit = technique !== 'off';
    if (threw || errors.length) wrong.push(`errors: ${threw || errors[0]}`);
    if (asks.some((one) => !one.scoped)) wrong.push(`nobody asks whether there is memory for ${asks.find((one) => !one.scoped).label}`);
    if (fire?.technique !== technique || fire.reason !== (technique === 'full' ? '' : NO_CELLS) || fire.waiting) wrong.push(`state: ${JSON.stringify(fire)}`);
    if (burns(run) !== lit) wrong.push(lit ? 'the fire is not there' : 'a fire is there');
    if (!lit && worst.share > .1) wrong.push(`frame ${worst.frame} strays from the scene without a fire in ${worst.share.toFixed(1)}% of its blocks`);
    if (asks.length > 2 * whole.asks.length) wrong.push(`asks ${asks.length} times`);
    console.log(`${wrong.length ? 'WRONG ' : ''}a fire, ${name}: ${JSON.stringify(fire)}, ${asks.length} asked, ${count} frames, ${worst.share.toFixed(2)}% differ from no fire`);
    if (wrong.length) failures.push(`a fire, ${name}: ${wrong.join('. ')}`), writeFileSync(join(out, `smoke-${name.replace(/[^a-z0-9]+/gi, '-')}.png`), run.picture);
  };
  if (none.asks.length || none.errors.length || none.threw) failures.push(`without a fire: ${none.asks.length} asked, ${none.threw} ${none.errors}`);
  report('with enough memory', whole, 'full');
  for (const label of Object.values(FIRE).flat()) if (!whole.asks.some((one) => one.label === label)) failures.push(`a fire never asks for ${label}`);
  for (const all of [false, true]) for (const [i, { label }] of whole.asks.entries())
    report(`${label} (${i + 1})${all ? ' and all after it' : ''} refused`, await draw('smoke-levels', { from: i + 1, to: all ? Infinity : i + 1 }, ['none']), all ? 'off' : 'reduced');
  report('with enough memory again', await draw('smoke-levels', never, ['none']), 'full');
  const lost = await page.evaluate(([shot]) => window.run([shot], { from: 0, to: 0, lose: 1 }, []), [shots.indexOf('smoke-levels')]);
  console.log(`a fire, lost with the first request: ${lost.count} frames, ${lost.threw}`);
  if (!lost.threw || lost.count > 10) failures.push(`a fire on a lost device: ${lost.count} frames, ${lost.threw || 'no error'}`);
  await page.close();
}

// The player of bodies.html in a window of 1920 x 1080.
async function visitCost(open, browser, watched) {
  const page = await browser.newPage({ viewport: { width: 1920, height: 1080 }, deviceScaleFactor: 1 });
  await page.addInitScript(hook, watched);
  await open(page, '?cost');
  await page.evaluate(() => window.ready);
  return page;
}

// A game goes from small shadow pages to large ones, and the browser has no memory for those. The first pages have nothing
// in their place, so the next frame has to name them. The first finer history of a window has the stock resolve.
async function pages(open, browser, out, failures) {
  const SMALL = 256, LARGE = 1024, COUNT = 4, bytes = (side) => COUNT * side * side * 4;
  const visit = (watched = { createTexture: ['Shadow pages'], createBuffer: ['Temporal history'] }) => visitCost(open, browser, watched);
  // Opens a pipeline, draws until its programs are there and takes the steps: [pages to ask for, 1 to refuse them, frames].
  const play = async (page, steps) => {
    const run = await page.evaluate(async (steps) => {
      const states = [], said = [], push = window.errors.push, frames = async (count) => { for (let i = 0; i < count; ++i) await window.costFrame(); };
      let threw = '';
      window.errors.push = (text) => (text.includes('too little free memory') ? said.push(text) : push.call(window.errors, text)); // The log.
      try {
        window.plan = { from: 0, to: 0 };
        window.costGroup(1, 3);
        window.costOpen(1, 0, false, true);
        await frames(4);
        await window.programs();
        for (const [side, refused, count] of steps) {
          window.asks = [], window.plan = { from: refused, to: refused };
          window.costPages(side);
          await frames(count);
          states.push({ ...window.costPageState(), asks: window.asks });
        }
      } catch (error) { threw = String(error.message).slice(0, 300); }
      window.errors.push = push;
      return { states, said, threw, errors: window.errors.splice(0).map((text) => text.slice(0, 300)) };
    }, steps);
    return { ...run, picture: await page.locator('#view').screenshot() };
  };
  const report = (name, run, wrong) => {
    if (run.threw || run.errors.length) wrong.push(`errors: ${run.threw || run.errors[0]}`);
    if (run.said.length !== run.states.filter((one) => one.reason).length) wrong.push(`the log has ${run.said.length} lines`);
    console.log(`${wrong.length ? 'WRONG ' : ''}shadow pages, ${name}: ${JSON.stringify(run.states.map(({ bytes, reason, asks }) => [bytes, reason, asks.length]))}`);
    if (wrong.length) failures.push(`shadow pages, ${name}: ${wrong.join('. ')}`);
  };
  const expect = (run, wanted) => wanted.flatMap(([side, reason, asks], i) => {
    const state = run.states[i];
    if (!state) return [`step ${i + 1} is missing`];
    return [
      ...(state.bytes === bytes(side) ? [] : [`${state.bytes} bytes of pages after step ${i + 1}, not ${bytes(side)}`]),
      ...((reason ? state.reason.includes(reason) && state.reason.includes(REASON) : !state.reason) ? [] : [`the reason after step ${i + 1} is "${state.reason}"`]),
      ...(state.asks.length === asks ? [] : [`${state.asks.length} requests in step ${i + 1}, not ${asks}`]),
      ...state.asks.filter((one) => !one.scoped).map(() => 'nobody asks whether there is memory for the pages'),
    ];
  });
  let page = await visit();
  const settle = [SMALL, 0, 20], stays = await play(page, [settle, [SMALL, 0, 20]]), grows = await play(page, [settle, [LARGE, 0, 20]]);
  report('small ones that stay', stays, expect(stays, [[SMALL, '', 1], [SMALL, '', 0]]));
  report('larger ones', grows, [...expect(grows, [[SMALL, '', 1], [LARGE, '', 1]]), ...(grows.picture.equals(stays.picture) ? ['the same picture as with small ones'] : [])]);
  const refusal = `shadow pages of ${LARGE} x ${LARGE}. Those of ${SMALL} x ${SMALL} stay`;
  const refused = await play(page, [settle, [LARGE, 1, 20]]), again = await play(page, [settle, [LARGE, 1, 20], [SMALL, 0, 4], [LARGE, 0, 20]]);
  report('larger ones refused', refused, [...expect(refused, [[SMALL, '', 1], [SMALL, refusal, 1]]), ...(refused.picture.equals(stays.picture) ? [] : ['not the picture of the small ones'])]);
  report('larger ones refused and then granted', again, expect(again, [[SMALL, '', 1], [SMALL, refusal, 1], [SMALL, '', 0], [LARGE, '', 1]]));
  for (const [name, { picture }] of Object.entries({ small: stays, large: grows, refused })) writeFileSync(join(out, `pages-${name}.png`), picture);
  await page.close();
  // What a pipeline uses at once. The first error of the renderer has to name it, and not the views that could not draw.
  page = await visit();
  const first = await page.evaluate(async () => {
    window.costGroup(1, 3);
    window.asks = [], window.plan = { from: 1, to: 1 };
    try { window.costOpen(1, 0, false, true); } catch { /* window.errors has it. */ }
    for (let i = 0; i < 10; ++i) await window.costFrame().catch(() => {}); // The browser answers after the first ones.
    return { label: window.asks[0]?.label, errors: window.errors };
  });
  const said = first.errors.find((one) => one.startsWith('WebGPU re')) ?? first.errors[0] ?? 'no error', right = first.label === 'Shadow pages' && said.includes('WebGPU refused the shadow pages');
  console.log(`${right ? '' : 'WRONG '}the first shadow pages refused: ${said.slice(0, 200)}`);
  if (!right) failures.push(`the first shadow pages refused (${first.label}): ${said.slice(0, 300)}`);
  await page.close();
  page = await visit();
  await histories(page, out, failures);
  await page.close();
  page = await visit({ createTexture: ['HDR display target'], createBuffer: ['Temporal history'] });
  await targets(page, out, failures);
  await page.close();
}

// The browser refuses the window its finer history: both pairs, or only the larger one. Each pair has two buffers. The same
// group walks in each run, so each frame must look like that of the run with enough memory.
async function histories(page, out, failures) {
  const COMPACT = 2 * 8 * 1920 * 1080, LARGER = 5 * COMPACT, PAUSE = 300, COUNT = PAUSE + 30, SOON = 6; // Frames until an answer is there.
  const play = async (refused) => {
    const run = await page.evaluate(async ([refused, count]) => {
      const states = [], said = [], push = window.errors.push;
      let threw = '';
      window.errors.push = (text) => (text.includes('too little free memory') ? said.push(text) : push.call(window.errors, text)); // The log.
      try {
        window.costGroup(1, 3);
        window.costOpen(1, 0, false, true);
        window.asks = [], window.frames = [], window.plan = { from: refused ? 1 : 0, to: refused };
        for (let i = 0; i < count; ++i) {
          await window.costFrame();
          states.push(window.costTemporal());
          if (i === 1) await window.programs();
        }
      } catch (error) { threw = String(error.message).slice(0, 300); }
      window.errors.push = push;
      const asks = window.asks.filter((one) => one.label === 'Temporal history'), whole = window.whole ??= window.frames;
      const strays = window.frames.map((frame, i) => { // The share of the blocks that differ.
        let over = 0;
        for (let b = 0; b < frame.length; b += 3) over += [0, 1, 2].some((k) => Math.abs(frame[b + k] - whole[i]?.[b + k]) > 16) ? 1 : 0;
        return (300 * over) / frame.length;
      });
      return { states, said, threw, asks, strays, errors: window.errors.splice(0).map((text) => text.slice(0, 300)) };
    }, [refused, COUNT]);
    return { ...run, picture: await page.locator('#view').screenshot() };
  };
  for (const [name, refused, technique, bytes, pairs, late] of [['granted', 0, 'supersampled', LARGER, 1, 0], ['larger pair refused', 2, 'shared', COMPACT, 2, 0], ['both pairs refused', 4, 'supersampled', LARGER, 3, PAUSE]]) {
    const run = await play(refused), wrong = [], start = run.states.findIndex((one) => one.technique !== 'stock');
    const worst = Math.max(...run.strays.slice(SOON)); // The first ones wait for programs.
    if (run.threw || run.errors.length) wrong.push(`errors: ${run.threw || run.errors[0]}`);
    if (run.states.length !== COUNT) wrong.push(`${run.states.length} of ${COUNT} frames`);
    if (start < Math.max(1, late) || start > late + 2 * SOON) wrong.push(`the stock resolve drew ${start} frames`);
    if (run.states.slice(0, start).some((one) => one.bytes)) wrong.push('the stock resolve reports a finer history');
    if (run.states.slice(start).some((one, i) => one.technique !== technique || one.bytes !== bytes || one.frames !== i)) wrong.push(`then ${JSON.stringify(run.states[start])} up to ${JSON.stringify(run.states.at(-1))}`);
    if (run.asks.length !== 2 * pairs || run.asks.some((one) => !one.scoped)) wrong.push(`${run.asks.length} buffers asked for: ${JSON.stringify(run.asks)}`);
    if (run.said.length !== (late ? 1 : 0)) wrong.push(`the log has ${run.said.length} lines: ${run.said[0]}`);
    if (worst > .1) wrong.push(`a frame strays in ${worst.toFixed(2)}% of its blocks`);
    writeFileSync(join(out, `history-${name.replaceAll(' ', '-')}.png`), run.picture);
    console.log(`${wrong.length ? 'WRONG ' : ''}the finer history, ${name}: ${start} frames of the stock resolve, then ${run.states.at(-1)?.technique} with ${run.states.at(-1)?.bytes} bytes, ${run.asks.length} buffers asked for, up to ${worst.toFixed(2)}% of the blocks stray. ${run.said[0] ?? ''}`);
    if (wrong.length) failures.push(`the finer history, ${name}: ${wrong.join('. ')}`);
  }
}

// A camera beside the window's, in a corner of its HUD. The browser refuses a larger picture for it, with its finer history
// and then without. The earlier one goes on, and without an earlier one the corner is black. A smaller one is granted at
// once, and the same one after a rest. When only the finer history is refused the target comes without it. A target asks
// for a picture and the two buffers of its history, and after a refusal for a picture alone. `refuse` has the first and the
// last of these requests to refuse.
async function targets(page, out, failures) {
  const SMALL = [480, 270], LARGE = [960, 540], SMALLER = [320, 180], NONE = [0, 0], REST = PAUSE + 30;
  const MEMORY = `The GPU has ${REASON} for these render targets`, STAY = `${MEMORY}. The earlier ones stay`, BLACK = `${MEMORY}. They stay black`;
  const pixels = ([w, h], history = 5 * 16) => w * h * (20 + 16 + 4 + history); // Images at one sample, and the finer history.
  const steps = [
    { name: 'the first one', size: SMALL, frames: 30, bytes: pixels(SMALL), asks: 3 },
    { name: 'a larger one refused', size: LARGE, refuse: [1, 4], frames: 30, reason: STAY, asks: 4 },
    { name: 'then a smaller one', size: SMALLER, frames: 30, bytes: pixels(SMALLER), asks: 3 },
    { name: 'only the finer history refused', size: SMALL, refuse: [2, 3], frames: 30, bytes: pixels(SMALL, 0), asks: 4 },
    { name: 'none', size: NONE, frames: 5, asks: 0 },
    { name: 'a large one without an earlier one refused', size: LARGE, refuse: [1, 4], frames: 30, reason: BLACK, asks: 4, black: true },
    { name: 'the same one after a rest', size: null, frames: REST, bytes: pixels(LARGE), asks: 3 },
  ];
  await page.evaluate(async () => {
    window.said = [], window.say = window.errors.push;
    window.errors.push = (text) => (text.includes('too little free memory') ? window.said.push(text) : window.say.call(window.errors, text)); // The log.
    window.costGroup(1, 3);
    window.costOpen(1, 0, false, true);
    for (let i = 0; i < 4; ++i) await window.costFrame();
    await window.programs();
  });
  for (const step of steps) {
    const run = await page.evaluate(async ({ size, refuse: [from, to] = [0, 0], frames }) => {
      window.asks = [], window.frames = [], window.said.length = 0, window.plan = { from, to };
      let threw = '', late = 0;
      try {
        if (size) window.costTarget(...size);
        for (let i = 0; i < frames; ++i) {
          await window.costFrame();
          if (!window.costTargetState().bytes) ++late;
          if (i === 1) await window.programs();
        }
      } catch (error) { threw = String(error.message).slice(0, 300); }
      // The corner has 30 by 16 whole blocks of the frame, from the fourth on.
      const corner = window.frames.slice(-12).map((frame) => Array.from({ length: 16 * 30 }, (_, i) => frame.subarray(3 * (120 * (4 + Math.floor(i / 30)) + 4 + (i % 30))).slice(0, 3)));
      const most = (test) => Math.max(...corner.flatMap((blocks, i) => blocks.map((block, k) => test(block, corner[0][k], i))));
      return {
        ...window.costTargetState(), threw, late, asks: window.asks, said: [...window.said], count: window.frames.length, errors: window.errors.splice(0).map((text) => text.slice(0, 300)),
        light: most((block) => Math.max(...block)), moved: most((block, first) => Math.max(...block.map((value, k) => Math.abs(value - first[k])))),
      };
    }, step);
    const wrong = [], shown = step.size !== NONE && !step.black;
    if (run.threw || run.errors.length) wrong.push(`errors: ${run.threw || run.errors[0]}`);
    if (run.count !== step.frames) wrong.push(`${run.count} of ${step.frames} frames`);
    if (run.bytes !== (step.bytes ?? 0)) wrong.push(`${run.bytes} bytes, not ${step.bytes ?? 0}`);
    if (run.reason !== (step.reason ?? '')) wrong.push(`the reason is "${run.reason}"`);
    if (run.said.length !== (step.reason ? 1 : 0)) wrong.push(`the log has ${run.said.length} lines`);
    if (run.asks.length !== step.asks || run.asks.some((one) => !one.scoped)) wrong.push(`${run.asks.length} requests: ${JSON.stringify(run.asks)}`);
    if (step.bytes && run.late > (step.size ? ANSWER : PAUSE)) wrong.push(`the new one came after ${run.late} frames`);
    if (step.black ? run.light > 1 : run.light < 16) wrong.push(`the corner has ${run.light.toFixed(0)} codes of light`);
    if (shown && run.moved < 2) wrong.push('its picture stands still');
    writeFileSync(join(out, `target-${step.name.replaceAll(' ', '-')}.png`), await page.locator('#view').screenshot());
    console.log(`${wrong.length ? 'WRONG ' : ''}a render target, ${step.name}: ${run.bytes} bytes, ${run.late} frames without them, ${run.asks.length} requests, moves by ${run.moved.toFixed(0)} codes. ${run.reason}`);
    if (wrong.length) failures.push(`a render target, ${step.name}: ${wrong.join('. ')}`);
  }
}

// The browser refuses images while the window gets another size. Until those of the new size are granted the scene draws into
// a picture of the earlier size, from the frame on that asks for it, and this one asks first. When only this picture is
// refused, the window is empty until the new images are there. Without those the earlier size stays, and without both the
// window is empty until the page asks again. A white glyph in the HUD goes to the graphics card in the first frame of the
// first new size. Each frame that a run with `like` shows has to look like the same frame of that other run. Every run has a
// page of its own, so a broken one leaves no errors to the next.
async function windows(open, browser, out, failures) {
  const FIRST = [1920, 1080], SECOND = [1600, 900], THIRD = [1280, 720], SMALL = 'Window at an earlier size', LARGE = 'Camera light';
  const MEMORY = `The GPU has ${REASON} for`, LATE = `${MEMORY} a window of 1600 x 900. `;
  const NO_PICTURE = `${MEMORY} the scene of 1920 x 1080 in a window of another size. The window stays empty`;
  const SETTLED = 24; // Frames at the end in which no window may be empty, unless the run never gets its images.
  const drag = (each) => Array.from({ length: 24 }, (_, i) => [[1904 - 16 * i, 1071 - 9 * i], i ? null : each, i < 23 ? 1 : 40]);
  // The steps are [size, requests to refuse, frames]. `empty` has the fewest and the most frames without a picture.
  const runs = [
    { name: 'granted', steps: [[SECOND, {}, 40]], width: 1600, empty: [0, 0], said: 0 },
    { name: 'the earlier picture refused', steps: [[SECOND, { [SMALL]: 1 }, 40]], width: 1600, empty: [1, ANSWER], said: [0, 1], like: 'granted' },
    { name: 'the new images refused', steps: [[SECOND, { [LARGE]: 1 }, 40]], width: 1920, empty: [0, 0], said: 1, reason: `${LATE}It shows the scene at 1920 x 1080`, like: 'granted' },
    { name: 'both refused', steps: [[SECOND, { [SMALL]: 1, [LARGE]: 1 }, 40]], width: 1920, empty: [40, 40], said: 2, reason: `${LATE}It stays empty. ${NO_PICTURE}` },
    { name: 'both refused, then another size', steps: [[SECOND, { [SMALL]: 1, [LARGE]: 1 }, 10], [THIRD, {}, 40]], width: 1280, empty: [10, 10], said: 2 },
    { name: 'both refused, then a rest', steps: [[SECOND, { [SMALL]: 1, [LARGE]: 1 }, PAUSE + 40]], width: 1600, empty: [PAUSE / 2, PAUSE + ANSWER], said: 2 },
    { name: 'the earlier picture refused, then the first size', steps: [[SECOND, { [SMALL]: 1 }, 1], [FIRST, {}, 40]], width: 1920, empty: [1, 1], said: 0 },
    { name: 'dragged', steps: drag({}), width: 1536, empty: [0, 0], said: 0 },
    { name: 'dragged, two earlier pictures refused', steps: drag({ [SMALL]: 2 }), width: 1536, empty: [1, 2 * ANSWER], said: [0, 2], like: 'dragged' },
    { name: 'granted late', steps: [[SECOND, {}, 40]], late: { [SMALL]: 5, [LARGE]: 8 }, width: 1600, empty: [0, 0], said: 0, like: 'granted' },
    { name: 'the earlier picture refused late', steps: [[SECOND, { [SMALL]: 1 }, 40]], late: { [SMALL]: 5 }, width: 1600, empty: [1, 6], said: 0, like: 'granted' },
    { name: 'both refused late, after the first size is back', steps: [[SECOND, { [SMALL]: 1, [LARGE]: 1 }, 2], [FIRST, null, 40]], late: { [SMALL]: 6, [LARGE]: 6 }, width: 1920, empty: [2, 2], said: 0 },
    // An error that has nothing to do with the picture still counts.
    { name: 'granted, with a fault in the HUD', steps: [[SECOND, {}, 4]], broken: 'HUD', fails: 'WebGPU rejected a view update' },
  ];
  const kept = {}; // The frames of a run as strings with one character for each colour of a block.
  for (const { name, steps, late, broken, fails, width, empty: [fewest, most] = [], said, reason = '', like } of runs) {
    const page = await visitCost(open, browser, { createTexture: [SMALL, LARGE] });
    const run = await page.evaluate(async ({ steps, late, broken, keep }) => {
      const said = [], say = window.errors.push;
      window.errors.push = (text) => (text.includes('too little free memory') ? said.push(text) : say.call(window.errors, text)); // The log.
      let threw = '';
      try {
        window.costGroup(1, 3);
        window.costOpen(1, 0, false, true);
        for (let i = 0; i < 4; ++i) await window.costFrame();
        await window.programs();
        window.asks = [], window.frames = [];
        for (const [size, each, frames] of steps) {
          if (each) window.plan = { from: 0, to: 0, each, late, broken };
          window.costResize(...size);
          for (let i = 0; i < frames; ++i) await window.costFrame();
        }
      } catch (error) { threw = String(error.message).slice(0, 300); }
      const { frames, asks, errors } = window;
      // The glyph has four by five whole blocks.
      const glyph = (frame) => Math.min(...Array.from({ length: 20 }, (_, i) => 3 * (120 * (8 + Math.floor(i / 4)) + 109 + (i % 4))).flatMap((at) => [...frame.subarray(at, at + 3)]));
      return {
        ...(threw ? {} : window.costWindowState()), threw, asks, said, errors: errors.map((text) => text.slice(0, 300)), glyphs: frames.map(glyph),
        empty: frames.map((frame) => Math.max(...frame) <= 1), frames: keep ? frames.map((frame) => String.fromCharCode(...frame.map(Math.round))) : [],
      };
    }, { steps, late, broken, keep: Boolean(like) || runs.some((other) => other.like === name) });
    const title = `a window of another size, ${name}`, frames = run.empty.length;
    const report = (right, text) => {
      console.log(`${right ? '' : 'WRONG '}${title}: ${text}`);
      return right;
    };
    if (fails) {
      const text = `${frames} frames, then ${run.threw.split('\n')[0] || 'no error'}`;
      if (!report(run.asks[0]?.label === SMALL && run.threw.includes(fails) && frames === 1, text)) failures.push(`${title}: ${text}`);
      await page.close();
      continue;
    }
    kept[name] = run.frames;
    // The largest share of the blocks of a frame that differ from the same frame of the other run.
    const strays = run.frames.map((frame, i) => {
      const other = kept[like]?.[i];
      let over = 0;
      if (like && !run.empty[i]) for (let b = 0; b < frame.length; b += 3) over += [0, 1, 2].some((c) => !(Math.abs(frame.charCodeAt(b + c) - other?.charCodeAt(b + c)) <= 16)) ? 1 : 0;
      return (300 * over) / frame.length;
    }), stray = Math.max(0, ...strays);
    const wrong = [], count = steps.reduce((sum, [, , many]) => sum + many, 0), [least, last] = [said].flat();
    const empty = run.empty.filter(Boolean).length, dark = run.glyphs.filter((glyph, i) => !run.empty[i] && glyph < 250).length;
    if (run.threw || run.errors.length) wrong.push(`errors: ${run.threw || run.errors[0]}`);
    if (frames !== count) wrong.push(`${frames} of ${count} frames`);
    if (run.width !== width) wrong.push(`the scene is ${run.width} wide, not ${width}`);
    if (!run.threw && run.reason !== reason) wrong.push(`the reason is "${run.reason}"`);
    if (empty < fewest || empty > most || (most < count && run.empty.slice(-SETTLED).some(Boolean))) wrong.push(`${empty} empty frames, not ${fewest} to ${most}`);
    if (dark) wrong.push(`the glyph is missing in ${dark} frames`);
    if (stray > .1) wrong.push(`a frame strays from "${like}" in ${stray.toFixed(2)}% of its blocks`);
    if (run.said.length < least || run.said.length > (last ?? least)) wrong.push(`the log has ${run.said.length} lines: ${run.said}`);
    if (run.asks[0]?.label !== SMALL || run.asks.some((one) => !one.scoped)) wrong.push(`requests: ${JSON.stringify(run.asks.slice(0, 4))}`);
    writeFileSync(join(out, `window-${name.replace(/[^a-z]+/g, '-')}.png`), await page.locator('#view').screenshot());
    if (!report(!wrong.length, `${empty} of ${frames} frames empty, the scene ${run.width} wide, ${run.asks.length} requests${like ? `, up to ${stray.toFixed(2)}% stray` : ''}. ${run.reason ?? ''}`))
      failures.push(`${title}: ${wrong.join('. ')}`);
    await page.close();
  }
}

export async function check(serve, players, out, only) {
  mkdirSync(out);
  const failures = [];
  if (!only || only === 'smoke') {
    const { browser, open, close } = await serve(players[0]);
    try {
      await fires(open, browser, out, failures);
    } finally {
      await close();
    }
  }
  for (const [kind, part] of Object.entries({ pages, window: windows })) if (!only || kind === only) {
    const { browser, open, close } = await serve(players[1]);
    try {
      await part(open, browser, out, failures);
    } finally {
      await close();
    }
  }
  for (const [kind, cases] of Object.entries(CASES).filter(([kind]) => !only || only === 'rests' || kind === only)) {
    const { browser, open, close } = await serve(players[kind === 'bodies' ? 1 : 0]);
    try {
      await rests(open, browser, kind, failures);
      if (only === 'rests') continue;
      for (const [names, simple, further, every] of cases) {
        const next = NEXT[names.at(-1)];
        let page, shots, settled, beyond, reference, levels, frames = 0; // Frames without clusters or without culling so far.
        const visit = async () => { // After an error the page is of no more use.
          await page?.close();
          page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
          await page.addInitScript(hook, BUFFERS);
          await open(page, kind === 'bodies' ? '' : `?${kind}`);
          await page.evaluate(() => window.ready);
          ({ shots } = JSON.parse(await page.evaluate(() => window.shotLog())));
          const { picture } = await draw(simple, 0, 0, [], 'simple');
          if (every) reference = (await draw([every], 0, 0, [])).picture, levels = blocks(picture, reference);
          frames = 0;
          const run = await draw(names, 0, 0, ['simple'], 'whole');
          settled = further && (await draw([further], 0, 0, [])).picture;
          beyond = next && (await draw([next], 0, 0, [])).picture;
          return run;
        };
        const draw = async (of, from, to, like, keep) => {
          const run = await page.evaluate(([shots, plan, like, keep]) => window.run(shots, plan, like, keep), [of.map((name) => shots.indexOf(name)), { from, to }, like, keep]);
          const { states } = JSON.parse(await page.evaluate(() => window.shotLog())), before = frames;
          if (of === names) frames = names.reduce((sum, name) => sum + states[name].without, 0);
          return { ...run, picture: await page.locator('#view').screenshot(), state: states[of.at(-1)], without: frames - before };
        };
        const line = ({ share, most }) => `${share.toFixed(2)}% up to ${most.toFixed(1)}`, near = (last) => {
          const { share, most } = blocks(last, reference);
          return share <= Math.min(1, levels.share + .05) && most <= 16;
        };
        const title = names.join(' and '), whole = await visit(), technique = whole.state.technique;
        writeFileSync(join(out, `${names[0]}.png`), whole.picture);
        if (further) writeFileSync(join(out, `${further}.png`), settled);
        const scoped = whole.asks.every((one) => one.scoped), count = (asks) => asks.reduce((all, { label, size }) => ({ ...all, [`${label} ${size}`]: (all[`${label} ${size}`] ?? 0) + 1 }), {}), usual = count(whole.asks);
        console.log(`${title}: ${whole.asks.length} buffers in ${whole.count} frames, the first ${whole.without} without ${technique}, ${whole.worst.share.toFixed(2)}% of the blocks stray from ${simple.at(-1)}`);
        if (whole.errors.length || whole.threw || !whole.asks.length || !['clusters', 'occlusion'].includes(technique) || whole.state.reason) failures.push(`${title} with enough memory: ${whole.threw} ${whole.errors} ${JSON.stringify(whole.state)}`);
        // A growing crowd can already be coarse while the browser decides. The same fault after a refusal would then
        // match its own reference. Check that reference against the independent detail levels in every frame.
        if (title === 'crowd' && whole.worst.share > .1) failures.push(`${title} with enough memory: frame ${whole.worst.frame} strays from detail levels in ${whole.worst.share.toFixed(2)}% of its blocks`);
        if (every) console.log(`  beside every triangle ${line(blocks(whole.picture, reference))}, the simpler versions ${line(levels)}`);
        if (every && !near(whole.picture)) failures.push(`${title} with enough memory strays from every triangle: ${line(blocks(whole.picture, reference))}`);
        if (!scoped) failures.push(`${title}: nobody asks whether there is memory for ${whole.asks.find((one) => !one.scoped).label}`);
        for (const all of [false, true]) for (let nth = 1; ; ++nth) {
          const run = await draw(names, nth, all ? Infinity : nth, ['simple', 'whole']), first = run.asks.find((one) => one.refused);
          if (!first) break; // The shot asks for no more.
          const name = `${title}, ${first.label} of ${first.size} bytes in frame ${first.frame}${all ? ' and all after it' : ''}`, wrong = [];
          const times = count(run.asks.filter((one) => one.refused));
          let { state, picture: last } = run, same = last.equals(whole.picture) && 'the same picture';
          const waits = next && state.reason === WAITS && !run.errors.length && !run.threw;
          const on = waits && await draw([next], 0, 0, []); // The first shot that uses the new lists.
          if (on) {
            state = on.state, last = on.picture;
            same &&= last.equals(beyond) && `the same picture, also in ${next} after the answer`;
            if (on.threw || on.errors.length) wrong.push(`errors in ${next}: ${on.threw || on.errors[0]}`);
          }
          // After such an answer culling may lack memory only if the answer itself was a refusal. The last requests were open.
          const full = !waits || run.asks.some((one) => one.refused && one.frame === run.asks.at(-1).frame);
          const reason = [state.reason, state.clusters, state.culling].filter(Boolean).join('. ');
          if (!same && !reason && further && !run.errors.length && !run.threw) {
            last = (await draw([further], 0, 0, [])).picture;
            const [pixels, codes] = apart(last, settled);
            same = pixels <= NOISE[further] && codes <= 1 && `the same picture after a cut but for ${pixels} pixels by ${codes}`;
          }
          if (!same && every && near(last)) same = `${line(blocks(last, reference))} beside every triangle`;
          if (run.threw || run.errors.length) wrong.push(`errors: ${run.threw || run.errors[0]}`);
          if (run.count !== whole.count) wrong.push(`${run.count} of ${whole.count} frames`);
          if (run.worst.share > .1) wrong.push(`frame ${run.worst.frame} strays in ${run.worst.share.toFixed(1)}% of its blocks`);
          if (every && !near(last)) wrong.push(`strays from every triangle: ${line(blocks(last, reference))}`);
          if (['levels', 'off'].includes(state.technique) && run.held) wrong.push(`${run.held} bytes of virtual geometry are left`);
          if (!(full && reason.includes(REASON)) && !(state.technique === technique && same)) wrong.push(`no reason: ${JSON.stringify(state)}`);
          const often = Object.entries(times).filter(([what, n]) => n > 2 * Math.max(1, usual[what] ?? 0));
          if (often.length) wrong.push(`asks again and again: ${JSON.stringify(often)}`);
          console.log(`  ${wrong.length ? 'WRONG ' : ''}${name}: ${state.technique}, ${reason || same || 'no reason'}, ${run.without} frames without, up to ${run.worst.share.toFixed(2)}% stray, ${run.asks.length} asked`);
          if (wrong.length) {
            failures.push(`${name}: ${wrong.join('. ')}`);
            writeFileSync(join(out, `${names[0]}-${nth}${all ? '-all' : ''}.png`), last);
          }
          if ([run, on].some((one) => one && (one.threw || one.errors.length))) await visit();
        }
        const again = await draw(names, 0, 0, ['simple', 'whole']);
        console.log(`  ${title}, with enough memory again: ${again.state.technique}, ${again.state.reason || 'no reason'}, ${again.without} frames without, ${again.asks.length} asked`);
        if (again.state.technique !== technique || again.state.reason || again.asks.length !== whole.asks.length) failures.push(`${title} with enough memory again: ${JSON.stringify(again.state)}`);
        for (const lose of [1, Math.ceil(whole.asks.length / 2)]) {
          const { asks, count: drawn, threw } = await page.evaluate(([shots, plan]) => window.run(shots, plan, []), [names.map((name) => shots.indexOf(name)), { from: 0, to: 0, lose }]);
          console.log(`  ${title}, lost with ${asks[lose - 1].label} of ${asks[lose - 1].size} bytes in frame ${asks[lose - 1].frame}: ${drawn} frames, ${threw}`);
          if (!threw || drawn > asks[lose - 1].frame + 10) failures.push(`${title}, a device that is lost with buffer ${lose}: ${drawn} frames, ${threw || 'no error'}`);
          await visit();
        }
        await page.close();
      }
    } finally {
      await close();
    }
  }
  assert.equal(failures.length, 0, `\n${failures.join('\n')}`);
  console.log('refused: passed');
}
