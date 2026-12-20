import assert from 'node:assert/strict';
import { setImmediate } from 'node:timers/promises';
import { pathToFileURL } from 'node:url';

const { default: start } = await import(pathToFileURL(process.argv[2]));
const failed = -3,
  invalid = -1,
  pending = 0,
  success = 1;
const bytes = 2 * 16;
const maps = [];
let discard = false;

// Keep the production C++ slot manager and Emdawn callbacks. Emulate only
// the JavaScript device, including a queue independent of its command lists.
class Storage {
  constructor({ size, usage }) {
    this.size = size;
    this.data = new Uint8Array(size);
    this.mapped = false;
    if (usage & 1) {
      assert.equal(size, 257 * 16 + 8);
    } else {
      const source = new Float32Array(this.data.buffer);
      for (let i = 0; i < 257; i++) source[4 * i] = i;
    }
  }

  mapAsync(mode, offset, size) {
    assert.equal(mode, 1);
    assert.equal(offset, 0);
    assert.equal(size, bytes + 8);
    assert.equal(this.mapped, false);
    this.mapped = true;
    this.reads = [];
    return new Promise((resolve, reject) => maps.push({ buffer: this, resolve, reject }));
  }

  getMappedRange(offset, size) {
    this.reads.push([offset, size]);
    if (!this.mapped || offset === this.rejectOffset) throw new Error('injected read failure');
    return this.data.buffer.slice(offset, offset + size);
  }

  unmap() {
    assert.equal(this.mapped, true);
    this.mapped = false;
  }
}

const device = {
  queue: {
    writeBuffer(dst, offset, data, start, size) {
      assert.equal(dst.mapped, false);
      assert.equal(offset, bytes);
      assert.equal(size, 4);
      dst.data.set(data.subarray(start, start + size), offset);
      assert.equal(new Uint32Array(dst.data.buffer, bytes, 1)[0], 1);
    },
    submit(lists) {
      assert.equal(lists.length, 1);
      assert.equal(lists[0].length, 2);
      if (!discard) for (const command of lists[0]) command();
    },
  },
  createBuffer: (desc) => new Storage(desc),
  createCommandEncoder() {
    const list = [];
    return {
      copyBufferToBuffer(src, offset, dst, start, size) {
        assert.deepEqual([offset, start, size], [255 * 16, 0, bytes]);
        list.push(() => dst.data.set(src.data.subarray(offset, offset + size), start));
      },
      clearBuffer(dst, offset, size) {
        assert.deepEqual([offset, size], [bytes, 4]);
        list.push(() => dst.data.fill(0, offset, offset + size));
      },
      finish: () => list,
    };
  },
};

const mod = await start({ preinitializedWebGPUDevice: device });
const poll = (tag, count = 2) => mod._pollCopy(tag, count);
function ask(tag) {
  const before = maps.length;
  assert.equal(mod._ask(tag), success);
  assert.equal(maps.length, before + 1);
  assert.equal(poll(tag), pending);
  return maps.at(-1);
}

const first = ask(1);
const second = ask(2);
const third = ask(3);
assert.equal(mod._ask(2), invalid);
assert.equal(mod._ask(4), invalid);
assert.equal(poll(2, 1), invalid);
second.resolve();
await setImmediate();
assert.equal(poll(2), success);
assert.deepEqual(second.buffer.reads, [
  [bytes, 4],
  [0, bytes],
]);
assert.equal(poll(2), invalid);

// Reuse a successful slot. Its old payload is still valid-looking when
// submit discards both commands but writeBuffer and mapAsync succeed.
const previous = second.buffer.data.slice(0, bytes);
discard = true;
const dropped = ask(2);
discard = false;
assert.equal(dropped.buffer, second.buffer);
assert.deepEqual(dropped.buffer.data.slice(0, bytes), previous);
assert.equal(dropped.buffer.data[bytes], 1);
dropped.resolve();
await setImmediate();
assert.equal(poll(2), failed);
assert.deepEqual(dropped.buffer.reads, [[bytes, 4]]);
assert.equal(dropped.buffer.mapped, false);
assert.equal(poll(2), invalid);

const rejected = ask(2);
rejected.reject(new DOMException('injected map failure', 'OperationError'));
await setImmediate();
assert.equal(poll(2), failed);
const unreadable = ask(2);
unreadable.buffer.rejectOffset = bytes;
unreadable.resolve();
await setImmediate();
assert.equal(poll(2), failed);
assert.deepEqual(unreadable.buffer.reads, [[bytes, 4]]);
assert.equal(unreadable.buffer.mapped, false);
first.buffer.rejectOffset = 0;
first.resolve();
await setImmediate();
assert.equal(poll(1), failed);
assert.equal(first.buffer.mapped, false);

// The old completion must never mark a replacement's same tag ready.
mod._drop();
const replacement = ask(3);
third.resolve();
await setImmediate();
assert.equal(poll(3), pending);
replacement.resolve();
await setImmediate();
assert.equal(poll(3), success);
mod._drop();
console.log('PASS WebGPU field copy queue, discarded submission, mapping errors and teardown');
