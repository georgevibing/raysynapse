// Read <folder>/<name>.f32, linear RGB, or <name>.png as a player would see it: codes of 255 after
// the display curve that every renderer of a comparison shares, x / (1 + x) in sRGB.
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const display = (x) => { const y = Math.max(0, x) / (1 + Math.max(0, x)); return 255 * (y <= 0.0031308 ? 12.92 * y : 1.055 * y ** (1 / 2.4) - 0.055); };
export function picture(folder, name, width, height) {
  const raw = join(folder, `${name}.f32`), size = width * height * 3;
  if (existsSync(raw)) { const b = readFileSync(raw); return Float32Array.from(new Float32Array(b.buffer, b.byteOffset, size), display); }
  const { data } = PNG.sync.read(readFileSync(join(folder, `${name}.png`)));
  return Float32Array.from({ length: size }, (_, i) => data[Math.floor(i / 3) * 4 + (i % 3)]);
}
