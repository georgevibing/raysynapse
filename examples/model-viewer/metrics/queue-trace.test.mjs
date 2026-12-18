import test from 'node:test';
import assert from 'node:assert/strict';
import { runInNewContext } from 'node:vm';
import { traceQueue } from './queue-trace.mjs';

class Queue {
  clock = 0;
  writeBuffer(...args) { this.clock += .5; return args; }
  submit(value) { this.clock += 2; return value; }
}

test('count only the draw and restore existing timing hooks', () => {
  const q = new Queue();
  let submissions = 0, reads = 0;
  const submit = q.submit.bind(q);
  q.submit = value => { submissions++; return submit(value); };
  const saved = Object.getOwnPropertyDescriptor(q, 'submit');
  const trace = traceQueue(q, () => { reads++; return q.clock; });
  q.writeBuffer(null, 0, new Uint8Array(8));
  assert.equal(reads, 0);
  trace.begin();
  const args = ['vertex', 4, new Float32Array(16), 2, 4];
  assert.deepEqual(q.writeBuffer(...args), args);
  assert.equal(q.submit('draw'), 'draw');
  assert.equal(submissions, 1);
  assert.deepEqual(trace.end(), { writeCalls: 1, writeBytes: 16, writeInvalidCalls: 0,
    writeMs: .5, submitCalls: 1, submitMs: 2 });
  trace.restore();
  trace.restore();
  assert.equal(Object.hasOwn(q, 'writeBuffer'), false);
  assert.deepEqual(Object.getOwnPropertyDescriptor(q, 'submit'), saved);
  assert.throws(() => trace.begin(), /restored/);
});

test('measure elements for typed arrays and bytes for buffer sources', () => {
  const q = new Queue(), trace = traceQueue(q);
  const bytes = new ArrayBuffer(48);
  for (const [source, offset, size, expected] of [
    [new Uint16Array(bytes, 16, 10), 2, undefined, 16], [new DataView(bytes, 8, 24), 4, 8, 8],
    [new BigUint64Array(bytes), 1, 2, 16], [bytes, 4, undefined, 44],
    [runInNewContext('new ArrayBuffer(32)'), 8, 16, 16], [new SharedArrayBuffer(8), 0, 8, 8],
  ]) {
    trace.begin();
    q.writeBuffer(null, 0, source, offset, size);
    assert.equal(trace.end().writeBytes, expected);
  }
  trace.restore();
});

test('do not publish partial byte totals for invalid writes', () => {
  const q = new Queue(), trace = traceQueue(q);
  const a = new Uint16Array(8);
  const detached = new ArrayBuffer(8);
  structuredClone(detached, { transfer: [detached] });
  for (const args of [[a, -1], [a, 1.5], [a, 6, 4], [a, 0, 3], [a, 0, NaN],
    [a, Infinity], [detached], [null], [{ byteLength: 4 }]]) {
    trace.begin();
    q.writeBuffer(null, 0, a);
    q.writeBuffer(null, 0, ...args);
    const r = trace.end();
    assert.equal(r.writeCalls, 2);
    assert.equal(r.writeInvalidCalls, 1);
    assert.equal(r.writeBytes, null);
  }
  trace.restore();
});

test('preserve failures and reject overlapping traces', () => {
  const q = new Queue(), failure = Error('write rejected');
  Object.defineProperty(q, 'writeBuffer', { value() { throw failure; }, configurable: true });
  const saved = Object.getOwnPropertyDescriptor(q, 'writeBuffer');
  const trace = traceQueue(q);
  assert.throws(() => traceQueue(q), /already/);
  assert.throws(() => trace.end(), /not active/);
  trace.begin();
  assert.throws(() => trace.begin(), /active/);
  assert.throws(() => q.writeBuffer(null, 0, null), e => e === failure);
  assert.equal(trace.end().writeInvalidCalls, 1);
  trace.restore();
  assert.deepEqual(Object.getOwnPropertyDescriptor(q, 'writeBuffer'), saved);
  Object.defineProperty(q, 'submit', { value: q.submit });
  assert.throws(() => traceQueue(q), TypeError);
  assert.deepEqual(Object.getOwnPropertyDescriptor(q, 'writeBuffer'), saved);
});
