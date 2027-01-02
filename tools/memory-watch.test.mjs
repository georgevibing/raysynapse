// Run the actual WebGPU bookkeeping with a fake device, without a browser or graphics work.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { runInNewContext } from 'node:vm';

function watch() {
  const header = readFileSync(new URL('../raysynapse/device/webgpu/watch.hpp', import.meta.url), 'utf8');
  const body = header.match(/EM_JS\(void, raysynapse_memory_watch, \(\), \{([\s\S]*?)\r?\n\}\);/)[1];
  class Resource { destroy() {} }
  const device = { createBuffer: () => new Resource(), createTexture: () => new Resource() };
  const pending = new Map();
  class Registry {
    register(resource, leave) { pending.set(resource, leave); }
    unregister(resource) { return pending.delete(resource); }
  }
  runInNewContext('(() => {' + body + '})()', { Module: { preinitializedWebGPUDevice: device }, FinalizationRegistry: Registry });
  return { device, pending, book: device.raysynapseMemory };
}

test('streaming unique labels retires the record and the finalizer at explicit destruction', () => {
  const { device, pending, book } = watch();
  const live = device.createBuffer({ label: 'live', size: 32, usage: 8 });
  for (let i = 0; i < 4096; ++i) {
    const next = device.createBuffer({ label: 'asset-' + i, size: 64, usage: 2 });
    next.destroy();
    next.destroy();
  }
  assert.equal(book.bytes, 32);
  assert.equal(book.peak, 96);
  assert.equal(book.names.size, 1);
  assert.equal(pending.size, 1);
  live.destroy();
  assert.equal(book.names.size, 0);
  assert.equal(pending.size, 0);
});

test('one live generation retains its peak, names can be reused after finalization', () => {
  const { device, pending, book } = watch();
  const make = width => device.createTexture({ label: 'page', size: [width, 8], format: 'rgba8unorm' });
  const a = make(8), b = make(4);
  const old = pending.get(a);
  a.destroy();
  assert.equal(book.names.get('0page').peak, 384);
  pending.get(b)();
  assert.equal(book.bytes, 0);
  const c = make(2);
  old();
  assert.equal(book.names.get('0page').peak, 64);
  assert.equal(book.bytes, 64);
  assert.equal(book.peak, 384);
  c.destroy();
});
