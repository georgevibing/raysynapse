// SPDX-License-Identifier: MIT
// Run with Emscripten active from the repository root after creating out/.
// em++ -std=c++23 -O2 -fexceptions --use-port=emdawnwebgpu -sENVIRONMENT=node -sMODULARIZE -sEXPORT_ES6 -sSTACK_SIZE=1048576 --no-entry raysynapse/device/tests/webgpu-marker-probe.cpp -o out/marker.mjs
// node raysynapse/device/tests/webgpu-marker-probe.mjs out/marker.mjs
import assert from 'node:assert/strict';
import { setImmediate } from 'node:timers/promises';
import { pathToFileURL } from 'node:url';

const { default: init } = await import(pathToFileURL(process.argv[2]));

// Execute the real C++ timer and Emdawn callbacks. Queue writes are independent
// of the two command buffers. A discarded list leaves all its old bytes intact.
async function fresh(supported = true) {
  const maps = [], resolves = [], submits = [], writes = [], clears = [], sizes = [];
  const control = { drop: '', duration: 100000n, now: 1000000n };
  const device = {
    features: new Set(supported ? ['timestamp-query'] : []),
    queue: {
      writeBuffer(dst, offset, data, start, size) {
        assert.equal(dst.mapState, 'unmapped');
        assert.equal(size, 8);
        dst.data.set(data.subarray(start, start + size), offset);
        assert.ok(new Uint32Array(dst.data.buffer, offset, 2).every(Boolean));
        writes.push(offset);
      },
      submit(lists) {
        assert.equal(lists.length, 1);
        const [{ kind, commands }] = lists;
        submits.push(kind);
        if (control.drop !== kind && control.drop !== 'both') for (const command of commands) command();
      },
    },
    createQuerySet({ count }) {
      assert.equal(count, 4096);
      return { times: new BigUint64Array(count) };
    },
    createBuffer({ size }) {
      sizes.push(size);
      return {
        data: new Uint8Array(size),
        mapState: 'unmapped',
        mapAsync(mode, offset, length) {
          assert.deepEqual([mode, offset, this.mapState], [1, 0, 'unmapped']);
          assert.ok(length <= size);
          this.mapState = 'pending';
          return new Promise((resolve, reject) => maps.push({
            length,
            ok: () => { this.mapState = 'mapped'; resolve(); },
            fail: () => { this.mapState = 'unmapped'; reject(new Error('device lost')); },
          }));
        },
        getMappedRange(offset, length) {
          assert.equal(this.mapState, 'mapped');
          if (control.drop === 'read') throw new Error('injected read failure');
          return this.data.buffer.slice(offset, offset + length);
        },
        unmap() { this.mapState = 'unmapped'; },
      };
    },
    createCommandEncoder() {
      const commands = [];
      let kind = 'scene';
      return {
        beginComputePass({ timestampWrites: w }) {
          const { querySet, beginningOfPassWriteIndex: i, endOfPassWriteIndex: j } = w;
          assert.equal(j, i + 1);
          return { end: () => commands.push(() => {
            querySet.times[i] = control.now;
            querySet.times[j] = control.now += control.duration;
          }) };
        },
        resolveQuerySet(query, first, count, buffer, offset) {
          kind = 'resolve';
          assert.equal(offset, first * 8);
          resolves.push([first, count]);
          commands.push(() => new BigUint64Array(buffer.data.buffer, offset, count).set(query.times.subarray(first, first + count)));
        },
        copyBufferToBuffer(src, offset, dst, start, size) {
          assert.deepEqual([offset, start, size], [resolves.at(-1)[0] * 8, 0, resolves.at(-1)[1] * 8]);
          commands.push(() => dst.data.set(src.data.subarray(offset, offset + size), start));
        },
        clearBuffer(dst, offset, size) {
          assert.equal(size, 4);
          clears.push([kind, offset]);
          commands.push(() => dst.data.fill(0, offset, offset + size));
        },
        finish: () => ({ kind, commands }),
      };
    },
  };
  const wasm = await init({ preinitializedWebGPUDevice: device });
  wasm._setup();
  return { wasm, control, maps, resolves, submits, writes, clears, sizes };
}

{
  const { wasm, control, maps, submits, writes, clears } = await fresh();
  wasm._start_clock();
  const results = [];
  for (const [drop, duration] of [['', 100], ['scene', 300], ['', 400], ['resolve', 700], ['both', 600], ['', 100]]) {
    control.drop = drop;
    control.duration = BigInt(duration) * 1000n;
    assert.equal(wasm._emit(2, 0), 2);
    maps.at(-1).ok();
    await setImmediate();
    assert.equal(wasm._emit(0, 0), 0);
    results.push(wasm._measured(0));
  }
  console.log('Warm, dropped scene, recovery, dropped resolve, both dropped, recovery (us, -1 absent)', results);
  assert.deepEqual(results, [200, -1, 800, -1, -1, 200]);
  assert.deepEqual(submits, Array(6).fill(['scene', 'resolve']).flat());
  assert.deepEqual(writes, Array(6).fill(32));
  assert.deepEqual(clears, Array(6).fill([['scene', 32], ['resolve', 36]]).flat());
  assert.equal(wasm._emit(2, 1), 2); // Abandoned before submitting.
  assert.equal(wasm._emit(2, 2), 2); // Submitted without sealing.
  assert.equal(wasm._emit(0, 0), 0);
  assert.equal(maps.length, 6);
  assert.equal(wasm._measured(0), -1);
  assert.equal(wasm._measured(1), -1);
  for (const drop of ['read', '']) {
    control.drop = drop;
    assert.equal(wasm._emit(1, 0), 1);
    maps.at(-1).ok();
    await setImmediate();
    assert.equal(wasm._emit(0, 0), 0);
    assert.equal(wasm._measured(0), drop ? -1 : 100);
  }
  wasm._drop();
}

{
  const { wasm, sizes, writes, submits, maps } = await fresh(false);
  wasm._start_clock();
  assert.equal(wasm._emit(257, 0), 0);
  assert.equal(sizes.length + writes.length + submits.length + maps.length, 0);
  wasm._drop();
}

{
  const { wasm, maps, resolves, writes, submits, sizes } = await fresh();
  assert.equal(wasm._emit(257, 0), 0);
  assert.equal(sizes.length + writes.length + submits.length + maps.length, 0);
  wasm._start_clock();
  for (const [count, issued] of [[255, 255], [256, 256], [257, 256], [1, 1], [1, 1], [1, 1], [1, 1], [1, 1], [3, 0]]) {
    assert.equal(wasm._emit(count, 0), issued);
  }
  assert.deepEqual(sizes, [32768, ...Array(8).fill(4104)]);
  assert.deepEqual(writes, [4080, 4096, 4096, ...Array(5).fill(16)]);
  assert.deepEqual(maps.map((m) => m.length), [4088, 4104, 4104, ...Array(5).fill(24)]);
  assert.deepEqual(resolves, [[0, 510], [512, 512], [1024, 512], ...[3, 4, 5, 6, 7].map((slot) => [512 * slot, 2])]);
  assert.equal(wasm._measured(7), -1);
  maps[0].ok();
  maps[1].fail();
  await setImmediate();
  assert.equal(wasm._emit(3, 0), 3);
  assert.equal(wasm._measured(8), 25500);
  assert.equal(wasm._measured(7), -1);
  assert.equal(wasm._emit(1, 0), 1);
  assert.deepEqual(resolves.slice(8), [[0, 6], [512, 2]]);
  wasm._drop();
  maps.slice(2).forEach((map, i) => i % 2 ? map.fail() : map.ok());
  await setImmediate();
  console.log('Unsupported, disabled, abandoned, unsealed, 255/256/257 passes, ring exhaustion, delayed and failed maps, read failure, ticket retention, slot reuse and teardown passed');
}

// Two submissions in a frame. The second reuses a slot with a lower number, and its result arrives first.
{
  const { wasm, control, maps } = await fresh();
  const arrive = async (map) => {
    maps[map].ok();
    await setImmediate();
  };
  wasm._start_clock();
  wasm._emit(1, 0);
  control.duration = 300000n;
  wasm._emit(1, 0);
  await arrive(0);
  control.duration = 500000n;
  wasm._emit(1, 3);
  await arrive(2);
  wasm._emit(0, 0);
  const early = wasm._measured(0);
  await arrive(1);
  wasm._emit(0, 0);
  console.log('Two submissions of 300 and 500 us in a frame, after the later one and after both (us, -1 absent)', [early, wasm._measured(1)]);
  assert.deepEqual([early, wasm._measured(1)], [-1, 800]);
  wasm._drop();
}
