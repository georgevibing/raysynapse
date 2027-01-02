// SPDX-License-Identifier: MIT
// Turn an OpenEXR sky into the Radiance .hdr file that raysynapse/materials/sky.hpp reads.
//   node raysynapse/assets/exr.mjs dusk.exr dusk.hdr
import { readFileSync, writeFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

// Run-length encoding of one channel of a row: a count above 128 repeats the next byte, a smaller one copies that many.
function packRow(values, out) {
  let at = 0;
  while (at < values.length) {
    let run = 1;
    while (run < 127 && values[at + run] === values[at]) ++run;
    if (run > 2) {
      out.push(128 + run, values[at]);
      at += run;
      continue;
    }
    const from = at;
    while (at < values.length && at - from < 128 && !(values[at] === values[at + 1] && values[at] === values[at + 2])) ++at;
    out.push(at - from, ...values.subarray(from, at));
  }
}

/** Radiance bytes for linear RGB floats, with the first row at the top. */
export function writeHdr({ width, height, data }) {
  const parts = [Buffer.from(`#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y ${height} +X ${width}\n`)], row = new Uint8Array(width * 4);
  const packed = width >= 8 && width < 32768;
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const [r, g, b] = data.subarray((y * width + x) * 3, (y * width + x) * 3 + 3), most = Math.max(r, g, b);
      const exponent = most > 1e-32 ? Math.max(-127, Math.floor(Math.log2(most)) + 1) : -128, scale = exponent > -128 ? 256 / 2 ** exponent : 0;
      // Rows are stored one channel after the other. Without packing they are stored pixel by pixel.
      [r * scale, g * scale, b * scale, exponent + 128].forEach((value, c) => { row[packed ? c * width + x : x * 4 + c] = Math.min(255, value); });
    }
    if (!packed) {
      parts.push(Buffer.from(row));
      continue;
    }
    const out = [2, 2, width >> 8, width & 255];
    for (let c = 0; c < 4; ++c) packRow(row.subarray(c * width, (c + 1) * width), out);
    parts.push(Buffer.from(out));
  }
  return Buffer.concat(parts);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const [input, output, ...extra] = process.argv.slice(2);
  if (!input || !/\.hdr$/i.test(output ?? '') || extra.length) {
    console.error('Usage: node raysynapse/assets/exr.mjs sky.exr sky.hdr');
    process.exit(2);
  }
  try {
    const { readSky } = await import('raysynapse-readers'), sky = await readSky(readFileSync(input));
    writeFileSync(output, writeHdr(sky));
    console.log(`Wrote ${output}, ${sky.width} by ${sky.height}`);
    if (sky.width !== sky.height * 2) console.log('A sky goes all the way round when it is twice as wide as high. This one is stretched.');
  } catch (error) {
    console.error(error.code === 'ERR_MODULE_NOT_FOUND' ? 'Run pnpm install --frozen-lockfile in the RaySynapse folder.' : `${input} could not be read. ${error.message}`);
    process.exitCode = 1;
  }
}
