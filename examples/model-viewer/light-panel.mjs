import { openSync, closeSync, fstatSync, readSync, writeFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';
import { Document, NodeIO } from '@gltf-transform/core';
import { KHRMaterialsEmissiveStrength } from '@gltf-transform/extensions';
import { PNG } from 'pngjs';
import { panelRuns } from './panel-runs.mjs';

const limit = 2 * 1024 * 1024;
const usage = `node examples/model-viewer/light-panel.mjs input.png output.glb [--width 1] [--strength 1]
node examples/model-viewer/light-panel.mjs --example output.glb [--width 1] [--strength 1]
Use opaque 8-bit sRGB artwork, 512 x 512 or smaller, up to 32 colours and 4096 rectangles.
Width in metres (0.01 to 100), emission multiplier (0 to 1000). Choose a new output file.`;

function readPng(path) {
  const fd = openSync(path, 'r');
  try {
    const { size } = fstatSync(fd);
    if (size > limit || size < 33) throw Error('Expected a PNG up to 2 MiB');
    const data = Buffer.alloc(size);
    for (let i = 0; i < size;) {
      const n = readSync(fd, data, i, size - i);
      if (!n) throw Error('Incomplete input PNG');
      i += n;
    }
    // Bound the decoded allocation before pngjs inflates the first scanline.
    if (data.toString('hex', 0, 8) !== '89504e470d0a1a0a' ||
        data.toString('latin1', 12, 16) !== 'IHDR' || data.readUInt32BE(8) !== 13 ||
        !data.readUInt32BE(16) || data.readUInt32BE(16) > 512 ||
        !data.readUInt32BE(20) || data.readUInt32BE(20) > 512 ||
        data[24] !== 8 || data[28] !== 0)
      throw Error('Export an 8-bit non-interlaced PNG up to 512 x 512');
    for (let i = 33; i < size;) {
      const end = i + 12 + data.readUInt32BE(i);
      if (end > size) throw Error('Incomplete PNG chunk');
      const type = data.toString('latin1', i + 4, i + 8);
      if (['IHDR', 'acTL', 'fcTL', 'fdAT'].includes(type)) throw Error('Export one static PNG');
      i = end;
    }
    return PNG.sync.read(data);
  } finally {
    closeSync(fd);
  }
}

// Original pixel artwork for a reproducible round trip. Colours are sRGB bytes.
export function examplePanel() {
  const letters = [
    '01110 11110 11111 10001',
    '10001 10001 10000 11001',
    '10001 10001 10000 11001',
    '10001 11110 11110 10101',
    '10001 10000 10000 10011',
    '10001 10000 10000 10011',
    '01110 10000 11111 10001',
  ];
  const image = new PNG({ width: 31, height: 15 });
  for (let y = 0; y < image.height; ++y) {
    for (let x = 0; x < image.width; ++x) {
      const border = ((y === 1 || y === 13) && x >= 3 && x <= 27) ||
        ((x === 1 || x === 29) && y >= 3 && y <= 11) ||
        ((x === 2 || x === 28) && (y === 2 || y === 12));
      const rgb = letters[y - 4]?.[x - 4] === '1' ? [255, 91, 56] :
        border ? [24, 182, 203] : [0, 0, 0];
      image.data.set([...rgb, 255], (y * image.width + x) * 4);
    }
  }
  return image;
}

function linear(byte) {
  const c = byte / 255;
  return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
}

export async function makePanel({ width, height, data }, metres = 1, strength = 1) {
  if (!Number.isFinite(metres) || metres < 0.01 || metres > 100)
    throw Error('Choose a width in metres from 0.01 to 100');
  if (!Number.isFinite(strength) || strength < 0 || strength > 1000)
    throw Error('Choose an emission strength from 0 to 1000');
  const groups = panelRuns(width, height, data);
  const doc = new Document();
  const buffer = doc.createBuffer();
  const mesh = doc.createMesh('Panel');
  const scene = doc.createScene().addChild(doc.createNode('Panel').setMesh(mesh));
  doc.getRoot().setDefaultScene(scene);
  const scale = metres / width;
  const gain = strength === 1 ? null : doc.createExtension(KHRMaterialsEmissiveStrength);
  const attribute = (array, type) => doc.createAccessor().setBuffer(buffer).setType(type).setArray(array);
  // Split each side at every adjacent corner. Otherwise two snapped short
  // edges may leave a crack against a single long edge at oblique angles.
  const row = width + 1;
  const corners = new Uint8Array(row * (height + 1));
  for (const { rects } of groups) {
    for (const [x, y, w, h] of rects) {
      for (const j of [y, y + h]) corners[j * row + x] = corners[j * row + x + w] = 1;
    }
  }
  let triangles = 0;
  for (const { rgb, rects } of groups) {
    const mat = doc.createMaterial('RGB ' + rgb.join(' ')).setBaseColorFactor([0, 0, 0, 1])
      .setMetallicFactor(0).setRoughnessFactor(1).setEmissiveFactor(rgb.map(linear));
    if (gain) mat.setExtension('KHR_materials_emissive_strength',
      gain.createEmissiveStrength().setEmissiveStrength(strength));
    const positions = [], normals = [], indices = [];
    function vertex(x, y) {
      positions.push((x - width / 2) * scale, (height - y) * scale, 0);
      normals.push(0, 0, 1);
    }
    function corner(x, y) {
      if (corners[y * row + x]) vertex(x, y);
    }
    for (const [x, y, w, h] of rects) {
      const i = positions.length / 3;
      for (let u = x; u < x + w; ++u) corner(u, y + h);
      for (let v = y + h; v > y; --v) corner(x + w, v);
      for (let u = x + w; u > x; --u) corner(u, y);
      for (let v = y; v < y + h; ++v) corner(x, v);
      const end = positions.length / 3;
      if (end === i + 4) {
        indices.push(i, i + 1, i + 2, i, i + 2, i + 3);
      } else {
        vertex(x + w / 2, y + h / 2);
        for (let j = i; j < end; ++j) indices.push(end, j, j + 1 < end ? j + 1 : i);
      }
    }
    triangles += indices.length / 3;
    const Index = positions.length / 3 > 65535 ? Uint32Array : Uint16Array;
    mesh.addPrimitive(doc.createPrimitive().setMaterial(mat)
      .setAttribute('POSITION', attribute(Float32Array.from(positions), 'VEC3'))
      .setAttribute('NORMAL', attribute(Float32Array.from(normals), 'VEC3'))
      .setIndices(attribute(Index.from(indices), 'SCALAR')));
  }
  const bytes = await new NodeIO().registerExtensions([KHRMaterialsEmissiveStrength]).writeBinary(doc);
  return { bytes, stats: { width, height, metres, strength, materials: groups.length,
    triangles, bytes: bytes.length } };
}

export async function convert(args) {
  const { values, positionals } = parseArgs({ args, allowPositionals: true, options: {
    width: { type: 'string', default: '1' }, strength: { type: 'string', default: '1' },
    example: { type: 'boolean' }, help: { type: 'boolean' },
  } });
  if (values.help) return usage;
  const output = positionals.at(-1);
  if (positionals.length !== (values.example ? 1 : 2) || !/\.glb$/i.test(output))
    throw Error(usage);
  const number = s => s.trim() === '' ? NaN : Number(s);
  const image = values.example ? examplePanel() : readPng(positionals[0]);
  const { bytes, stats } = await makePanel(image, number(values.width), number(values.strength));
  writeFileSync(output, bytes, { flag: 'wx' });
  return JSON.stringify({ output, ...stats });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  try {
    console.log(await convert(process.argv.slice(2)));
  } catch (error) {
    console.error('Light panel:', error.message);
    process.exitCode = 1;
  }
}
