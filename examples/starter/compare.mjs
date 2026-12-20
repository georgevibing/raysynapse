// SPDX-License-Identifier: MIT
// Compare two PNG images: size, differing pixel count/percentage, mean/max RGBA channel difference,
// bounding box of differences and optional highlighted diff PNG. Zero external dependencies.
// Supports 8-bit and 16-bit non-interlaced grayscale, RGB, palette (PLTE+tRNS), gray+alpha and RGBA PNGs.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { crc32, deflateSync, inflateSync } from 'node:zlib';
import { makeProblem } from './errors.mjs';

const PNG_SIG = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);

function paeth(a, b, c) {
  const p = a + b - c;
  const pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c);
  return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

// Decode a non-interlaced PNG (8-bit or 16-bit; grayscale, RGB, palette, gray+alpha, RGBA) to 8-bit RGBA.
export function decodePng(buffer) {
  if (!Buffer.isBuffer(buffer)) buffer = Buffer.from(buffer);
  if (buffer.length < 33 || !buffer.subarray(0, 8).equals(PNG_SIG))
    throw Error('Not a valid PNG file (missing PNG signature).');
  let width = 0, height = 0, depth = 0, colorType = 0, interlace = 0, sawIhdr = false;
  let palette = null, trns = null;
  const idat = [];
  for (let at = 8; at + 12 <= buffer.length;) {
    const length = buffer.readUInt32BE(at);
    const type = buffer.toString('latin1', at + 4, at + 8);
    const dataStart = at + 8, dataEnd = dataStart + length;
    if (dataEnd + 4 > buffer.length) throw Error('Truncated PNG chunk.');
    const chunk = buffer.subarray(dataStart, dataEnd);
    if (type === 'IHDR') {
      if (length !== 13) throw Error('Invalid PNG IHDR chunk.');
      width = chunk.readUInt32BE(0);
      height = chunk.readUInt32BE(4);
      depth = chunk[8];
      colorType = chunk[9];
      const compression = chunk[10], filter = chunk[11];
      interlace = chunk[12];
      if (!width || !height) throw Error('PNG image has zero dimensions.');
      if (compression !== 0 || filter !== 0) throw Error('Unsupported PNG compression or filter method.');
      sawIhdr = true;
    } else if (type === 'PLTE') {
      palette = chunk;
    } else if (type === 'tRNS') {
      trns = chunk;
    } else if (type === 'IDAT') {
      idat.push(chunk);
    } else if (type === 'IEND') {
      break;
    }
    at = dataEnd + 4;
  }
  if (!sawIhdr || !idat.length) throw Error('PNG is missing IHDR or IDAT data.');
  if (interlace !== 0) throw Error('Interlaced PNGs are not supported. Convert to a non-interlaced 8-bit RGBA PNG.');
  const validColor = [0, 2, 3, 4, 6].includes(colorType);
  const validDepth = colorType === 3 ? [1, 2, 4, 8].includes(depth) : [8, 16].includes(depth);
  if (!validColor || !validDepth)
    throw Error(`Unsupported PNG format (depth=${depth}, colorType=${colorType}). Convert to 8-bit RGBA PNG.`);
  if (colorType === 3 && (!palette || palette.length < 3))
    throw Error('Palette PNG is missing a valid PLTE chunk.');

  const channels = colorType === 0 || colorType === 3 ? 1 : colorType === 2 ? 3 : colorType === 4 ? 2 : 4;
  const bitsPerPixel = channels * depth;
  const bpp = Math.max(1, bitsPerPixel >> 3);
  const stride = Math.ceil((width * bitsPerPixel) / 8);
  const raw = inflateSync(Buffer.concat(idat));
  if (raw.length < height * (stride + 1)) throw Error('Truncated PNG image data.');
  const prev = new Uint8Array(stride);
  const curr = new Uint8Array(stride);
  const rgba = new Uint8Array(width * height * 4);

  for (let y = 0; y < height; ++y) {
    const rowStart = y * (stride + 1);
    const filter = raw[rowStart];
    for (let i = 0; i < stride; ++i) {
      const x = raw[rowStart + 1 + i];
      const a = i >= bpp ? curr[i - bpp] : 0;
      const b = prev[i];
      const c = i >= bpp ? prev[i - bpp] : 0;
      let val;
      if (filter === 0) val = x;
      else if (filter === 1) val = (x + a) & 255;
      else if (filter === 2) val = (x + b) & 255;
      else if (filter === 3) val = (x + ((a + b) >> 1)) & 255;
      else if (filter === 4) val = (x + paeth(a, b, c)) & 255;
      else throw Error(`Unknown PNG scanline filter ${filter}.`);
      curr[i] = val;
    }
    prev.set(curr);
    const outRow = y * width * 4;
    if (colorType === 3) {
      const mask = (1 << depth) - 1;
      for (let x = 0; x < width; ++x) {
        const bitOffset = x * depth;
        const byte = curr[bitOffset >> 3];
        const shift = 8 - depth - (bitOffset & 7);
        const idx = (byte >> shift) & mask;
        const p = idx * 3;
        const d = outRow + x * 4;
        rgba[d] = palette[p] ?? 0;
        rgba[d + 1] = palette[p + 1] ?? 0;
        rgba[d + 2] = palette[p + 2] ?? 0;
        rgba[d + 3] = trns && idx < trns.length ? trns[idx] : 255;
      }
    } else if (depth === 16) {
      for (let x = 0; x < width; ++x) {
        const s = x * channels * 2, d = outRow + x * 4;
        if (colorType === 6) {
          rgba[d] = curr[s]; rgba[d + 1] = curr[s + 2]; rgba[d + 2] = curr[s + 4]; rgba[d + 3] = curr[s + 6];
        } else if (colorType === 2) {
          rgba[d] = curr[s]; rgba[d + 1] = curr[s + 2]; rgba[d + 2] = curr[s + 4]; rgba[d + 3] = 255;
        } else if (colorType === 0) {
          rgba[d] = curr[s]; rgba[d + 1] = curr[s]; rgba[d + 2] = curr[s]; rgba[d + 3] = 255;
        } else {
          rgba[d] = curr[s]; rgba[d + 1] = curr[s]; rgba[d + 2] = curr[s]; rgba[d + 3] = curr[s + 2];
        }
      }
    } else if (colorType === 6) {
      rgba.set(curr, outRow);
    } else if (colorType === 2) {
      for (let x = 0; x < width; ++x) {
        const s = x * 3, d = outRow + x * 4;
        rgba[d] = curr[s]; rgba[d + 1] = curr[s + 1]; rgba[d + 2] = curr[s + 2]; rgba[d + 3] = 255;
      }
    } else if (colorType === 0) {
      for (let x = 0; x < width; ++x) {
        const g = curr[x], d = outRow + x * 4;
        rgba[d] = g; rgba[d + 1] = g; rgba[d + 2] = g; rgba[d + 3] = 255;
      }
    } else {
      for (let x = 0; x < width; ++x) {
        const s = x * 2, d = outRow + x * 4;
        rgba[d] = curr[s]; rgba[d + 1] = curr[s]; rgba[d + 2] = curr[s]; rgba[d + 3] = curr[s + 1];
      }
    }
  }
  return { width, height, data: rgba };
}

function pngChunk(type, data) {
  const head = Buffer.alloc(8);
  head.writeUInt32BE(data.length, 0);
  head.write(type, 4, 4, 'latin1');
  const body = Buffer.concat([head.subarray(4), data]);
  const tail = Buffer.alloc(4);
  tail.writeUInt32BE(crc32(body) >>> 0, 0);
  return Buffer.concat([head, data, tail]);
}

// Encode an RGBA buffer (width * height * 4 bytes) as an 8-bit RGBA PNG.
export function encodePng(width, height, rgba) {
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(width, 0);
  ihdr.writeUInt32BE(height, 4);
  ihdr[8] = 8; // bit depth
  ihdr[9] = 6; // RGBA
  const stride = width * 4;
  const raw = Buffer.alloc(height * (stride + 1));
  for (let y = 0; y < height; ++y) {
    const src = y * stride;
    const dst = y * (stride + 1);
    raw[dst] = 0; // filter None
    Buffer.from(rgba.buffer, rgba.byteOffset + src, stride).copy(raw, dst + 1);
  }
  return Buffer.concat([
    PNG_SIG,
    pngChunk('IHDR', ihdr),
    pngChunk('IDAT', deflateSync(raw, { level: 6 })),
    pngChunk('IEND', Buffer.alloc(0)),
  ]);
}

export function compareImages(a, b, { threshold = 0, maxPercent = 0.5, makeDiff = false } = {}) {
  const totalPixels = a.width * a.height;
  let differingPixels = 0, sumChannelDiff = 0, maxDiff = 0;
  let minX = a.width, minY = a.height, maxX = -1, maxY = -1;
  const diffData = makeDiff ? new Uint8Array(totalPixels * 4) : null;
  for (let y = 0; y < a.height; ++y) {
    for (let x = 0; x < a.width; ++x) {
      const at = (y * a.width + x) * 4;
      const a1 = a.data[at + 3], a2 = b.data[at + 3];
      // Two fully transparent pixels are visually identical regardless of invisible RGB channels.
      let dr = 0, dg = 0, db = 0, da = 0;
      if (a1 !== 0 || a2 !== 0) {
        dr = Math.abs(a.data[at] - b.data[at]);
        dg = Math.abs(a.data[at + 1] - b.data[at + 1]);
        db = Math.abs(a.data[at + 2] - b.data[at + 2]);
        da = Math.abs(a1 - a2);
      }
      const pixelMax = Math.max(dr, dg, db, da);
      sumChannelDiff += (dr + dg + db + da) / 4;
      if (pixelMax > maxDiff) maxDiff = pixelMax;
      if (pixelMax > threshold) {
        ++differingPixels;
        if (x < minX) minX = x;
        if (y < minY) minY = y;
        if (x > maxX) maxX = x;
        if (y > maxY) maxY = y;
        if (diffData) {
          const boost = Math.min(255, 80 + pixelMax * 2);
          diffData[at] = boost;
          diffData[at + 1] = 20;
          diffData[at + 2] = Math.min(255, 60 + pixelMax);
          diffData[at + 3] = 255;
        }
      } else if (diffData) {
        const lum = Math.round((a.data[at] * 0.299 + a.data[at + 1] * 0.587 + a.data[at + 2] * 0.114) * 0.35);
        diffData[at] = lum;
        diffData[at + 1] = lum;
        diffData[at + 2] = lum;
        diffData[at + 3] = 255;
      }
    }
  }
  const exactPercent = totalPixels ? (differingPixels / totalPixels) * 100 : 0;
  const percent = Math.round(exactPercent * 10000) / 10000;
  const meanDiff = totalPixels ? Math.round((sumChannelDiff / totalPixels) * 10000) / 10000 : 0;
  const bbox = differingPixels > 0 ? { x: minX, y: minY, width: maxX - minX + 1, height: maxY - minY + 1 } : null;
  // Decide pass/fail on exact integer pixel count so --max-percent 0 never passes by rounding.
  const allowedPixels = Math.floor((maxPercent * totalPixels) / 100 + 1e-12);
  const ok = differingPixels <= allowedPixels;
  return {
    ok,
    size: { width: a.width, height: a.height },
    threshold,
    maxPercent,
    totalPixels,
    differingPixels,
    percent,
    meanDiff,
    maxDiff,
    bbox,
    diffData,
  };
}

export function comparePngFiles(pathA, pathB, { out = null, threshold = 0, maxPercent = 0.5 } = {}) {
  const fileA = resolve(pathA), fileB = resolve(pathB);
  const diffPath = out ? resolve(out) : null;
  const readOne = (file) => {
    try {
      return decodePng(readFileSync(file));
    } catch (error) {
      return { error: makeProblem('RS-COMPARE-READ', { stage: 'compare', file, message: `Cannot read PNG ${file}: ${error.message}` }) };
    }
  };
  const a = readOne(fileA);
  if (a.error) {
    return {
      ok: false, command: 'compare', a: fileA, b: fileB, size: null, threshold, maxPercent,
      totalPixels: 0, differingPixels: 0, percent: null, meanDiff: null, maxDiff: null, bbox: null, diffImage: null,
      problems: [a.error],
    };
  }
  const b = readOne(fileB);
  if (b.error) {
    return {
      ok: false, command: 'compare', a: fileA, b: fileB, size: { width: a.width, height: a.height }, threshold, maxPercent,
      totalPixels: 0, differingPixels: 0, percent: null, meanDiff: null, maxDiff: null, bbox: null, diffImage: null,
      problems: [b.error],
    };
  }
  if (a.width !== b.width || a.height !== b.height) {
    return {
      ok: false, command: 'compare', a: fileA, b: fileB,
      size: null,
      sizeA: { width: a.width, height: a.height },
      sizeB: { width: b.width, height: b.height },
      threshold, maxPercent,
      totalPixels: 0, differingPixels: 0, percent: null, meanDiff: null, maxDiff: null, bbox: null, diffImage: null,
      problems: [makeProblem('RS-COMPARE-SIZE', {
        stage: 'compare',
        file: fileB,
        message: `Image sizes differ: ${a.width}x${a.height} (${fileA}) vs ${b.width}x${b.height} (${fileB}).`,
      })],
    };
  }
  const result = compareImages(a, b, { threshold, maxPercent, makeDiff: Boolean(diffPath) });
  if (diffPath && result.diffData) {
    mkdirSync(dirname(diffPath), { recursive: true });
    writeFileSync(diffPath, encodePng(a.width, a.height, result.diffData));
  }
  const problems = result.ok ? [] : [makeProblem('RS-COMPARE-DIFF', {
    stage: 'compare',
    file: diffPath ?? fileB,
    message: `${result.percent}% of pixels differ (${result.differingPixels}/${result.totalPixels}, max channel diff ${result.maxDiff}) which exceeds --max-percent ${maxPercent}.`,
  })];
  return {
    ok: result.ok,
    command: 'compare',
    a: fileA,
    b: fileB,
    size: result.size,
    threshold,
    maxPercent,
    totalPixels: result.totalPixels,
    differingPixels: result.differingPixels,
    percent: result.percent,
    meanDiff: result.meanDiff,
    maxDiff: result.maxDiff,
    bbox: result.bbox,
    diffImage: diffPath,
    problems,
  };
}
