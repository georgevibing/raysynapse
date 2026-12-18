const MAX_LIMIT = 1024;
const MAX_FRAMES = 3600;
// Keep even a full run of white vs black exactly representable.
const MAX_PIXELS = Math.floor(Number.MAX_SAFE_INTEGER / (MAX_FRAMES * 3 * 255 * 255));

export function createComparison(width, height, limit = 8) {
  if (!Number.isSafeInteger(width) || width < 1 || !Number.isSafeInteger(height) || height < 1)
    throw new RangeError('Width and height must be positive safe integers');
  const pixels = width * height;
  if (pixels > MAX_PIXELS)
    throw new RangeError(`Frame pixel count must not exceed ${MAX_PIXELS}`);
  const bytes = pixels * 4;
  if (!Number.isInteger(limit) || limit < 1 || limit > MAX_LIMIT)
    throw new RangeError(`Worst-frame limit must be an integer in 1..${MAX_LIMIT}`);

  let frames = 0, peak = 0, sumSq = 0, over2 = 0, over64 = 0;
  const worst = [];

  function push(tick, a, b) {
    if (frames >= MAX_FRAMES)
      throw new RangeError(`Cannot compare more than ${MAX_FRAMES} frames`);
    if (tick !== frames)
      throw new RangeError(`Expected consecutive integer tick ${frames}, got ${String(tick)}`);
    if (!(a instanceof Uint8Array) || !(b instanceof Uint8Array))
      throw new TypeError('Frame buffers must be Uint8Array');
    if (a.length !== bytes || b.length !== bytes)
      throw new RangeError(`Expected RGBA8 buffers of ${bytes} bytes, got ${a.length} and ${b.length}`);

    let framePeak = 0, peakIndex = -1, frameSq = 0, frameOver2 = 0, frameOver64 = 0;
    for (let p = 0, i = 0; p < pixels; p++, i += 4) {
      const dr = Math.abs(a[i] - b[i]);
      const dg = Math.abs(a[i + 1] - b[i + 1]);
      const db = Math.abs(a[i + 2] - b[i + 2]);
      frameSq += dr * dr + dg * dg + db * db;
      const d = Math.max(dr, dg, db);
      if (d > 2) {
        frameOver2++;
        if (d > 64) frameOver64++;
      }
      if (d > framePeak) {
        framePeak = d;
        peakIndex = p;
      }
    }

    sumSq += frameSq;
    over2 += frameOver2;
    over64 += frameOver64;
    if (framePeak > peak) peak = framePeak;
    if (framePeak > 0 && (worst.length < limit || framePeak > worst[worst.length - 1].peak)) {
      const o = peakIndex * 4;
      const x = peakIndex % width;
      const y = (peakIndex - x) / width;
      const entry = {
        tick: frames, x, y, peak: framePeak,
        a: [a[o], a[o + 1], a[o + 2]],
        b: [b[o], b[o + 1], b[o + 2]],
      };
      let pos = worst.length;
      while (pos > 0 && entry.peak > worst[pos - 1].peak) pos--;
      worst.splice(pos, 0, entry);
      if (worst.length > limit) worst.pop();
    }
    frames++;
  }

  function report() {
    if (frames === 0) throw new RangeError('Cannot report before pushing at least one frame');
    return {
      width,
      height,
      frames,
      peak,
      rms: Math.sqrt(sumSq / (frames * pixels * 3)),
      over2,
      over64,
      worst: structuredClone(worst),
    };
  }

  return { push, report };
}
