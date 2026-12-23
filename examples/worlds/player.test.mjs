// SPDX-License-Identifier: MIT
// The parts of the page side that need no browser: the packed download and the steps of the automatic quality.
import { strict as assert } from 'node:assert';
import { existsSync, readFileSync } from 'node:fs';
import { registerHooks } from 'node:module';
import { test } from 'node:test';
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

test('a file that was not packed stays as it is, a damaged one is refused', async () => {
  const plain = new Uint8Array([1, 2, 3]).buffer;
  assert.equal(await unpack(plain), plain);
  const packed = shrink(Buffer.alloc(3000, 7));
  packed.writeUInt32LE(2999, 4);
  await assert.rejects(unpack(packed.buffer.slice(packed.byteOffset, packed.byteOffset + packed.length)), /damaged/);
});

test('the automatic quality only ever gets cheaper, and keeps a readable size', async () => {
  // The page finds these two files beside player.mjs. Here they still lie in their own folders.
  const places = { './pace.mjs': '../orbit/pace.mjs', './support.js': '../starter/template/host/web/support.js' };
  const hooks = registerHooks({ resolve: (name, context, next) => next(places[name] && context.parentURL?.endsWith('player.mjs') ? new URL(places[name], import.meta.url).href : name, context) });
  const { addressOptions, stepsFrom, worlds } = await import('./player.mjs');
  hooks.deregister();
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
