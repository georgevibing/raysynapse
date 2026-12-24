// The few parts of Node that the importer of the engine uses, for a browser. bundle.mjs puts them
// in place of the real ones, so engine/animation/model.mjs runs here unchanged.
// Files live in memory for the length of one import.
import { Buffer } from './buffer.js';
import { unzlibSync, zlibSync } from 'fflate';

const files = new Map(), open = [];
const missing = (path) => Object.assign(Error(`ENOENT: no such file, open '${path}'`), { code: 'ENOENT' });

// node:fs
export const existsSync = (path) => files.has(path);
export const mkdirSync = () => {};
export const rmSync = (path) => void files.delete(path);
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
export const endianness = () => 'LE';
export const pathToFileURL = (path) => new URL('file:///' + path);
export const fileURLToPath = (url) => new URL(url).pathname;
export const inherits = () => {};
// Only the command line and the texture cache use these.
const absent = (name) => () => { throw Error(`${name} is not in the browser`); };
export const createHash = absent('createHash'), createRequire = absent('createRequire'), compileFunction = absent('compileFunction');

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
