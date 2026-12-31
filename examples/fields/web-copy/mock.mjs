import assert from 'node:assert/strict';
import { setImmediate } from 'node:timers/promises';
import { pathToFileURL } from 'node:url';

const { default: start } = await import(pathToFileURL(process.argv[2]));
const failed = -3,
  invalid = -1,
  pending = 0,
  success = 1;
// Two records, and the receipt of their submission.
const bytes = 2 * 16;
const all = bytes + 4;
const maps = [];
let discard = false;

// Keep the shared owner of the field, the browser adapter and Emdawn callbacks. Emulate only
// the JavaScript device, including a queue independent of its command lists.
class Storage {
  constructor({ label, size, usage }) {
    this.label = label;
    this.size = size;
    this.data = new Uint8Array(size);
    this.mapped = false;
    this.returns = Boolean(usage & 1);
    if (this.returns) assert.equal(size, all);
    // As if earlier steps had written them.
    if (label === 'Field state') {
      assert.equal(size, 257 * 16);
      const source = new Float32Array(this.data.buffer);
      for (let i = 0; i < 257; i++) source[4 * i] = i;
    }
  }

  mapAsync(mode, offset, size) {
    assert.equal(mode, 1);
    assert.equal(offset, 0);
    assert.equal(size ?? all, all);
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

  destroy() {
    this.destroyed = true;
  }
}

const filters = [], checks = [];
for (const name of ['GPUValidationError', 'GPUOutOfMemoryError', 'GPUInternalError'])
  globalThis[name] = class extends Error {};
const device = {
  pushErrorScope(filter) { filters.push(filter); },
  popErrorScope() {
    const filter = filters.pop();
    return new Promise(resolve => checks.push({ filter, resolve }));
  },
  queue: {
    writeBuffer(dst, offset, data, start, size) {
      // Only the command list may touch a snapshot. The queue also writes when the browser drops that list.
      assert.equal(dst.returns, false);
      dst.data.set(data.subarray(start, start + size), offset);
    },
    submit(lists) {
      assert.equal(lists.length, 1);
      assert.deepEqual(lists[0].map(command => command.from), ['Field state', 'Field steps'], 'the records, then the receipt');
      if (!discard) for (const command of lists[0]) command.run();
    },
  },
  createBuffer: (desc) => new Storage(desc),
  createShaderModule: () => ({}),
  createBindGroupLayout: () => ({}),
  createPipelineLayout: () => ({}),
  createComputePipeline: () => ({}),
  createCommandEncoder() {
    const list = [];
    return {
      copyBufferToBuffer(src, offset, dst, start, size) {
        assert.equal(dst.returns, true);
        assert.equal(dst.mapped, false);
        assert.ok(!src.destroyed && !dst.destroyed);
        assert.deepEqual([offset, start, size], src.label === 'Field state' ? [255 * 16, 0, bytes] : [208, bytes, 4]);
        list.push({ from: src.label, run: () => dst.data.set(src.data.subarray(offset, offset + size), start) });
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
assert.equal(mod._checkSubmission(), success);
assert.equal(second.buffer.mapped, false, 'the check already took the records');
assert.equal(poll(2), success);
assert.deepEqual(second.buffer.reads, [[0, all]]);
assert.equal(poll(2), invalid);

// Reuse a successful slot. Its old records and receipt are still there when
// submit discards both commands but writeBuffer and mapAsync succeed.
const previous = second.buffer.data.slice();
assert.notDeepEqual(previous.slice(bytes), new Uint8Array(4), 'a new buffer holds no receipt');
discard = true;
const dropped = ask(2);
discard = false;
assert.equal(dropped.buffer, second.buffer);
assert.deepEqual(dropped.buffer.data, previous);
dropped.resolve();
await setImmediate();
assert.equal(poll(2), failed);
assert.deepEqual(dropped.buffer.reads, [[0, all]]);
assert.equal(dropped.buffer.mapped, false);
assert.equal(dropped.buffer.destroyed, true);
assert.equal(mod._checkSubmission(), failed, 'a dropped submission invalidates the field state');
assert.equal(poll(2), invalid);

const rejected = ask(2);
rejected.reject(new DOMException('injected map failure', 'OperationError'));
await setImmediate();
assert.equal(poll(2), failed);
const unreadable = ask(2);
assert.notEqual(unreadable.buffer, dropped.buffer);
unreadable.buffer.rejectOffset = 0;
unreadable.resolve();
await setImmediate();
assert.equal(poll(2), failed);
assert.deepEqual(unreadable.buffer.reads, [[0, all]]);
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
assert.equal(mod._checkSubmission(), success);
discard = true;
const unpolled = ask(4);
discard = false;
unpolled.resolve();
await setImmediate();
assert.equal(mod._checkSubmission(), failed, 'a new frame must see the rejected submission before polling');
assert.equal(mod._checkSubmission(), failed, 'failure persists until recreation');
assert.equal(poll(4), invalid);
mod._drop();
// Updates without snapshots must also observe asynchronous queue refusal.
for (const [i, ErrorType] of [GPUValidationError, GPUOutOfMemoryError, GPUInternalError].entries()) {
  assert.equal(mod._update(0), success);
  assert.equal(checks.length, 0);
  assert.equal(mod._update(2), failed);
  assert.equal(filters.length, 0);
  checks.splice(0).forEach(check => check.resolve(null));
  assert.equal(mod._update(1), success);
  assert.deepEqual(checks.map(check => check.filter), ['validation', 'out-of-memory', 'internal']);
  assert.equal(mod._checkSubmission(), success);
  checks.splice(0).forEach((check, idx) => check.resolve(idx === i ? new ErrorType('injected') : null));
  await setImmediate();
  assert.equal(mod._checkSubmission(), failed);
  assert.equal(mod._reportedReason(), 1);
  assert.equal(mod._update(1), success);
  mod._drop();
  assert.equal(mod._update(0), success);
  checks.splice(0).forEach(check => check.resolve(new ErrorType('old pipeline')));
  await setImmediate();
  assert.equal(mod._checkSubmission(), success);
  mod._drop();
}
// A view only finishes and submits commands, which WebGPU answers with validation errors alone.
assert.equal(mod._update(4), failed);
assert.equal(filters.length, 0, 'an abandoned view closes its scope');
checks.splice(0).forEach(check => check.resolve(null));
assert.equal(mod._update(3), success);
assert.deepEqual(checks.map(check => check.filter), ['validation']);
checks.splice(0)[0].resolve(new GPUValidationError('injected'));
await setImmediate();
assert.equal(mod._checkSubmission(), failed);
assert.equal(mod._reportedReason(), 1);
mod._drop();
console.log('PASS WebGPU field copy queue, discarded submission, mapping errors and teardown');
