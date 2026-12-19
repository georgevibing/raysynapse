const MAX_DIMENSION = 512;
const MAX_COLORS = 32;
const MAX_RECTS = 4096;

export function panelRuns(width, height, rgba) {
  if (!Number.isInteger(width) || width < 1 || width > MAX_DIMENSION) {
    throw new RangeError(`width must be an integer between 1 and ${MAX_DIMENSION}`);
  }
  if (!Number.isInteger(height) || height < 1 || height > MAX_DIMENSION) {
    throw new RangeError(`height must be an integer between 1 and ${MAX_DIMENSION}`);
  }
  if (!(rgba instanceof Uint8Array)) {
    throw new TypeError('rgba must be a Uint8Array');
  }
  const expectedLength = width * height * 4;
  if (rgba.length !== expectedLength) {
    throw new RangeError(`rgba length must be ${expectedLength}, got ${rgba.length}`);
  }
  for (let i = 3; i < expectedLength; i += 4) {
    if (rgba[i] !== 255) {
      throw new RangeError(`rgba alpha must be 255 at byte ${i}, got ${rgba[i]}`);
    }
  }

  // One open span per starting column. A span that missed even one row
  // cannot extend through that gap, even if its colour and width match.
  const groups = new Map();
  const spans = new Array(width);
  let count = 0;
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width;) {
      const start = x;
      let i = (y * width + x) * 4;
      const r = rgba[i], g = rgba[i + 1], b = rgba[i + 2];
      do {
        ++x;
        i += 4;
      } while (x < width && r === rgba[i] && g === rgba[i + 1] && b === rgba[i + 2]);

      const key = (r << 16) | (g << 8) | b;
      const old = spans[start];
      if (old?.key === key && old.rect[2] === x - start && old.rect[1] + old.rect[3] === y) {
        ++old.rect[3];
        continue;
      }
      if (!groups.has(key)) {
        if (groups.size === MAX_COLORS) throw new RangeError('Reduce the palette to 32 colours');
        groups.set(key, { rgb: [r, g, b], rects: [] });
      }
      if (++count > MAX_RECTS) throw new RangeError('Simplify the pattern to at most 4096 rectangles');
      const rect = [start, y, x - start, 1];
      groups.get(key).rects.push(rect);
      spans[start] = { key, rect };
    }
  }
  return [...groups.values()];
}
