// The parts of Node's Buffer that pngjs and the importer of the engine call. The npm package that
// stands for all of it is ten times as long.
const text = { utf8: (value) => new TextEncoder().encode(value), latin1: (value) => Uint8Array.from(value, (letter) => letter.charCodeAt(0)) };
text.ascii = text.latin1;
const known = (table, encoding) => table[encoding] ?? (() => { throw Error(`Buffer has no ${encoding} in the browser`); });

export class Buffer extends Uint8Array {
  static from(value, start, length) {
    if (typeof value === 'string') return Buffer.from(known(text, start ?? 'utf8')(value).buffer);
    if (value instanceof ArrayBuffer) return new Buffer(value, start, length);
    return new Buffer(value); // Copies, as Node does.
  }
  static alloc(size) { return new Buffer(size); }
  static allocUnsafe(size) { return new Buffer(size); }
  static isBuffer(value) { return value instanceof Buffer; }
  static byteLength(value) { return Buffer.from(value).length; }
  static concat(list, size = list.reduce((sum, part) => sum + part.length, 0)) {
    const out = new Buffer(size);
    let at = 0;
    for (const part of list) {
      const rest = part.subarray(0, size - at);
      out.set(rest, at);
      at += rest.length;
    }
    return out;
  }
  get #view() { return new DataView(this.buffer, this.byteOffset, this.byteLength); }
  readUInt16BE(at = 0) { return this.#view.getUint16(at); }
  readUInt32BE(at = 0) { return this.#view.getUint32(at); }
  readInt32BE(at = 0) { return this.#view.getInt32(at); }
  writeUInt32LE(value, at = 0) { this.#view.setUint32(at, value, true); return at + 4; }
  writeInt32LE(value, at = 0) { this.#view.setInt32(at, value, true); return at + 4; }
  writeFloatLE(value, at = 0) { this.#view.setFloat32(at, value, true); return at + 4; }
  writeDoubleLE(value, at = 0) { this.#view.setFloat64(at, value, true); return at + 8; }
  copy(target, at = 0, start = 0, end = this.length) {
    const part = this.subarray(start, Math.min(end, start + target.length - at));
    target.set(part, at);
    return part.length;
  }
  slice(start, end) { return this.subarray(start, end); } // A view, unlike that of a plain array.
  toString(encoding = 'utf8', start = 0, end = this.length) {
    const part = this.subarray(start, end);
    return known({ utf8: () => new TextDecoder().decode(part), latin1: () => Array.from(part, (byte) => String.fromCharCode(byte)).join('') }, encoding)();
  }
}
