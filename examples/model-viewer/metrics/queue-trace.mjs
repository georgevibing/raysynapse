// Instrument only the timing player's queue instance. Elapsed JS call time and
// requested source bytes are not GPU duration or a guarantee of accepted writes.
const traced = new WeakSet();
const abByteLength = Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, 'byteLength')?.get;
const sabByteLength = typeof SharedArrayBuffer === 'function'
  ? Object.getOwnPropertyDescriptor(SharedArrayBuffer.prototype, 'byteLength')?.get
  : null;

function inheritedEnum(obj, key) {
  for (let p = Object.getPrototypeOf(obj); p; p = Object.getPrototypeOf(p)) {
    const desc = Object.getOwnPropertyDescriptor(p, key);
    if (desc) return Boolean(desc.enumerable);
  }
  return true;
}

function install(obj, key, own, fn) {
  const desc = own && 'value' in own
    ? { ...own, value: fn }
    : { value: fn, writable: true, enumerable: own ? own.enumerable : inheritedEnum(obj, key), configurable: true };
  Object.defineProperty(obj, key, desc);
}

const revert = (obj, key, own) => (own ? Object.defineProperty(obj, key, own) : delete obj[key]);

function classifyWriteBytes(data, dataOffset, size) {
  if (!data || typeof data !== 'object') return 'unsupported-data';
  let unit = 1, total = -1;
  try {
    if (ArrayBuffer.isView(data)) {
      if (data.buffer?.detached === true) return 'unsupported-data';
      if (typeof data.BYTES_PER_ELEMENT === 'number') unit = data.BYTES_PER_ELEMENT;
      const byteLength = data.byteLength;
      if (!Number.isSafeInteger(byteLength) || byteLength < 0 || !Number.isInteger(unit) || unit <= 0 || byteLength % unit !== 0) {
        return 'unsupported-data';
      }
      total = byteLength / unit;
    } else if (data instanceof ArrayBuffer) {
      if (data.detached === true) return 'unsupported-data';
      total = data.byteLength;
    } else if (typeof SharedArrayBuffer === 'function' && data instanceof SharedArrayBuffer) {
      total = data.byteLength;
    } else {
      if (abByteLength) {
        try {
          const byteLength = abByteLength.call(data);
          if (data.detached === true) return 'unsupported-data';
          total = byteLength;
        } catch {}
      }
      if (total < 0 && sabByteLength) {
        try { total = sabByteLength.call(data); } catch {}
      }
    }
  } catch {
    return 'unsupported-data';
  }
  if (total < 0 || !Number.isSafeInteger(total)) return 'unsupported-data';
  const offset = dataOffset === undefined ? 0 : dataOffset;
  if (typeof offset !== 'number' || !Number.isSafeInteger(offset) || offset < 0) return 'invalid-offset';
  if (offset > total) return 'out-of-bounds';
  const count = size === undefined ? total - offset : size;
  if (typeof count !== 'number' || !Number.isSafeInteger(count) || count < 0) return 'invalid-size';
  if (count > total - offset) return 'out-of-bounds';
  const bytes = count * unit;
  return bytes % 4 ? 'unaligned-size' : bytes;
}

export function traceQueue(queue, now = () => performance.now()) {
  if (!queue || typeof queue !== 'object') throw new TypeError('Expected a GPUQueue object');
  if (typeof now !== 'function') throw new TypeError('Expected a clock function');
  if (traced.has(queue)) throw new Error('Queue is already traced');
  const ownWrite = Object.getOwnPropertyDescriptor(queue, 'writeBuffer');
  const ownSubmit = Object.getOwnPropertyDescriptor(queue, 'submit');
  const origWrite = queue.writeBuffer, origSubmit = queue.submit;
  if (typeof origWrite !== 'function' || typeof origSubmit !== 'function') {
    throw new TypeError('Queue must provide writeBuffer and submit methods');
  }
  let active = false, restored = false, installedWrite = false;
  let writeCalls = 0, writeBytes = 0, writeInvalidCalls = 0, writeMs = 0, submitCalls = 0, submitMs = 0;
  let writeInvalidReasons = null;

  function wrappedWrite() {
    if (!active) return origWrite.apply(this, arguments);
    const t0 = now();
    try { return origWrite.apply(this, arguments); } finally {
      writeMs += now() - t0;
      writeCalls++;
      const measured = classifyWriteBytes(arguments[2], arguments[3], arguments[4]);
      if (typeof measured === 'number') {
        writeBytes += measured;
      } else {
        writeInvalidCalls++;
        (writeInvalidReasons ??= new Set()).add(measured);
      }
    }
  }
  function wrappedSubmit() {
    if (!active) return origSubmit.apply(this, arguments);
    const t0 = now();
    try { return origSubmit.apply(this, arguments); } finally {
      submitMs += now() - t0;
      submitCalls++;
    }
  }
  try {
    install(queue, 'writeBuffer', ownWrite, wrappedWrite);
    installedWrite = true;
    install(queue, 'submit', ownSubmit, wrappedSubmit);
  } catch (err) {
    if (installedWrite) revert(queue, 'writeBuffer', ownWrite);
    throw err;
  }
  traced.add(queue);

  return {
    begin() {
      if (restored) throw new Error('Queue trace has been restored');
      if (active) throw new Error('Queue trace is already active');
      writeCalls = writeBytes = writeInvalidCalls = writeMs = submitCalls = submitMs = 0;
      writeInvalidReasons = null;
      active = true;
    },
    end() {
      if (!active) throw new Error('Queue trace is not active');
      active = false;
      const result = {
        writeCalls,
        writeBytes: writeInvalidCalls ? null : writeBytes,
        writeInvalidCalls,
        writeMs,
        submitCalls,
        submitMs,
      };
      if (writeInvalidCalls) result.writeInvalidReasons = [...writeInvalidReasons];
      return result;
    },
    restore() {
      if (restored) return;
      active = false;
      restored = true;
      traced.delete(queue);
      let firstErr;
      try { revert(queue, 'submit', ownSubmit); } catch (err) { firstErr = err; }
      try { revert(queue, 'writeBuffer', ownWrite); } catch (err) { firstErr ??= err; }
      if (firstErr) throw firstErr;
    },
  };
}
