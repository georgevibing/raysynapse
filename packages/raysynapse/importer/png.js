// pngjs without its streams.
import { Buffer } from 'buffer';
import read from 'pngjs/lib/parser-sync.js';
import write from 'pngjs/lib/packer-sync.js';

export class PNG {
  constructor({ width, height }) {
    Object.assign(this, { width, height, gamma: 0, data: Buffer.alloc(width * height * 4) });
  }
  static sync = { read: (bytes, options) => read(Buffer.from(bytes), options ?? {}), write: (png, options) => write(png, options) };
}
export default { PNG };
