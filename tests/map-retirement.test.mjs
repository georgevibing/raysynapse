// SPDX-License-Identifier: MIT
// Tests the memory accounting of live material maps in the browser, with a mock device.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {test} from 'node:test';

const source = readFileSync(new URL('../raysynapse/device/webgpu/retirement.js', import.meta.url), 'utf8');
const MiB = 1 << 20;

function play() {
  const scopes = [], found = [], waiting = [];
  const preinitializedWebGPUDevice = {
    lost: new Promise(() => {}),
    addEventListener() {},
    pushErrorScope: filter => scopes.push(filter),
    popErrorScope: async () => (scopes.pop(), found.shift() ?? null),
    queue: {onSubmittedWorkDone: () => new Promise(done => waiting.push(done))},
  };
  const module = {preinitializedWebGPUDevice};
  new Function('Module', source)(module);
  const maps = module.mapRetirement;
  return {
    maps, scopes, found,
    edit(id, bytes) {
      assert.equal(maps.reserve(id, bytes), 1);
      maps.commit(id, true);
    },
    // Completes all submitted work.
    async done() {
      for (const done of waiting.splice(0)) done();
      await new Promise(setImmediate);
    },
  };
}

test('a frame that is given up leaves its maps to the next one and stops nobody', async () => {
  const {maps, scopes, edit, done} = play();
  const one = maps.init(), other = maps.init();
  edit(other, 2 * MiB);
  assert.equal(maps.begin(other), 1);
  maps.finish(other, true);

  edit(one, MiB);
  assert.equal(maps.begin(one), 1);
  assert.equal(scopes.length, 3);
  maps.finish(one, false); // An error occurred before the frame was submitted.
  await done();
  assert.equal(scopes.length, 0);
  assert(maps.valid(one) && maps.valid(other) && maps.available(), maps.report().error);
  assert.equal(maps.report().used, 3 * MiB);
  assert.equal(maps.room(), 509 * MiB, 'A refusal can name what is left of 512 MiB');

  assert.equal(maps.begin(one), 1, 'The next frame takes the same maps');
  assert.equal(scopes.length, 3);
  maps.finish(one, true);
  assert.equal(maps.begin(one), 0, 'Sent once');
  edit(one, 0);
  assert.equal(maps.begin(one), 1);
  maps.finish(one, true);
  assert.equal(maps.report().used, 3 * MiB, 'The queue can still read them');
  await done();
  assert.equal(maps.report().used, 2 * MiB);
});

test('an edit after a frame that was given up waits for the queue, which can still write the old maps', async () => {
  const {maps, edit, done} = play();
  const one = maps.init();
  edit(one, MiB);
  assert.equal(maps.begin(one), 1);
  maps.finish(one, false);
  edit(one, 2 * MiB);
  assert.equal(maps.report().used, 3 * MiB);
  await done();
  assert.equal(maps.report().used, 2 * MiB);
  edit(one, 4 * MiB); // No frame has used the previous maps.
  assert.equal(maps.report().used, 4 * MiB);

  assert.equal(maps.begin(one), 1);
  maps.finish(one, false);
  maps.close(one);
  assert.equal(maps.report().used, 4 * MiB);
  await done();
  assert.equal(maps.report().used, 0);
});

test('an error of the browser ends the maps of its device, also in a frame that was given up', async () => {
  for (const submitted of [false, true]) {
    const {maps, found, edit, done} = play();
    const one = maps.init();
    edit(one, MiB);
    assert.equal(maps.begin(one), 1);
    found.push({message: 'No memory'});
    maps.finish(one, submitted);
    await done();
    assert(!maps.valid(one) && !maps.available());
    assert.equal(maps.report().error, 'No memory');
  }
});
