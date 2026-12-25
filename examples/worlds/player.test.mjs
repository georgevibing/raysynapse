// SPDX-License-Identifier: MIT
// The parts of the page side that need no browser: the packed download and the steps of the automatic quality.
import { strict as assert } from 'node:assert';
import { existsSync, readFileSync } from 'node:fs';
import { registerHooks } from 'node:module';
import { test } from 'node:test';
import { rows } from './flats/author/rows.mjs';
import { shrink } from './shrink.mjs';
import { PIECE, unpack } from './unpack.mjs';

test('the download comes back byte for byte', async () => {
  // Corners, blocks, indices and a rest that fills no record.
  const corners = new Float32Array(PIECE / 4), indices = new Int32Array(PIECE / 4), rest = Buffer.from('the end of the file');
  corners.forEach((_, i) => { corners[i] = Math.sin(i / 1600) * (i % 16); });
  indices.forEach((_, i) => { indices[i] = (i * 7 >> 2) - (i % 3 === 2 ? 900 : 0); });
  const noise = Buffer.from(Array.from({ length: 5000 }, (_, i) => i * i * 2654435761 >>> 24));
  const source = Buffer.concat([Buffer.from(corners.buffer), Buffer.from(indices.buffer), noise, rest]);
  const packed = shrink(source);
  assert.ok(packed.length < source.length / 2);
  const back = Buffer.from(await unpack(packed.buffer.slice(packed.byteOffset, packed.byteOffset + packed.length)));
  assert.ok(back.equals(source));
});

test('a sky and its light come back too, and are a good deal smaller', async () => {
  // Pixels of four bytes and texels of four half floats that change slowly, as in a sky.
  const sky = Buffer.alloc(PIECE), light = new Uint16Array(PIECE / 2);
  for (let i = 0; i < PIECE; ++i) sky[i] = i % 4 === 3 ? 130 : 128 + 90 * Math.sin(i / 9000) + 20 * Math.sin(i / 700) + (i % 4) * 5;
  light.forEach((_, i) => { light[i] = i % 4 === 3 ? 0x3c00 : 0x3800 + 300 * Math.sin(i / 7000) + 3 * (i * 2654435761 % 7); });
  for (const source of [sky, Buffer.from(light.buffer), Buffer.concat([sky, Buffer.from(light.buffer), sky.subarray(0, 4099)])]) {
    const packed = shrink(source);
    assert.ok(packed.length < source.length / 3);
    const back = Buffer.from(await unpack(packed.buffer.slice(packed.byteOffset, packed.byteOffset + packed.length)));
    assert.ok(back.equals(source));
  }
});

test('a sky packed in runs gets plain rows, a damaged one is refused', () => {
  const head = Buffer.from('#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 8\n'), row = [2, 2, 0, 8, 136, 7, 3, 1, 2, 3, 133, 4, 8, 1, 2, 3, 4, 5, 6, 7, 8, 136, 130];
  const plain = rows(Buffer.from([...head, ...row, ...row])), first = [...plain.subarray(head.length, head.length + 8)];
  assert.equal(plain.length, head.length + 64);
  assert.deepEqual(first, [7, 1, 1, 130, 7, 2, 2, 130]);
  assert.ok(plain.subarray(head.length, head.length + 32).equals(plain.subarray(head.length + 32)));
  assert.throws(() => rows(Buffer.from([...head, ...row, ...row.slice(0, -1)])), /damaged/);
  assert.throws(() => rows(Buffer.from('a text')), /not a Radiance picture/);
});

test('a file that was not packed stays as it is, a damaged one is refused', async () => {
  const plain = new Uint8Array([1, 2, 3]).buffer;
  assert.equal(await unpack(plain), plain);
  const packed = shrink(Buffer.alloc(3000, 7));
  packed.writeUInt32LE(2999, 4);
  await assert.rejects(unpack(packed.buffer.slice(packed.byteOffset, packed.byteOffset + packed.length)), /damaged/);
});

// The page finds these two files beside player.mjs. Here they still lie in their own folders.
async function player() {
  const places = { './pace.mjs': '../orbit/pace.mjs', './support.js': '../starter/template/host/web/support.js' };
  const hooks = registerHooks({ resolve: (name, context, next) => next(places[name] && context.parentURL?.endsWith('player.mjs') ? new URL(places[name], import.meta.url).href : name, context) });
  const module = await import('./player.mjs');
  hooks.deregister();
  return module;
}

test('loading reports its progress, also where the server packs the file once more', async () => {
  const { receive, prepared } = await player();
  const parts = [400, 350, 250].map((size, i) => new Uint8Array(size).fill(i + 1));
  const answer = headers => new Response(new ReadableStream({ start(c) { parts.forEach(part => c.enqueue(part)); c.close(); } }), { headers });
  for (const headers of [{ 'content-length': '1000' }, { 'content-length': '960', 'content-encoding': 'gzip' }]) {
    const seen = [], whole = new Uint8Array(await receive(answer(headers), (share, stage) => seen.push(share) && assert.equal(stage, 'load')));
    assert.deepEqual([whole.length, whole[399], whole[400], whole[999]], [1000, 1, 2, 3]);
    assert.ok(seen.length === 4 && seen[0] > .3 && seen[0] < .5 && seen.at(-1) === 1);
    seen.slice(1).forEach((share, i) => assert.ok(share >= seen[i] && share <= 1));
  }
  assert.equal((await receive(answer({}), () => assert.fail('No size, no progress'))).byteLength, 1000);
  await assert.rejects(receive(answer({ 'content-length': '1200' }), () => {}), /whole scene/);
  await assert.rejects(receive(new Response('', { status: 404 }), () => {}), /connection/);
  const steps = [26, 10, 5, 1, 0].map(left => prepared(left, 26));
  assert.ok(steps[0] === 0 && steps.at(-1) === 1 && steps.every((share, i) => !i || share > steps[i - 1]));
});

test('the first level follows from a measured frame', async () => {
  const { fittingStep, stepsFrom } = await player();
  const steps = stepsFrom(1, 1920 * 1080), low = steps.findIndex(step => step.tier === 0), last = steps.length - 1;
  assert.equal(fittingStep(steps, low, 4), 0); // A fast card leaves the simple level.
  assert.equal(fittingStep(steps, low, 14), low); // It keeps up, but has no room for more.
  assert.equal(fittingStep(steps, low, 18), last);
  assert.equal(fittingStep(steps, low, 90), last); // Nothing fits. Take the cheapest.
  assert.equal(fittingStep(steps, 0, 14), 0);
  assert.ok(fittingStep(steps, 0, 20) > 0);
  for (const ms of [0, NaN, undefined]) assert.equal(fittingStep(steps, low, ms), low); // Nothing was measured.
  for (let ms = 1, before = 0; ms < 60; ++ms) {
    const step = fittingStep(steps, low, ms);
    assert.ok(step >= before, `A slower card never gets more at ${ms} ms`);
    before = step;
  }
});

test('a second visit starts at the step of the first', async () => {
  const { sameStep, stepsFrom } = await player();
  const steps = stepsFrom(1, 1920 * 1080), small = stepsFrom(1, 1280 * 720);
  steps.forEach((step, i) => assert.equal(sameStep(steps, { ...step }), i));
  // Another window: the same step where there is one, and never a dearer one.
  steps.forEach(step => { const again = small[sameStep(small, step)]; assert.ok(again.cost <= step.cost * 1.01 || again === small.at(-1)); });
  assert.equal(sameStep(steps, { tier: 2, share: 1, cost: 1920 * 1080 }), 0);
  assert.equal(sameStep(steps, { tier: 0, share: .1, cost: 1 }), steps.length - 1);
});

test('the film never goes above the measured level, and does not leave the simple one', async () => {
  const { fittingStep, highestStep, stepsFrom } = await player();
  const full = 1920 * 1080, steps = stepsFrom(2, full), low = steps.findIndex(step => !step.tier);
  steps.forEach((step, at) => {
    const highest = highestStep(steps, at, Infinity);
    assert.equal(highest, step.tier ? 0 : low); // Without a measurement only the simple level holds it.
    for (const ms of [4, 9.5, 14, 30]) {
      const chosen = fittingStep(steps, at, ms), limit = Math.max(steps[chosen].cost, step.cost * 12 / ms);
      assert.equal(highestStep(steps, chosen, limit), steps[chosen].tier ? chosen : Math.max(chosen, low), `step ${at}, ${ms} ms`);
    }
  });
  // A smaller window has room for a higher share at the same cost.
  const small = stepsFrom(2, full / 2), limit = steps[1].cost;
  assert.equal(highestStep(small, 1, limit), 0);
});

test('the automatic quality only ever gets cheaper, and keeps a readable size', async () => {
  const { addressOptions, stepsFrom, worlds } = await player();
  for (const full of [1280 * 720, 1920 * 1080, 3840 * 2160])
    for (const tier of [0, 1, 2]) {
      const steps = stepsFrom(tier, full);
      assert.equal(steps[0].tier, tier);
      assert.equal(steps[0].share, 1);
      steps.slice(1).forEach((step, i) => assert.ok(step.cost < steps[i].cost && step.tier <= steps[i].tier));
      steps.forEach(step => assert.ok(step.share * full >= 640 * 360 - 1));
    }
  assert.deepEqual(addressOptions('?quality=low&scale=0.5&variant=2'), { quality: 0, scale: .5, variant: '2' });
  assert.deepEqual(addressOptions('?quality=best&scale=9'), { quality: undefined, scale: undefined, variant: '' });
  const listed = [...readFileSync(new URL('CMakeLists.txt', import.meta.url), 'utf8').matchAll(/^world\((\w+) (\w+)\)/gm)];
  assert.deepEqual(listed.map(([, id]) => id), worlds);
  for (const [, , folder] of listed) for (const file of ['scene.hpp', 'world.cmake']) assert.ok(existsSync(new URL(folder + '/' + file, import.meta.url)));
});
