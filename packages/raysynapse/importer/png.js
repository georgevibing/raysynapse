// pngjs without its streams.
import { Buffer } from './buffer.js';
import read from 'pngjs/lib/parser-sync.js';

// The importer hands pictures from step to step as PNG, and only it reads them. Packing a large one takes
// seconds, so this keeps the pixels as they are, in a chunk of its own behind the usual header.
const PIXELS = 0x72615750, START = 41;
function write({ width, height, data }) {
  const size = width * height * 4, out = new Uint8Array(START + size + 16), view = new DataView(out.buffer);
  [0x89504e47, 0x0d0a1a0a, 13, 0x49484452, width, height, 0x08060000].forEach((word, i) => view.setUint32(i * 4, word));
  view.setUint32(33, size);
  view.setUint32(37, PIXELS);
  out.set(data.subarray(0, size), START);
  view.setUint32(START + size + 8, 0x49454e44);
  return Buffer.from(out.buffer);
}
function own(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (bytes.length < START || view.getUint32(37) !== PIXELS) return null;
  const width = view.getUint32(16), height = view.getUint32(20), size = width * height * 4;
  return bytes.length < START + size ? null : { width, height, gamma: 0, data: Buffer.from(new Uint8Array(bytes.subarray(START, START + size)).buffer) };
}

export class PNG {
  constructor({ width, height }) {
    Object.assign(this, { width, height, gamma: 0, data: Buffer.alloc(width * height * 4) });
  }
  static sync = { read: (bytes, options) => own(bytes) ?? read(Buffer.from(bytes), options ?? {}), write };
}
export default { PNG };
