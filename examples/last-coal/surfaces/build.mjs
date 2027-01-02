import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { PNG } from 'pngjs';
import { pngMips, reduce } from '../../../raysynapse/assets/textures.mjs';
import sources from './sources.json' with { type: 'json' };

const sha256 = bytes => createHash('sha256').update(bytes).digest('hex');
const size = 1024;

function pack(directory, source) {
  const prefix = source.id + '_1K-PNG';
  const archive = resolve(directory, prefix + '.zip');
  assert.equal(sha256(readFileSync(archive)), source.sha256, archive);

  function map(name, depth) {
    const file = prefix + '_' + name + '.png';
    const [tool, flag] = process.platform === 'win32' ? ['tar', '-xOf'] : ['unzip', '-p'];
    const bytes = execFileSync(tool, [flag, archive, file], { maxBuffer: 8 << 20 });
    assert.equal(sha256(bytes), source.mapSha256[name], file);
    const png = PNG.sync.read(bytes, { skipRescale: true });
    assert.deepEqual([png.width, png.height, png.depth], [size, size, depth], file);
    return png;
  }

  // Filter colour while opaque. Packing roughness first would weight the
  // colour average by roughness through the compiler's alpha treatment.
  const colour = pngMips(map('Color', 8), true, true).mips.slice(1);
  const roughness = map('Roughness', 8).data;
  const normal = map('NormalDX', 16).data;
  const height = map('Displacement', 16).data;
  const ao = map('AmbientOcclusion', 8).data;
  let vector = new Float32Array(normal.length);
  let scalars = new Float32Array(normal.length);
  for (let i = 0; i < vector.length; i += 4) {
    for (let k = 0; k < 3; k++) vector[i + k] = normal[i + k] * (2 / 65535) - 1;
    vector[i + 3] = (roughness[i] / 255) ** 2;
    scalars[i] = height[i] / 65535;
    scalars[i + 1] = ao[i] / 255;
  }

  // Propagate the full mean vector through each reduction. Renormalise
  // only at encoding so opposing slopes cancel even in the last mip.
  const detail = [];
  let width = size;
  for (const mip of colour) {
    vector = reduce(vector, width, width);
    scalars = reduce(scalars, width, width);
    width /= 2;
    const data = new Uint8ClampedArray(mip.length);
    for (let i = 0; i < mip.length; i += 4) {
      const length = Math.hypot(vector[i], vector[i + 1], vector[i + 2]);
      assert(length > 0);
      mip[i + 3] = 255 * Math.sqrt(vector[i + 3]);
      data[i] = 127.5 * (1 + vector[i] / length);
      data[i + 1] = 127.5 * (1 + vector[i + 1] / length);
      data[i + 2] = 255 * scalars[i];
      data[i + 3] = 255 * scalars[i + 1];
    }
    detail.push(data);
  }
  return [...colour, ...detail].map(mip => Buffer.from(mip));
}

const [directory, destination = '--check'] = process.argv.slice(2);
assert(directory, 'Usage: node build.mjs <archive-dir> [--check | new-file]');
const bytes = Buffer.concat(sources.materials.flatMap(source => pack(directory, source)));
assert.equal(bytes.length, 5592400);
const target = new URL(sources.output, import.meta.url);
if (destination === '--check') {
  assert.equal(sha256(bytes), sources.outputSha256);
  assert(bytes.equals(readFileSync(target)), 'coal.bin differs from the sources');
} else {
  writeFileSync(destination, bytes, { flag: 'wx' });
}
console.log(sources.output, bytes.length, 'bytes, SHA-256', sha256(bytes));
