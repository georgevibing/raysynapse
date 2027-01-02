// The few parts of Node that the importer of the engine uses, for a browser. bundle.mjs puts them
// in place of the real ones, so raysynapse/animation/model.mjs runs here unchanged.
// Files live in memory for the length of one import.
import { Buffer } from './buffer.js';
import { unzlibSync, zlibSync } from 'fflate';

const files = new Map(), open = [];
const missing = (path) => Object.assign(Error(`ENOENT: no such file, open '${path}'`), { code: 'ENOENT' });

// node:fs
export const existsSync = (path) => files.has(path);
export const mkdirSync = () => {};
export const rmSync = (path) => { for (const name of [...files.keys()]) if (name === path || name.startsWith(path + '/')) files.delete(name); };
export const mkdtempSync = (path) => path + 'work';
export const readdirSync = () => [];
export const statSync = (path, { throwIfNoEntry = true } = {}) => {
  if (files.has(path)) return { dev: 0n, ino: BigInt([...files.keys()].indexOf(path)), size: files.get(path).length };
  if (throwIfNoEntry) throw missing(path);
};
export const readFileSync = (path, encoding) => {
  const bytes = files.get(path);
  if (!bytes) throw missing(path);
  return encoding ? new TextDecoder().decode(bytes) : bytes;
};
export const writeFileSync = (path, bytes) => void files.set(path, bytes);
export const renameSync = (from, to) => {
  files.set(to, readFileSync(from));
  files.delete(from);
};
export const openSync = (path) => open.push({ path, bytes: new Uint8Array(1 << 20), size: 0 }) - 1;
export function writeSync(fd, view, offset = 0, length = view.byteLength - offset, position = null) {
  const file = open[fd], at = position ?? file.size, end = at + length;
  if (end > file.bytes.length) {
    const more = new Uint8Array(Math.max(end, file.bytes.length * 2));
    more.set(file.bytes.subarray(0, file.size));
    file.bytes = more;
  }
  file.bytes.set(new Uint8Array(view.buffer, view.byteOffset + offset, length), at);
  file.size = Math.max(file.size, end);
  return length;
}
export function closeSync(fd) {
  const { path, bytes, size } = open[fd];
  files.set(path, bytes.subarray(0, size));
  open[fd] = null;
}

// node:path
export const sep = '/';
export const basename = (path, end = '') => {
  const name = path.split('/').at(-1);
  return end && name.endsWith(end) ? name.slice(0, -end.length) : name;
};
export const dirname = (path) => path.split('/').slice(0, -1).join('/') || '.';
export const extname = (path) => basename(path).match(/.(\.[^.]*)$/)?.[1] ?? '';
export const join = (...parts) => parts.join('/');
export const resolve = join;

// node:os, node:url and node:util
export const tmpdir = () => 'tmp';
export const endianness = () => 'LE';
export const pathToFileURL = (path) => new URL('file:///' + path);
export const fileURLToPath = (url) => new URL(url).pathname;
export const inherits = () => {};
// Only the command line uses these.
const absent = (name) => () => { throw Error(`${name} is not available in the browser`); };
export const createRequire = absent('createRequire'), compileFunction = absent('compileFunction');

// node:crypto. SHA-256 (FIPS 180-4), which tells equal textures. The one of the browser cannot answer at once.
const roots = (power, count) => {
  const out = [];
  for (let n = 2; out.length < count; ++n) if (!Array.from({ length: n - 2 }, (_, i) => i + 2).some((d) => n % d === 0)) out.push(((n ** power % 1) * 2 ** 32) | 0);
  return out;
};
const K = Int32Array.from(roots(1 / 3, 64)), start = roots(1 / 2, 8);
export function createHash() {
  const state = Int32Array.from(start), w = new Int32Array(64), rest = new Uint8Array(64);
  let held = 0, total = 0;
  const block = (b, at) => {
    for (let i = 0; i < 16; ++i) w[i] = (b[at + 4 * i] << 24) | (b[at + 4 * i + 1] << 16) | (b[at + 4 * i + 2] << 8) | b[at + 4 * i + 3];
    for (let i = 16; i < 64; ++i) {
      const x = w[i - 15], y = w[i - 2];
      w[i] = (w[i - 16] + w[i - 7] + (((x >>> 7) | (x << 25)) ^ ((x >>> 18) | (x << 14)) ^ (x >>> 3)) + (((y >>> 17) | (y << 15)) ^ ((y >>> 19) | (y << 13)) ^ (y >>> 10))) | 0;
    }
    let [a, c, d, e, f, g, h, j] = state;
    for (let i = 0; i < 64; ++i) {
      const one = (j + (((f >>> 6) | (f << 26)) ^ ((f >>> 11) | (f << 21)) ^ ((f >>> 25) | (f << 7))) + ((f & g) ^ (~f & h)) + K[i] + w[i]) | 0;
      const two = ((((a >>> 2) | (a << 30)) ^ ((a >>> 13) | (a << 19)) ^ ((a >>> 22) | (a << 10))) + ((a & c) ^ (a & d) ^ (c & d))) | 0;
      [j, h, g, f, e, d, c, a] = [h, g, f, (e + one) | 0, d, c, a, (one + two) | 0];
    }
    [a, c, d, e, f, g, h, j].forEach((n, i) => { state[i] = (state[i] + n) | 0; });
  };
  const hash = {
    update(data) {
      const bytes = typeof data === 'string' ? new TextEncoder().encode(data) : new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
      let at = 0;
      total += bytes.length;
      if (held) {
        at = Math.min(64 - held, bytes.length);
        rest.set(bytes.subarray(0, at), held);
        held += at;
        if (held < 64) return hash;
        block(rest, 0);
      }
      for (; at + 64 <= bytes.length; at += 64) block(bytes, at);
      rest.set(bytes.subarray(at));
      held = bytes.length - at;
      return hash;
    },
    digest() {
      const bits = total * 8, end = new Uint8Array(held < 56 ? 64 - held : 128 - held), view = new DataView(end.buffer);
      end[0] = 0x80;
      view.setUint32(end.length - 8, Math.floor(bits / 2 ** 32));
      view.setUint32(end.length - 4, bits >>> 0);
      hash.update(end);
      return Array.from(state, (n) => (n >>> 0).toString(16).padStart(8, '0')).join('');
    },
  };
  return hash;
}

// node:assert
const same = (a, b) => Object.is(a, b) || (a && b && typeof a === 'object' && JSON.stringify(a) === JSON.stringify(b));
export function assert(value, message) {
  if (!value) throw message instanceof Error ? message : Error(message ?? 'The file holds data that the importer cannot use');
}
assert.ok = assert;
assert.equal = assert.strictEqual = (a, b, message) => assert(Object.is(a, b), message ?? `Expected ${b}, not ${a}`);
assert.deepEqual = assert.deepStrictEqual = (a, b, message) => assert(same(a, b), message);
export const ok = assert;

// node:zlib as pngjs calls it
const view = (bytes) => Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength);
export const inflateSync = (bytes) => view(unzlibSync(bytes));
// A picture written here is read again at once. Level 0 stores it without compression.
export const deflateSync = (bytes) => view(zlibSync(bytes, { level: 0 }));

export const process = { argv: [], env: {}, pid: 1, versions: {}, platform: 'browser' };
export { Buffer, files };
export default assert;
