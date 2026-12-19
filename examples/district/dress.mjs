// SPDX-License-Identifier: MIT
// Give every mesh of a .glb texture coordinates, so cloth patterns can be shown on a model
// that was painted with plain colours. Each part is unwrapped flat along its two longest axes.
//   node dress.mjs input.glb output.glb
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname } from 'node:path';

const [input, output] = process.argv.slice(2);
assert(input && output, 'Usage: node dress.mjs input.glb output.glb');
const file = readFileSync(input);
assert.equal(file.readUInt32LE(0), 0x46546c67, `${input} is not a .glb`);
const jsonLength = file.readUInt32LE(12);
const json = JSON.parse(file.subarray(20, 20 + jsonLength).toString('utf8'));
const binStart = 20 + jsonLength + 8;
const bin = file.subarray(binStart, binStart + file.readUInt32LE(20 + jsonLength));

const REPEATS = 5; // Pattern tiles across the longest side of a part.
const chunks = [bin];
let length = bin.length;
for (const mesh of json.meshes)
  for (const primitive of mesh.primitives) {
    if (primitive.attributes.TEXCOORD_0 !== undefined) continue;
    const accessor = json.accessors[primitive.attributes.POSITION];
    const view = json.bufferViews[accessor.bufferView];
    assert.equal(accessor.componentType, 5126, 'Positions must be floats');
    const stride = view.byteStride || 12, start = (view.byteOffset || 0) + (accessor.byteOffset || 0);
    const size = accessor.max.map((high, i) => high - accessor.min[i]);
    const axes = [0, 1, 2].sort((a, b) => size[b] - size[a]).slice(0, 2).sort();
    const scale = REPEATS / Math.max(size[axes[0]], 1e-6);
    const uv = new Float32Array(accessor.count * 2);
    for (let i = 0; i < accessor.count; ++i)
      for (const j of [0, 1])
        uv[i * 2 + j] = (bin.readFloatLE(start + i * stride + axes[j] * 4) - accessor.min[axes[j]]) * scale;
    json.bufferViews.push({ buffer: 0, byteOffset: length, byteLength: uv.byteLength });
    json.accessors.push({ bufferView: json.bufferViews.length - 1, componentType: 5126, count: accessor.count, type: 'VEC2' });
    primitive.attributes.TEXCOORD_0 = json.accessors.length - 1;
    chunks.push(Buffer.from(uv.buffer));
    length += uv.byteLength;
  }
json.buffers[0].byteLength = length;

const pad = (buffer, fill) => Buffer.concat([buffer, Buffer.alloc((4 - (buffer.length % 4)) % 4, fill)]);
const text = pad(Buffer.from(JSON.stringify(json)), 0x20), data = pad(Buffer.concat(chunks), 0);
const header = Buffer.alloc(12), jsonHead = Buffer.alloc(8), binHead = Buffer.alloc(8);
header.writeUInt32LE(0x46546c67, 0);
header.writeUInt32LE(2, 4);
header.writeUInt32LE(12 + 8 + text.length + 8 + data.length, 8);
jsonHead.writeUInt32LE(text.length, 0);
jsonHead.writeUInt32LE(0x4e4f534a, 4);
binHead.writeUInt32LE(data.length, 0);
binHead.writeUInt32LE(0x004e4942, 4);
mkdirSync(dirname(output), { recursive: true });
writeFileSync(output, Buffer.concat([header, jsonHead, text, binHead, data]));
