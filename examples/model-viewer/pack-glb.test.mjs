import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { describe, test } from 'node:test';
import { deflateSync, inflateSync } from 'node:zlib';
import { writePack } from '../../raysynapse/assets/pack.mjs';
import { packGlb } from './web/pack-glb.mjs';

const CRC_TABLE = new Uint32Array(256);
for (let n = 0; n < 256; n++) {
  let c = n;
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  CRC_TABLE[n] = c >>> 0;
}

function crc32(bytes) {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

function pngChunk(type, data) {
  const out = new Uint8Array(12 + data.length);
  const dv = new DataView(out.buffer);
  dv.setUint32(0, data.length, false);
  for (let i = 0; i < 4; i++) out[4 + i] = type.charCodeAt(i);
  out.set(data, 8);
  dv.setUint32(8 + data.length, crc32(out.subarray(4, 8 + data.length)), false);
  return out;
}

function makePng(width, height, rgba) {
  assert.equal(rgba.length, width * height * 4);
  const sig = new Uint8Array([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
  const ihdr = new Uint8Array(13);
  const ihdrDv = new DataView(ihdr.buffer);
  ihdrDv.setUint32(0, width, false);
  ihdrDv.setUint32(4, height, false);
  ihdr[8] = 8; // bit depth
  ihdr[9] = 6; // RGBA
  const raw = new Uint8Array(height * (1 + width * 4));
  for (let y = 0; y < height; y++) {
    raw[y * (1 + width * 4)] = 0; // filter None
    raw.set(rgba.subarray(y * width * 4, (y + 1) * width * 4), y * (1 + width * 4) + 1);
  }
  const idat = new Uint8Array(deflateSync(raw));
  const chunks = [
    sig,
    pngChunk('IHDR', ihdr),
    pngChunk('IDAT', idat),
    pngChunk('IEND', new Uint8Array(0)),
  ];
  const total = chunks.reduce((s, c) => s + c.length, 0);
  const out = new Uint8Array(total);
  let off = 0;
  for (const c of chunks) {
    out.set(c, off);
    off += c.length;
  }
  return out;
}

function decodeTestPng(bytes) {
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const width = dv.getUint32(16, false);
  const height = dv.getUint32(20, false);
  const idatParts = [];
  for (let pos = 8; pos + 12 <= bytes.length; ) {
    const len = dv.getUint32(pos, false);
    const type = String.fromCharCode(
      bytes[pos + 4],
      bytes[pos + 5],
      bytes[pos + 6],
      bytes[pos + 7],
    );
    if (type === 'IDAT') idatParts.push(bytes.subarray(pos + 8, pos + 8 + len));
    pos += 12 + len;
    if (type === 'IEND') break;
  }
  const compressed = Buffer.concat(idatParts);
  const raw = inflateSync(compressed);
  const rgba = new Uint8ClampedArray(width * height * 4);
  const rowBytes = width * 4;
  for (let y = 0; y < height; y++) {
    assert.equal(raw[y * (1 + rowBytes)], 0);
    rgba.set(raw.subarray(y * (1 + rowBytes) + 1, (y + 1) * (1 + rowBytes)), y * rowBytes);
  }
  return { width, height, data: rgba };
}

function makeMinimalJpeg(width, height) {
  const bytes = [
    0xff,
    0xd8, // SOI
    0xff,
    0xe0,
    0x00,
    0x10, // APP0 JFIF (16 bytes)
    0x4a,
    0x46,
    0x49,
    0x46,
    0x00,
    0x01,
    0x01,
    0x00,
    0x00,
    0x01,
    0x00,
    0x01,
    0x00,
    0x00,
    0xff,
    0xc0,
    0x00,
    0x11,
    0x08, // SOF0 (17 bytes), 8-bit precision
    (height >> 8) & 0xff,
    height & 0xff,
    (width >> 8) & 0xff,
    width & 0xff,
    0x03,
    0x01,
    0x11,
    0x00,
    0x02,
    0x11,
    0x00,
    0x03,
    0x11,
    0x00,
    0xff,
    0xda,
    0x00,
    0x0c, // SOS (12 bytes)
    0x03,
    0x01,
    0x00,
    0x02,
    0x00,
    0x03,
    0x00,
    0x00,
    0x3f,
    0x00,
    0x00,
    0x3f, // minimal scan bytes
    0xff,
    0xd9, // EOI
  ];
  return new Uint8Array(bytes);
}

async function withMockBrowserImageEnv(
  fn,
  { jpegPixels = new Map(), useDocumentCanvas = false } = {},
) {
  const prevBitmap = globalThis.createImageBitmap;
  const prevOffscreen = globalThis.OffscreenCanvas;
  const prevDocument = globalThis.document;
  const tracker = { decodeCalls: 0, closedBitmaps: 0, canvasType: null };

  globalThis.createImageBitmap = async (blob) => {
    tracker.decodeCalls++;
    const raw = new Uint8Array(await blob.arrayBuffer());
    let decoded;
    if (raw[0] === 0x89 && raw[1] === 0x50) {
      decoded = decodeTestPng(raw);
    } else if (raw[0] === 0xff && raw[1] === 0xd8) {
      const key = `${(raw[27] << 8) | raw[28]}x${(raw[25] << 8) | raw[26]}`;
      decoded = jpegPixels.get(key);
      assert(decoded, `No mock JPEG pixels registered for ${key}`);
    } else {
      throw new Error('Unexpected mock image format');
    }
    return {
      width: decoded.width,
      height: decoded.height,
      _data: decoded.data,
      close() {
        tracker.closedBitmaps++;
      },
    };
  };

  function makeMockCanvas(width, height, kind) {
    tracker.canvasType = kind;
    let stored = new Uint8ClampedArray(width * height * 4);
    return {
      width,
      height,
      getContext(type) {
        assert.equal(type, '2d');
        return {
          clearRect() {
            stored = new Uint8ClampedArray(this.width * this.height * 4);
          },
          drawImage(bitmap) {
            stored = new Uint8ClampedArray(bitmap._data);
          },
          getImageData(x, y, w, h) {
            assert.equal(x, 0);
            assert.equal(y, 0);
            assert.equal(w, width);
            assert.equal(h, height);
            return { width: w, height: h, data: stored };
          },
          width,
          height,
        };
      },
    };
  }

  if (useDocumentCanvas) {
    globalThis.OffscreenCanvas = undefined;
    globalThis.document = {
      createElement(tag) {
        assert.equal(tag, 'canvas');
        const canvas = { width: 0, height: 0 };
        canvas.getContext = (type) =>
          makeMockCanvas(canvas.width, canvas.height, 'document').getContext(type);
        return canvas;
      },
    };
  } else {
    globalThis.OffscreenCanvas = class MockOffscreenCanvas {
      constructor(width, height) {
        Object.assign(this, makeMockCanvas(width, height, 'offscreen'));
      }
    };
  }

  try {
    return await fn(tracker);
  } finally {
    globalThis.createImageBitmap = prevBitmap;
    globalThis.OffscreenCanvas = prevOffscreen;
    globalThis.document = prevDocument;
  }
}

class BinaryBuilder {
  constructor() {
    this.chunks = [];
    this.byteLength = 0;
  }
  align(n = 4) {
    const pad = (n - (this.byteLength % n)) % n;
    if (pad > 0) {
      this.chunks.push(new Uint8Array(pad));
      this.byteLength += pad;
    }
  }
  append(view) {
    this.align(4);
    const bytes =
      view instanceof Uint8Array
        ? view
        : new Uint8Array(view.buffer, view.byteOffset, view.byteLength);
    const offset = this.byteLength;
    this.chunks.push(bytes);
    this.byteLength += bytes.byteLength;
    return { byteOffset: offset, byteLength: bytes.byteLength };
  }
  finish() {
    const out = new Uint8Array(this.byteLength);
    let off = 0;
    for (const c of this.chunks) {
      out.set(c, off);
      off += c.byteLength;
    }
    return out;
  }
}

function buildGlb(json, binBytes = null) {
  const jsonRaw = new TextEncoder().encode(JSON.stringify(json));
  const jsonPad = (4 - (jsonRaw.byteLength % 4)) % 4;
  const jsonChunkLen = jsonRaw.byteLength + jsonPad;
  const binPad = binBytes ? (4 - (binBytes.byteLength % 4)) % 4 : 0;
  const binChunkLen = binBytes ? binBytes.byteLength + binPad : 0;
  const totalLen = 12 + 8 + jsonChunkLen + (binBytes ? 8 + binChunkLen : 0);

  const out = new Uint8Array(totalLen);
  const dv = new DataView(out.buffer);
  dv.setUint32(0, 0x46546c67, true);
  dv.setUint32(4, 2, true);
  dv.setUint32(8, totalLen, true);

  let pos = 12;
  dv.setUint32(pos, jsonChunkLen, true);
  dv.setUint32(pos + 4, 0x4e4f534a, true);
  pos += 8;
  out.set(jsonRaw, pos);
  out.fill(0x20, pos + jsonRaw.byteLength, pos + jsonChunkLen);
  pos += jsonChunkLen;

  if (binBytes) {
    dv.setUint32(pos, binChunkLen, true);
    dv.setUint32(pos + 4, 0x004e4942, true);
    pos += 8;
    out.set(binBytes, pos);
  }
  return out.buffer;
}

// Independent SCENE001 parser mirroring every check in raysynapse/assets/pack.cpp (validateSurface=true).
function parseAndValidateScene001(bytes) {
  assert(bytes instanceof Uint8Array);
  assert(bytes.byteLength >= 32);
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const magic = new TextDecoder('ascii').decode(bytes.subarray(0, 8));
  assert(magic === 'SCENE001' || magic === 'SCENE002', `Unexpected pack magic ${magic}`);
  let pos = 8;
  const u32 = () => {
    const v = dv.getUint32(pos, true);
    pos += 4;
    return v;
  };
  const i32 = () => {
    const v = dv.getInt32(pos, true);
    pos += 4;
    return v;
  };
  const f32 = () => {
    const v = dv.getFloat32(pos, true);
    pos += 4;
    return v;
  };
  const readName = () => {
    const len = u32();
    assert(len >= 1 && len <= 4096, `Invalid name length ${len}`);
    const s = new TextDecoder('utf-8', { fatal: true }).decode(bytes.subarray(pos, pos + len));
    pos += len;
    return s;
  };

  if (magic === 'SCENE002') {
    assert.equal(u32(), 2);
    u32(); // requiredFeatures
    u32(); // headerFlags
    const revLen = u32();
    assert(revLen <= 128);
    pos += revLen;
  }

  const nodeCount = u32();
  const drawCount = u32();
  const materialCount = u32();
  const textureCount = u32();
  const vertexCount = u32();
  const indexCount = u32();
  assert(nodeCount >= 1 && nodeCount <= 65536);
  assert(drawCount >= 1 && drawCount <= 65536);
  assert(materialCount >= 1 && materialCount <= 16384);
  assert(textureCount <= 4096);
  assert(vertexCount >= 1 && vertexCount <= 16_000_000);
  assert(indexCount >= 3 && indexCount <= 96_000_000 && indexCount % 3 === 0);

  const det3 = (m) =>
    m[0] * (m[5] * m[10] - m[6] * m[9]) -
    m[4] * (m[1] * m[10] - m[2] * m[9]) +
    m[8] * (m[1] * m[6] - m[2] * m[5]);
  const mulMat = (a, b) => {
    const out = new Float32Array(16);
    for (let i = 0; i < 16; i++) {
      const r = i % 4;
      const c = i - r;
      out[i] = a[r] * b[c] + a[r + 4] * b[c + 1] + a[r + 8] * b[c + 2] + a[r + 12] * b[c + 3];
    }
    return out;
  };

  const nodes = [];
  for (let i = 0; i < nodeCount; i++) {
    const name = readName();
    const parent = i32();
    assert(parent >= -1 && parent < i, `Node ${i} parent ${parent} violates parent-first order`);
    const local = Float32Array.from({ length: 16 }, f32);
    assert.equal(local[3], 0);
    assert.equal(local[7], 0);
    assert.equal(local[11], 0);
    assert.equal(local[15], 1);
    assert(local.every(Number.isFinite));
    assert(Math.abs(det3(local)) > 1e-12);
    const world = parent < 0 ? local : mulMat(nodes[parent].world, local);
    assert(world.every(Number.isFinite));
    assert(Math.abs(det3(world)) > 1e-12);
    nodes.push({ name, parent, local, world });
  }

  const draws = [];
  for (let i = 0; i < drawCount; i++) {
    const node = u32();
    const material = u32();
    const first = u32();
    const count = u32();
    const min = [f32(), f32(), f32()];
    const max = [f32(), f32(), f32()];
    assert(node < nodeCount && material < materialCount);
    assert(count > 0 && count % 3 === 0 && first < indexCount && count <= indexCount - first);
    for (let k = 0; k < 3; k++)
      assert(Number.isFinite(min[k]) && Number.isFinite(max[k]) && min[k] <= max[k]);
    // validateSurface: positive determinant on every draw node
    assert(
      det3(nodes[node].world) > 0,
      `Draw ${i} node ${node} has non-positive world determinant`,
    );
    draws.push({ node, material, first, count, min, max });
  }

  const materials = [];
  for (let i = 0; i < materialCount; i++) {
    const name = readName();
    const factors = Array.from({ length: 11 }, f32);
    assert(factors.every(Number.isFinite));
    const maps = [i32(), i32(), i32()];
    for (const m of maps) assert(m >= -1 && m < textureCount);
    const blend = u32();
    const both = u32();
    assert(blend === 0 || blend === 1);
    assert(both === 0 || both === 1);
    // validateSurface factor bounds
    for (let k = 0; k < 4; k++) assert(factors[k] >= 0 && factors[k] <= 1);
    for (let k = 4; k < 7; k++) assert(factors[k] >= 0 && factors[k] <= 65504);
    assert(factors[7] >= 0 && factors[7] <= 1); // roughness
    assert(factors[8] >= 0 && factors[8] <= 1); // metallic
    assert(factors[9] >= 0 && factors[9] <= 8); // normalScale
    assert(factors[10] >= 0); // cutoff
    materials.push({ name, factors, maps, blend: blend !== 0, both: both !== 0 });
  }

  const vertices = new Float32Array(vertexCount * 16);
  for (let i = 0; i < vertices.length; i++) vertices[i] = f32();

  // validateSurface vertex checks
  for (let i = 0; i < vertexCount; i++) {
    const o = i * 16;
    assert(
      Number.isFinite(vertices[o]) &&
        Number.isFinite(vertices[o + 1]) &&
        Number.isFinite(vertices[o + 2]),
    );
    const nx = vertices[o + 3];
    const ny = vertices[o + 4];
    const nz = vertices[o + 5];
    assert(Number.isFinite(vertices[o + 6]) && Number.isFinite(vertices[o + 7]));
    const tx = vertices[o + 8];
    const ty = vertices[o + 9];
    const tz = vertices[o + 10];
    const tw = vertices[o + 11];
    assert(Math.abs(nx * nx + ny * ny + nz * nz - 1) < 0.001, `Non-unit normal on vertex ${i}`);
    assert(Math.abs(tx * tx + ty * ty + tz * tz - 1) < 0.001, `Non-unit tangent on vertex ${i}`);
    assert(
      Math.abs(nx * tx + ny * ty + nz * tz) < 0.001,
      `Non-orthogonal tangent frame on vertex ${i}`,
    );
    assert(Math.abs(tw) === 1, `Invalid tangent handedness ${tw} on vertex ${i}`);
    for (let k = 12; k < 16; k++) {
      assert(
        vertices[o + k] >= 0 && vertices[o + k] <= 1,
        `Out-of-range vertex color on vertex ${i}`,
      );
    }
  }

  const indices = new Uint32Array(indexCount);
  for (let i = 0; i < indexCount; i++) {
    indices[i] = u32();
    assert(indices[i] < vertexCount);
  }

  // validateSurface draw AABB checks
  for (const d of draws) {
    for (let i = d.first; i < d.first + d.count; i++) {
      const vo = indices[i] * 16;
      for (let k = 0; k < 3; k++) {
        assert(vertices[vo + k] >= d.min[k] && vertices[vo + k] <= d.max[k]);
      }
    }
  }

  const textures = [];
  for (let i = 0; i < textureCount; i++) {
    const name = readName();
    const width = u32();
    const height = u32();
    const format = u32();
    const levels = u32();
    assert(width >= 1 && width <= 16384 && height >= 1 && height <= 16384);
    assert(format === 0 || format === 1);
    const maxLevels = Math.floor(Math.log2(Math.max(width, height))) + 1;
    assert(levels >= 1 && levels <= maxLevels);
    const mips = [];
    for (let mip = 0; mip < levels; mip++) {
      const mw = Math.max(1, width >> mip);
      const mh = Math.max(1, height >> mip);
      const byteLen = mw * mh * 4;
      mips.push(bytes.subarray(pos, pos + byteLen));
      pos += byteLen;
    }
    textures.push({ name, width, height, format, levels, mips });
  }

  // validateSurface colour-space transfer checks
  for (const m of materials) {
    if (m.maps[0] >= 0) assert.equal(textures[m.maps[0]].format, 1);
    if (m.maps[1] >= 0) assert.equal(textures[m.maps[1]].format, 0);
    if (m.maps[2] >= 0) assert.equal(textures[m.maps[2]].format, 0);
  }

  if (magic === 'SCENE002') {
    // Simpler versions of the draws (raysynapse/assets/levels.mjs) are the only section these models may have.
    const extCount = u32();
    assert(extCount <= 1);
    if (extCount) {
      assert.equal(Buffer.from(bytes.subarray(pos, pos + 4)).toString('latin1'), 'LODS');
      pos += 4;
      assert.deepEqual([u32(), u32()], [1, 0], 'Version 1, optional');
      const end = u32() + pos, count = u32(), floats = new DataView(bytes.buffer, bytes.byteOffset);
      const levels = Array.from({ length: count }, () => {
        const level = { draw: u32(), first: u32(), count: u32(), error: floats.getFloat32(pos, true) };
        pos += 4;
        return level;
      });
      const simpler = Array.from({ length: u32() }, u32);
      assert.equal(pos, end, 'The section ends with its indices');
      for (const [i, level] of levels.entries()) {
        const draw = draws[level.draw], before = levels[i - 1]?.draw === level.draw ? levels[i - 1] : { count: draw.count, error: 0 };
        const own = new Set(indices.subarray(draw.first, draw.first + draw.count));
        assert(level.count % 3 === 0 && level.count > 0 && level.count < before.count && level.error >= before.error);
        assert(level.first + level.count <= simpler.length);
        assert(simpler.slice(level.first, level.first + level.count).every((v) => own.has(v)), 'A vertex of another draw');
      }
    }
  }
  assert.equal(pos, bytes.byteLength, 'Unexpected trailing bytes in SCENE001 pack');
  return { nodes, draws, materials, vertices, indices, textures };
}

function makeSimpleTriangleGlb() {
  const bin = new BinaryBuilder();
  const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
  const norm = bin.append(new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1]));
  const uv = bin.append(new Float32Array([0, 1, 1, 1, 0, 0]));
  const tan = bin.append(new Float32Array([1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1]));
  const idx = bin.append(new Uint16Array([0, 1, 2]));
  const buf = bin.finish();

  const json = {
    asset: { version: '2.0' },
    scene: 0,
    scenes: [{ nodes: [0] }],
    nodes: [{ name: 'TriNode', mesh: 0 }],
    materials: [
      {
        name: 'Clay',
        pbrMetallicRoughness: {
          baseColorFactor: [0.8, 0.4, 0.2, 1],
          roughnessFactor: 0.65,
          metallicFactor: 0.1,
        },
      },
    ],
    meshes: [
      {
        primitives: [
          {
            attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2, TANGENT: 3 },
            indices: 4,
            material: 0,
          },
        ],
      },
    ],
    buffers: [{ byteLength: buf.byteLength }],
    bufferViews: [
      { buffer: 0, ...pos },
      { buffer: 0, ...norm },
      { buffer: 0, ...uv },
      { buffer: 0, ...tan },
      { buffer: 0, ...idx },
    ],
    accessors: [
      { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
      { bufferView: 1, componentType: 5126, count: 3, type: 'VEC3' },
      { bufferView: 2, componentType: 5126, count: 3, type: 'VEC2' },
      { bufferView: 3, componentType: 5126, count: 3, type: 'VEC4' },
      { bufferView: 4, componentType: 5123, count: 3, type: 'SCALAR' },
    ],
  };
  return buildGlb(json, buf);
}

// Keep the base viewer tests runnable without installing optional asset tools.
let panelTools = true;
try {
  import.meta.resolve('@gltf-transform/core');
} catch (error) {
  if (error.code !== 'ERR_MODULE_NOT_FOUND') throw error;
  panelTools = false;
}
test('emissive sign survives both packers cell by cell', {
  skip: !panelTools && 'Install asset tools with pnpm install --frozen-lockfile',
}, async () => {
  const { checkPanels } = await import('./light-panel.integration.mjs');
  await checkPanels(parseAndValidateScene001);
});

describe('packGlb: valid GLB imports and SCENE001 layout', () => {
  test('matches raysynapse/assets/pack.mjs byte-for-byte on equivalent indexed triangle', async () => {
    const glb = makeSimpleTriangleGlb();
    const res = await packGlb(glb);
    assert.deepEqual(res.warnings, []);
    assert.deepEqual(res.stats, { vertices: 3, triangles: 1, materials: 1 });
    parseAndValidateScene001(res.bytes);

    const tmp = mkdtempSync(join(tmpdir(), 'rs-pack-glb-'));
    try {
      const refPath = join(tmp, 'ref.pack');
      const verts = new Float32Array([
        0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 0, -1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, -1, 1, 1,
        1, 1, 0, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, -1, 1, 1, 1, 1,
      ]);
      writePack(refPath, {
        nodes: [
          { name: 'TriNode', parent: -1, matrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1] },
        ],
        draws: [{ node: 0, material: 0, first: 0, count: 3, min: [0, 0, 0], max: [1, 1, 0] }],
        materials: [
          {
            name: 'Clay',
            factors: [0.8, 0.4, 0.2, 1, 0, 0, 0, 0.65, 0.1, 1, 0],
            maps: [-1, -1, -1],
            blend: false,
            both: false,
          },
        ],
        vertices: [verts],
        indices: [new Uint32Array([0, 1, 2])],
        textures: [],
      });
      const expected = readFileSync(refPath);
      assert.equal(Buffer.compare(Buffer.from(res.bytes), expected), 0);
    } finally {
      rmSync(tmp, { recursive: true, force: true });
    }
  });

  test('handles untextured non-indexed geometry, generated flat normals, default material and vertex colours', async () => {
    const bin = new BinaryBuilder();
    // Two non-indexed triangles forming a bent corner (different face normals)
    const pos = bin.append(
      new Float32Array([
        0,
        0,
        0,
        1,
        0,
        0,
        0,
        1,
        0, // +Z face
        0,
        0,
        0,
        0,
        1,
        0,
        0,
        0,
        1, // +X face
      ]),
    );
    const colRgb = bin.append(
      new Uint8Array([255, 0, 0, 0, 255, 0, 0, 0, 255, 128, 128, 128, 255, 255, 0, 0, 255, 255]),
    );
    const buf = bin.finish();

    const glb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        meshes: [{ primitives: [{ attributes: { POSITION: 0, COLOR_0: 1 } }] }],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...colRgb },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 6, type: 'VEC3' },
          { bufferView: 1, componentType: 5121, count: 6, type: 'VEC3', normalized: true },
        ],
      },
      buf,
    );

    const res = await packGlb(glb);
    assert.deepEqual(res.stats, { vertices: 6, triangles: 2, materials: 1 });
    const parsed = parseAndValidateScene001(res.bytes);
    assert.equal(parsed.materials[0].name, 'Default');
    // Triangle 0 normal is +Z
    assert(Math.abs(parsed.vertices[5] - 1) < 1e-5);
    // Triangle 1 normal is +X
    assert(Math.abs(parsed.vertices[3 * 16 + 3] - 1) < 1e-5);
    // Vertex 0 color is red (1, 0, 0, 1)
    assert.deepEqual([...parsed.vertices.subarray(12, 16)], [1, 0, 0, 1]);
  });

  test('supports hierarchy with TRS, affine matrix, multiple primitives, mesh instancing and mirrored node', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const norm = bin.append(new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1]));
    const uv = bin.append(new Float32Array([0, 1, 1, 1, 0, 0]));
    const idx = bin.append(new Uint16Array([0, 1, 2]));
    const buf = bin.finish();

    const s = Math.SQRT1_2; // 90 deg rotation around +Y: [0, sin(45), 0, cos(45)]
    const glb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [
          {
            name: 'Root',
            translation: [1, 2, 3],
            rotation: [0, s, 0, s],
            scale: [2, 2, 2],
            children: [1, 2],
          },
          {
            name: 'MatrixChild',
            matrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0.5, 0, 1],
            mesh: 0,
          },
          {
            name: 'MirroredChild',
            scale: [-1, 1, 1],
            mesh: 0,
          },
        ],
        materials: [
          { name: 'MatA', pbrMetallicRoughness: { baseColorFactor: [1, 0, 0, 1] } },
          {
            name: 'MatB',
            pbrMetallicRoughness: { baseColorFactor: [0, 0, 1, 1] },
            doubleSided: true,
          },
        ],
        meshes: [
          {
            primitives: [
              { attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 },
              { attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 1 },
            ],
          },
        ],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...norm },
          { buffer: 0, ...uv },
          { buffer: 0, ...idx },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 2, componentType: 5126, count: 3, type: 'VEC2' },
          { bufferView: 3, componentType: 5123, count: 3, type: 'SCALAR' },
        ],
      },
      buf,
    );

    const res = await packGlb(glb);
    const parsed = parseAndValidateScene001(res.bytes);
    assert.equal(parsed.draws.length, 4);
    assert.equal(res.stats.triangles, 4);
    assert.equal(res.stats.materials, 2);
    // Unmirror helper node appended for MirroredChild
    assert.equal(parsed.nodes.length, 4);
    assert.equal(parsed.nodes[3].name, 'MirroredChild~unmirror');
    assert.equal(parsed.nodes[3].parent, 2);
    // The quad has V decreasing along +Y. glTF tangent-space green points up the image.
    assert(Math.abs(parsed.vertices[8] - 1) < 1e-5);
    assert.equal(parsed.vertices[11], 1);
    // Mirrored draw reversed winding & negated X and tangent.w
    const mirroredDraw = parsed.draws[2];
    const mv0 = parsed.indices[mirroredDraw.first];
    const mv1 = parsed.indices[mirroredDraw.first + 1];
    const mv2 = parsed.indices[mirroredDraw.first + 2];
    // Original (0,1,2) -> mirrored (0,2,1)
    assert.equal(parsed.vertices[mv0 * 16], 0);
    assert.equal(parsed.vertices[mv1 * 16 + 1], 1); // vertex 2 has y=1
    assert.equal(parsed.vertices[mv2 * 16], -1); // vertex 1 had x=1, now -1
    assert.equal(parsed.vertices[mv0 * 16 + 11], -1); // flipped handedness from +1 to -1
  });

  test('supports interleaved buffers, byteOffset, normalized UINT16 UVs, sparse overlay, TRIANGLE_STRIP and TRIANGLE_FAN', async () => {
    const bin = new BinaryBuilder();
    // Interleaved 4-vertex quad: POSITION (12B) + NORMAL (12B) + TEXCOORD_0 UINT16 norm (4B) = 28B stride
    const stride = 28;
    const interBuf = new ArrayBuffer(4 * stride);
    const idv = new DataView(interBuf);
    const quad = [
      [-0.5, -0.5, 0, 0, 0, 1, 0, 65535],
      [0.5, -0.5, 0, 0, 0, 1, 65535, 65535],
      [-0.5, 0.5, 0, 0, 0, 1, 0, 0],
      [0.5, 0.5, 0, 0, 0, 1, 65535, 0],
    ];
    for (let i = 0; i < 4; i++) {
      const b = i * stride;
      idv.setFloat32(b + 0, quad[i][0], true);
      idv.setFloat32(b + 4, quad[i][1], true);
      idv.setFloat32(b + 8, quad[i][2], true);
      idv.setFloat32(b + 12, quad[i][3], true);
      idv.setFloat32(b + 16, quad[i][4], true);
      idv.setFloat32(b + 20, quad[i][5], true);
      idv.setUint16(b + 24, quad[i][6], true);
      idv.setUint16(b + 26, quad[i][7], true);
    }
    const interView = bin.append(new Uint8Array(interBuf));
    // Sparse override moving vertex 3 Z from 0 to 0.25
    const spIdx = bin.append(new Uint8Array([3]));
    const spVal = bin.append(new Float32Array([0.5, 0.5, 0.25]));
    const stripIdx = bin.append(new Uint8Array([0, 1, 2, 3]));
    const fanIdx = bin.append(new Uint8Array([0, 1, 3, 2]));
    const buf = bin.finish();

    const glb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [{ name: 'Quad', mesh: 0 }],
        meshes: [
          {
            primitives: [
              { mode: 5, attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3 },
              { mode: 6, attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 4 },
            ],
          },
        ],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...interView, byteStride: stride },
          { buffer: 0, ...spIdx },
          { buffer: 0, ...spVal },
          { buffer: 0, ...stripIdx },
          { buffer: 0, ...fanIdx },
        ],
        accessors: [
          {
            bufferView: 0,
            byteOffset: 0,
            componentType: 5126,
            count: 4,
            type: 'VEC3',
            sparse: {
              count: 1,
              indices: { bufferView: 1, componentType: 5121 },
              values: { bufferView: 2 },
            },
          },
          { bufferView: 0, byteOffset: 12, componentType: 5126, count: 4, type: 'VEC3' },
          {
            bufferView: 0,
            byteOffset: 24,
            componentType: 5123,
            count: 4,
            type: 'VEC2',
            normalized: true,
          },
          { bufferView: 3, componentType: 5121, count: 4, type: 'SCALAR' },
          { bufferView: 4, componentType: 5121, count: 4, type: 'SCALAR' },
        ],
      },
      buf,
    );

    const res = await packGlb(glb);
    assert.deepEqual(res.warnings, []);
    assert.equal(res.stats.triangles, 4); // 2 from strip + 2 from fan
    const parsed = parseAndValidateScene001(res.bytes);
    // Sparse override applied to vertex 3 Z
    assert.equal(parsed.vertices[3 * 16 + 2], 0.25);
    // UV normalized to exact 1.0
    assert.equal(parsed.vertices[0 * 16 + 7], 1);
    assert.equal(parsed.vertices[3 * 16 + 6], 1);
    // Strip indices: (0,1,2) and (1,3,2)
    assert.deepEqual([...parsed.indices.subarray(0, 6)], [0, 1, 2, 1, 3, 2]);
  });

  test('packs embedded PNG & JPEG PBR textures, ORM combination, colour-space splitting, alpha modes, emissive strength and KHR_texture_transform', async () => {
    // 4x4 RGBA albedo PNG with semi-transparent alpha = 128
    const albedoRgba = new Uint8Array(4 * 4 * 4);
    for (let i = 0; i < 16; i++) {
      albedoRgba[i * 4 + 0] = 200;
      albedoRgba[i * 4 + 1] = 100;
      albedoRgba[i * 4 + 2] = 50;
      albedoRgba[i * 4 + 3] = 128;
    }
    const albedoPng = makePng(4, 4, albedoRgba);

    // 4x4 metallic-roughness PNG (R=0 garbage, G=180 roughness, B=64 metallic)
    const mrRgba = new Uint8Array(4 * 4 * 4);
    for (let i = 0; i < 16; i++) {
      mrRgba[i * 4 + 0] = 0;
      mrRgba[i * 4 + 1] = 180;
      mrRgba[i * 4 + 2] = 64;
      mrRgba[i * 4 + 3] = 255;
    }
    const mrPng = makePng(4, 4, mrRgba);

    // 2x2 separate occlusion PNG (R=100)
    const aoRgba = new Uint8Array(2 * 2 * 4);
    for (let i = 0; i < 4; i++) {
      aoRgba[i * 4 + 0] = 100;
      aoRgba[i * 4 + 1] = 0;
      aoRgba[i * 4 + 2] = 0;
      aoRgba[i * 4 + 3] = 255;
    }
    const aoPng = makePng(2, 2, aoRgba);

    // 4x2 JPEG normal map
    const normalJpeg = makeMinimalJpeg(4, 2);
    const normalRgba = new Uint8ClampedArray(4 * 2 * 4);
    for (let i = 0; i < 8; i++) {
      normalRgba[i * 4 + 0] = 128;
      normalRgba[i * 4 + 1] = 128;
      normalRgba[i * 4 + 2] = 255;
      normalRgba[i * 4 + 3] = 255;
    }

    const bin = new BinaryBuilder();
    const bPos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const bNorm = bin.append(new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1]));
    const bUv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const bIdx = bin.append(new Uint16Array([0, 1, 2]));
    const bAlbedo = bin.append(albedoPng);
    const bMr = bin.append(mrPng);
    const bAo = bin.append(aoPng);
    const bNormal = bin.append(normalJpeg);
    const buf = bin.finish();

    const uvXform = { offset: [0.25, 0.5], scale: [2, 3], rotation: 0 };
    const glb = buildGlb(
      {
        asset: { version: '2.0' },
        extensionsUsed: ['KHR_materials_emissive_strength', 'KHR_texture_transform'],
        scenes: [{ nodes: [0] }],
        nodes: [{ name: 'PbrMesh', mesh: 0 }],
        images: [
          { name: 'Albedo', bufferView: 4, mimeType: 'image/png' },
          { name: 'MR', bufferView: 5, mimeType: 'image/png' },
          { name: 'AO', bufferView: 6, mimeType: 'image/png' },
          { name: 'Norm', bufferView: 7, mimeType: 'image/jpeg' },
        ],
        textures: [{ source: 0 }, { source: 1 }, { source: 2 }, { source: 3 }],
        materials: [
          {
            // Material 0: Opaque with combined AO (2x2, strength 0.5) + MR (4x4) + JPEG normal + emissive strength + UV transform
            name: 'Steel',
            pbrMetallicRoughness: {
              baseColorTexture: { index: 0, extensions: { KHR_texture_transform: uvXform } },
              metallicRoughnessTexture: {
                index: 1,
                extensions: { KHR_texture_transform: uvXform },
              },
              roughnessFactor: 0.8,
              metallicFactor: 0.9,
            },
            normalTexture: { index: 3, scale: 1.5, extensions: { KHR_texture_transform: uvXform } },
            occlusionTexture: {
              index: 2,
              strength: 0.5,
              extensions: { KHR_texture_transform: uvXform },
            },
            emissiveFactor: [0.5, 0.25, 0],
            extensions: { KHR_materials_emissive_strength: { emissiveStrength: 4 } },
          },
          {
            // Material 1: MASK with MR-only (must fill ORM red channel with 255!) and shares image 0 as albedo with preserved alpha
            name: 'Cutout',
            alphaMode: 'MASK',
            alphaCutoff: 0.4,
            doubleSided: true,
            pbrMetallicRoughness: {
              baseColorTexture: { index: 0 },
              metallicRoughnessTexture: { index: 1 },
            },
          },
          {
            // Material 2: BLEND using image 0 as BOTH baseColor (sRGB) and occlusionTexture (linear ORM) -> must split colour spaces.
            name: 'Glass',
            alphaMode: 'BLEND',
            pbrMetallicRoughness: {
              baseColorTexture: { index: 0 },
              baseColorFactor: [1, 1, 1, 0.6],
            },
            occlusionTexture: { index: 0, strength: 1 },
          },
        ],
        meshes: [
          {
            primitives: [
              { attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 },
              { attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 1 },
              { attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 2 },
            ],
          },
        ],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...bPos },
          { buffer: 0, ...bNorm },
          { buffer: 0, ...bUv },
          { buffer: 0, ...bIdx },
          { buffer: 0, ...bAlbedo },
          { buffer: 0, ...bMr },
          { buffer: 0, ...bAo },
          { buffer: 0, ...bNormal },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 2, componentType: 5126, count: 3, type: 'VEC2' },
          { bufferView: 3, componentType: 5123, count: 3, type: 'SCALAR' },
        ],
      },
      buf,
    );

    const jpegPixels = new Map([['4x2', { width: 4, height: 2, data: normalRgba }]]);
    await withMockBrowserImageEnv(
      async (tracker) => {
        const res = await packGlb(glb);
        assert.deepEqual(res.warnings, []);
        assert.equal(tracker.decodeCalls, 4); // each of 4 images decoded once
        assert.equal(tracker.closedBitmaps, 4); // every bitmap closed
        assert.equal(tracker.canvasType, 'offscreen');

        const parsed = parseAndValidateScene001(res.bytes);
        assert.equal(parsed.materials.length, 3);

        // Material 0: Steel
        const steel = parsed.materials[0];
        assert.equal(steel.factors[4], 2); // emissive 0.5 * 4
        assert.equal(steel.factors[5], 1); // emissive 0.25 * 4
        assert.equal(steel.factors[9], 1.5); // normalScale
        assert.equal(steel.blend, false);
        assert.equal(steel.both, false);
        // Opaque albedo forced alpha to 255
        const steelAlbedo = parsed.textures[steel.maps[0]];
        assert.equal(steelAlbedo.format, 1);
        assert.equal(steelAlbedo.levels, 3); // 4x4 -> 2x2 -> 1x1
        assert.equal(steelAlbedo.mips[0][3], 255);
        // JPEG normal map linear RGBA8, 4x2 -> 2x1 -> 1x1 (3 levels)
        const steelNorm = parsed.textures[steel.maps[1]];
        assert.equal(steelNorm.format, 0);
        assert.equal(steelNorm.width, 4);
        assert.equal(steelNorm.height, 2);
        assert.equal(steelNorm.levels, 3);
        // Combined ORM (4x4): R = round(255*(1 - 0.5*(1 - 100/255))) = 178, G=180, B=64
        const steelOrm = parsed.textures[steel.maps[2]];
        assert.equal(steelOrm.format, 0);
        assert.equal(steelOrm.width, 4);
        assert.equal(steelOrm.height, 4);
        assert(Math.abs(steelOrm.mips[0][0] - 178) <= 1);
        assert.equal(steelOrm.mips[0][1], 180);
        assert.equal(steelOrm.mips[0][2], 64);
        assert.equal(steelOrm.mips[0][3], 255);
        // UV transform on primitive 0 vertex 1 (1, 0) -> (0.25 + 2*1, 0.5) = (2.25, 0.5)
        assert.equal(parsed.vertices[1 * 16 + 6], 2.25);
        assert.equal(parsed.vertices[1 * 16 + 7], 0.5);

        // Material 1: Cutout
        const cutout = parsed.materials[1];
        assert.equal(cutout.both, true);
        assert.equal(cutout.blend, false);
        assert(Math.abs(cutout.factors[10] - 0.4) < 1e-6);
        // Non-opaque albedo keeps alpha=128
        assert.equal(parsed.textures[cutout.maps[0]].mips[0][3], 128);
        // MR-only ORM sets R=255 even though source MR had R=0.
        const cutoutOrm = parsed.textures[cutout.maps[2]];
        assert.equal(cutoutOrm.mips[0][0], 255);
        assert.equal(cutoutOrm.mips[0][1], 180);
        assert.equal(cutoutOrm.mips[0][2], 64);

        // Material 2: Glass (shared albedo/AO image split cleanly)
        const glass = parsed.materials[2];
        assert.equal(glass.blend, true);
        assert.equal(glass.factors[10], 0);
        assert.equal(parsed.textures[glass.maps[0]].format, 1);
        assert.equal(parsed.textures[glass.maps[2]].format, 0);
        assert.notEqual(glass.maps[0], glass.maps[2]);
        assert.equal(parsed.textures[glass.maps[2]].mips[0][0], 200);
        assert.equal(parsed.textures[glass.maps[2]].mips[0][1], 255);
        assert.equal(parsed.textures[glass.maps[2]].mips[0][2], 255);
      },
      { jpegPixels },
    );

    // Also verify document.createElement('canvas') fallback when OffscreenCanvas is absent
    await withMockBrowserImageEnv(
      async (tracker) => {
        const res = await packGlb(glb);
        assert.equal(tracker.canvasType, 'document');
        parseAndValidateScene001(res.bytes);
      },
      { jpegPixels, useDocumentCanvas: true },
    );
  });

  test('decodes PNG straight non-premultiplied bytes via ImageDecoder (BGRA/BGRX/RGBX + offset/stride) while keeping JPEG canvas fallback', async () => {
    // Verified Chromium vector: straight RGBA [22,67,255,0, 131,117,43,32] -> native BGRA [255,67,22,0, 43,117,131,32]
    const straightBgraSource = new Uint8Array([22, 67, 255, 0, 131, 117, 43, 32]);
    const pngBgra = makePng(2, 1, straightBgraSource);
    const pngBgrx = makePng(2, 1, new Uint8Array([10, 20, 30, 0, 40, 50, 60, 0]));
    const pngRgbx = makePng(2, 1, new Uint8Array([77, 88, 99, 0, 11, 22, 33, 0]));
    const jpgMr = makeMinimalJpeg(2, 1);

    const b = new BinaryBuilder();
    const vPos = b.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const vUv = b.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const vPngBgra = b.append(pngBgra);
    const vPngBgrx = b.append(pngBgrx);
    const vPngRgbx = b.append(pngRgbx);
    const vJpg = b.append(jpgMr);
    const buf = b.finish();

    const glb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        images: [
          { name: 'ZeroAlphaNormal', bufferView: 2, mimeType: 'image/png' },
          { name: 'OpaqueBgrxAlbedo', bufferView: 3, mimeType: 'image/png' },
          { name: 'OpaqueRgbxAlbedo', bufferView: 4, mimeType: 'image/png' },
          { name: 'JpegMR', bufferView: 5, mimeType: 'image/jpeg' },
        ],
        textures: [{ source: 0 }, { source: 1 }, { source: 2 }, { source: 3 }],
        materials: [
          {
            name: 'StraightPng',
            alphaMode: 'BLEND',
            pbrMetallicRoughness: {
              baseColorTexture: { index: 1 },
              metallicRoughnessTexture: { index: 3 },
            },
            normalTexture: { index: 0 },
          },
          {
            name: 'RgbxPng',
            alphaMode: 'BLEND',
            pbrMetallicRoughness: {
              baseColorTexture: { index: 2 },
            },
          },
        ],
        meshes: [
          {
            primitives: [
              { attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 0 },
              { attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 1 },
            ],
          },
        ],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...vPos },
          { buffer: 0, ...vUv },
          { buffer: 0, ...vPngBgra },
          { buffer: 0, ...vPngBgrx },
          { buffer: 0, ...vPngRgbx },
          { buffer: 0, ...vJpg },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
        ],
      },
      buf,
    );

    const prevImageDecoder = globalThis.ImageDecoder;
    const decoderStats = { created: 0, closedDecoders: 0, closedFrames: 0 };
    const jpegPixels = new Map([
      [
        '2x1',
        { width: 2, height: 1, data: new Uint8ClampedArray([0, 120, 60, 255, 0, 120, 60, 255]) },
      ],
    ]);

    globalThis.ImageDecoder = class MockImageDecoder {
      constructor(init) {
        assert.equal(init.type, 'image/png');
        assert.equal(init.colorSpaceConversion, 'none');
        assert(init.data instanceof Uint8Array);
        this._raw = init.data;
        decoderStats.created++;
      }
      async decode() {
        const decoded = decodeTestPng(this._raw);
        const firstR = decoded.data[0];
        const format = firstR === 22 ? 'BGRA' : firstR === 10 ? 'BGRX' : 'RGBX';
        // Non-zero plane offset (8 bytes) + padded stride (12 bytes for 2px row)
        const offset = 8;
        const stride = decoded.width * 4 + 4;
        const total = offset + decoded.height * stride;
        const nativePixels = new Uint8Array(total).fill(0xaa);
        const swapRB = format === 'BGRA' || format === 'BGRX';
        const isX = format === 'BGRX' || format === 'RGBX';
        for (let y = 0; y < decoded.height; y++) {
          for (let x = 0; x < decoded.width; x++) {
            const s = (y * decoded.width + x) * 4;
            const d = offset + y * stride + x * 4;
            nativePixels[d + 0] = swapRB ? decoded.data[s + 2] : decoded.data[s + 0];
            nativePixels[d + 1] = decoded.data[s + 1];
            nativePixels[d + 2] = swapRB ? decoded.data[s + 0] : decoded.data[s + 2];
            nativePixels[d + 3] = isX ? 0 : decoded.data[s + 3];
          }
        }
        return {
          image: {
            codedWidth: decoded.width,
            codedHeight: decoded.height,
            format,
            allocationSize(...args) {
              assert.equal(args.length, 0, 'Must use original format without options');
              return total;
            },
            async copyTo(dst, ...rest) {
              assert.equal(rest.length, 0, 'copyTo must not pass { format: "RGBA" }');
              assert(dst instanceof Uint8Array && dst.byteLength >= total);
              dst.set(nativePixels, 0);
              return [{ offset, stride }];
            },
            close() {
              decoderStats.closedFrames++;
            },
          },
        };
      }
      close() {
        decoderStats.closedDecoders++;
      }
    };

    try {
      await withMockBrowserImageEnv(
        async (tracker) => {
          const res = await packGlb(glb);
          assert.deepEqual(res.warnings, []);
          // Three PNGs went through ImageDecoder; only the 1 JPEG used createImageBitmap + Canvas
          assert.equal(decoderStats.created, 3);
          assert.equal(decoderStats.closedDecoders, 3);
          assert.equal(decoderStats.closedFrames, 3);
          assert.equal(tracker.decodeCalls, 1);
          assert.equal(tracker.closedBitmaps, 1);

          const parsed = parseAndValidateScene001(res.bytes);
          const mat0 = parsed.materials[0];
          const mat1 = parsed.materials[1];
          // Normal PNG (BGRA): straight RGB under zero alpha [22,67,255,0, 131,117,43,32] preserved bit-for-bit
          const normalTex = parsed.textures[mat0.maps[1]];
          assert.deepEqual([...normalTex.mips[0]], [22, 67, 255, 0, 131, 117, 43, 32]);
          // Albedo PNG (BGRX, BLEND): B/R swapped and X alpha forced to 255
          const bgrxTex = parsed.textures[mat0.maps[0]];
          assert.deepEqual([...bgrxTex.mips[0]], [10, 20, 30, 255, 40, 50, 60, 255]);
          // Albedo PNG (RGBX, BLEND): RGB preserved and X alpha forced to 255
          const rgbxTex = parsed.textures[mat1.maps[0]];
          assert.deepEqual([...rgbxTex.mips[0]], [77, 88, 99, 255, 11, 22, 33, 255]);
          // JPEG MR decoded through Canvas fallback into ORM (R=255, G=120, B=60, A=255)
          const ormTex = parsed.textures[mat0.maps[2]];
          assert.deepEqual([...ormTex.mips[0].subarray(0, 4)], [255, 120, 60, 255]);
        },
        { jpegPixels },
      );
    } finally {
      globalThis.ImageDecoder = prevImageDecoder;
    }
  });

  test('emits clear warnings for unsupported optional features without failing valid triangles', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const png = makePng(2, 2, new Uint8Array(16).fill(255));
    const img = bin.append(png);
    const buf = bin.finish();

    const glb = buildGlb(
      {
        asset: { version: '2.0' },
        extensionsUsed: ['KHR_materials_unlit'],
        animations: [{ channels: [], samplers: [] }],
        skins: [{ joints: [0] }],
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        samplers: [{ wrapS: 33071, wrapT: 33071, magFilter: 9728 }],
        images: [{ bufferView: 2, mimeType: 'image/png' }],
        textures: [{ source: 0, sampler: 0 }],
        materials: [
          {
            name: 'UnlitMat',
            pbrMetallicRoughness: { baseColorTexture: { index: 0 } },
            emissiveTexture: { index: 0 },
            extensions: { KHR_materials_unlit: {} },
          },
        ],
        meshes: [
          {
            primitives: [
              { mode: 1, attributes: { POSITION: 0 } }, // LINES -> skipped with warning
              { mode: 4, attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 0 }, // TRIANGLES -> kept
            ],
          },
        ],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...uv },
          { buffer: 0, ...img },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
        ],
      },
      buf,
    );

    await withMockBrowserImageEnv(async () => {
      const res = await packGlb(glb);
      parseAndValidateScene001(res.bytes);
      assert(res.warnings.some((w) => /animation/i.test(w)));
      assert(res.warnings.some((w) => /skin/i.test(w)));
      assert(res.warnings.some((w) => /emissiveTexture/i.test(w)));
      assert(res.warnings.some((w) => /KHR_materials_unlit/i.test(w)));
      assert(res.warnings.some((w) => /non-triangle/i.test(w)));
      assert(res.warnings.some((w) => /sampler/i.test(w)));
    });
  });

  test('preserves optional occlusionTexture fallback on differing UV set or absent UV while rejecting required map UV mismatches', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const png = makePng(2, 2, new Uint8Array(16).fill(200));
    const img = bin.append(png);
    const buf = bin.finish();

    const makeMatGlb = (material, attributes = { POSITION: 0, TEXCOORD_0: 1 }, extensionsUsed) =>
      buildGlb(
        {
          asset: { version: '2.0' },
          ...(extensionsUsed ? { extensionsUsed } : {}),
          scenes: [{ nodes: [0] }],
          nodes: [{ mesh: 0 }],
          images: [{ bufferView: 2, mimeType: 'image/png' }],
          textures: [{ source: 0 }],
          materials: [material],
          meshes: [{ primitives: [{ attributes, material: 0 }] }],
          buffers: [{ byteLength: buf.byteLength }],
          bufferViews: [
            { buffer: 0, ...pos },
            { buffer: 0, ...uv },
            { buffer: 0, ...img },
          ],
          accessors: [
            { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
            { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
          ],
        },
        buf,
      );

    await withMockBrowserImageEnv(async () => {
      // Optional AO on UV1 while albedo is on UV0 -> warns and drops optional AO cleanly
      const aoDiffUv = makeMatGlb({
        name: 'DiffAo',
        pbrMetallicRoughness: { baseColorTexture: { index: 0, texCoord: 0 } },
        occlusionTexture: { index: 0, texCoord: 1 },
      });
      const resDiffAo = await packGlb(aoDiffUv);
      const parsedDiffAo = parseAndValidateScene001(resDiffAo.bytes);
      assert(parsedDiffAo.materials[0].maps[0] >= 0);
      assert.equal(parsedDiffAo.materials[0].maps[2], -1);
      assert(resDiffAo.warnings.some((w) => /occlusionTexture/i.test(w)));

      // Optional AO-only material on primitive lacking TEXCOORD_0 -> warns and defaults UV
      const aoOnlyNoUv = makeMatGlb(
        { name: 'AoOnly', occlusionTexture: { index: 0 } },
        { POSITION: 0 },
      );
      const resAoOnly = await packGlb(aoOnlyNoUv);
      parseAndValidateScene001(resAoOnly.bytes);
      assert(resAoOnly.warnings.some((w) => /optional occlusionTexture/i.test(w)));

      // Required maps (albedo vs normal) on different UV sets -> reject with actionable guidance
      const diffPrimaryUv = makeMatGlb({
        name: 'BadUvSplit',
        pbrMetallicRoughness: { baseColorTexture: { index: 0, texCoord: 0 } },
        normalTexture: { index: 0, texCoord: 1 },
      });
      await assert.rejects(packGlb(diffPrimaryUv), /bake all material maps into one UV set/i);

      // Required maps (albedo vs metallicRoughness) with differing KHR_texture_transform -> reject
      const diffTransform = makeMatGlb(
        {
          name: 'BadTransform',
          pbrMetallicRoughness: {
            baseColorTexture: {
              index: 0,
              extensions: { KHR_texture_transform: { scale: [2, 2] } },
            },
            metallicRoughnessTexture: { index: 0 },
          },
        },
        { POSITION: 0, TEXCOORD_0: 1 },
        ['KHR_texture_transform'],
      );
      await assert.rejects(packGlb(diffTransform), /bake all material maps into one UV set/i);

      // Missing TEXCOORD_0 for required baseColorTexture -> reject with actionable guidance
      const missingReqUv = makeMatGlb(
        { name: 'NoUv', pbrMetallicRoughness: { baseColorTexture: { index: 0 } } },
        { POSITION: 0 },
      );
      await assert.rejects(packGlb(missingReqUv), /missing TEXCOORD_0.*one UV set/i);
    });
  });

  test('splits UV-mirrored seam corners into separate tangent frames while leaving unmirrored and authored-tangent meshes unchanged', async () => {
    const positions = new Float32Array([
      -1, 0, 0, // 0: left bottom
      0, 0, 0, // 1: seam bottom
      1, 0, 0, // 2: right bottom
      -1, 1, 0, // 3: left top
      0, 1, 0, // 4: seam top
      1, 1, 0, // 5: right top
    ]);
    const normals = new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1]);
    // Symmetric diagonals across x=0 with consistent +Z CCW winding on all 4 triangles
    const stripIndices = new Uint16Array([0, 1, 4, 0, 4, 3, 1, 2, 4, 2, 5, 4]);
    const normalRgba = new Uint8Array(2 * 2 * 4);
    for (let i = 0; i < 4; i++) {
      normalRgba[i * 4 + 0] = 128;
      normalRgba[i * 4 + 1] = 128;
      normalRgba[i * 4 + 2] = 255;
      normalRgba[i * 4 + 3] = 255;
    }
    const normalPng = makePng(2, 2, normalRgba);

    const makeStripGlb = ({ uvs, tangents = null, points = positions, mode = 4, flat = false, reflect = false }) => {
      const bin = new BinaryBuilder();
      const bPos = bin.append(points);
      const bNorm = bin.append(normals);
      const bUv = bin.append(uvs);
      const bIdx = bin.append(stripIndices);
      const bImg = bin.append(normalPng);
      const bufferViews = [
        { buffer: 0, ...bPos },
        { buffer: 0, ...bNorm },
        { buffer: 0, ...bUv },
        { buffer: 0, ...bIdx },
        { buffer: 0, ...bImg },
      ];
      const accessors = [
        { bufferView: 0, componentType: 5126, count: points.length / 3, type: 'VEC3' },
        { bufferView: 1, componentType: 5126, count: points.length / 3, type: 'VEC3' },
        { bufferView: 2, componentType: 5126, count: points.length / 3, type: 'VEC2' },
        { bufferView: 3, componentType: 5123, count: 12, type: 'SCALAR' },
      ];
      const attributes = { POSITION: 0, TEXCOORD_0: 2 };
      if (!flat) attributes.NORMAL = 1;
      if (tangents) {
        const bTan = bin.append(tangents);
        const bvIdx = bufferViews.length;
        bufferViews.push({ buffer: 0, ...bTan });
        const accIdx = accessors.length;
        accessors.push({ bufferView: bvIdx, componentType: 5126, count: points.length / 3, type: 'VEC4' });
        attributes.TANGENT = accIdx;
      }
      const buf = bin.finish();
      return buildGlb(
        {
          asset: { version: '2.0' },
          scenes: [{ nodes: [0] }],
          nodes: [{ name: 'Strip', mesh: 0, scale: reflect ? [-1, 1, 1] : undefined }],
          images: [{ name: 'Normal', bufferView: 4, mimeType: 'image/png' }],
          textures: [{ source: 0 }],
          materials: [{ name: 'NormalMapped', normalTexture: { index: 0 } }],
          meshes: [{ primitives: [{ attributes, mode, indices: mode === 4 ? 3 : undefined, material: 0 }] }],
          buffers: [{ byteLength: buf.byteLength }],
          bufferViews,
          accessors,
        },
        buf,
      );
    };

    const unmirroredUvs = new Float32Array([0, 0, 0.5, 0, 1, 0, 0, 1, 0.5, 1, 1, 1]);
    const identityTangents = new Float32Array([
      1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1,
    ]);
    // Symmetric strip u = abs(x), v = y: shared seam vertices (1, 4) have opposite UV handedness on left vs right
    const mirroredUvs = new Float32Array([1, 0, 0, 0, 1, 0, 1, 1, 0, 1, 1, 1]);
    const authoredTangents = new Float32Array([
      -1, 0, 0, -1, 0, 1, 0, -1, 1, 0, 0, 1, -1, 0, 0, -1, 0, 1, 0, 1, 1, 0, 0, 1,
    ]);

    await withMockBrowserImageEnv(async () => {
      // 1. Identity / no UV mirror: unchanged indexed topology and byte-identical to authored (1,0,0,-1) tangents
      const unmirroredRes = await packGlb(makeStripGlb({ uvs: unmirroredUvs }));
      const unmirroredAuthoredRes = await packGlb(
        makeStripGlb({ uvs: unmirroredUvs, tangents: identityTangents }),
      );
      assert.deepEqual(unmirroredRes.warnings, []);
      assert.deepEqual(unmirroredRes.stats, { vertices: 6, triangles: 4, materials: 1 });
      const unmirroredParsed = parseAndValidateScene001(unmirroredRes.bytes);
      assert.deepEqual([...unmirroredParsed.indices], [...stripIndices]);
      for (let i = 0; i < 6; i++) {
        const o = i * 16;
        assert(Math.abs(unmirroredParsed.vertices[o + 8] - 1) < 1e-5);
        assert(Math.abs(unmirroredParsed.vertices[o + 9]) < 1e-5);
        assert(Math.abs(unmirroredParsed.vertices[o + 10]) < 1e-5);
        assert.equal(unmirroredParsed.vertices[o + 11], -1);
      }
      assert.equal(
        Buffer.compare(Buffer.from(unmirroredRes.bytes), Buffer.from(unmirroredAuthoredRes.bytes)),
        0,
      );

      // Blender exports V = 1 - v while retaining bitangent_sign. Here increasing
      // image height points along -Y. Reconstruct the direction, including for
      // generated flat normals and negative determinant nodes.
      for (const flat of [false, true]) {
        for (const reflect of [false, true]) {
          const input = makeStripGlb({ uvs: mirroredUvs, flat, reflect });
          const mesh = parseAndValidateScene001((await packGlb(input)).bytes);
          const start = mesh.draws[0].first;
          for (const index of mesh.indices.slice(start, start + stripIndices.length)) {
            const v = mesh.vertices.subarray(index * 16, index * 16 + 16);
            const greenY = (v[5] * v[8] - v[3] * v[10]) * v[11];
            assert.equal(greenY, -1, `Image-up normal, flat=${flat}, reflected=${reflect}`);
          }
        }
      }

      // 2. Authored TANGENT on the mirrored UV strip: preserved verbatim without splitting
      const authoredRes = await packGlb(
        makeStripGlb({ uvs: mirroredUvs, tangents: authoredTangents }),
      );
      assert.deepEqual(authoredRes.warnings, []);
      assert.deepEqual(authoredRes.stats, { vertices: 6, triangles: 4, materials: 1 });
      const authoredParsed = parseAndValidateScene001(authoredRes.bytes);
      assert.deepEqual([...authoredParsed.indices], [...stripIndices]);
      for (let i = 0; i < 6; i++) {
        const o = i * 16;
        assert(Math.abs(authoredParsed.vertices[o + 8] - authoredTangents[i * 4]) < 1e-5);
        assert(Math.abs(authoredParsed.vertices[o + 9] - authoredTangents[i * 4 + 1]) < 1e-5);
        assert(Math.abs(authoredParsed.vertices[o + 10] - authoredTangents[i * 4 + 2]) < 1e-5);
        assert.equal(authoredParsed.vertices[o + 11], authoredTangents[i * 4 + 3]);
      }

      // Strip and fan expansion also creates shared corners without an index accessor.
      for (const [mode, points, uv] of [
        [5, [0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0], [0, 0, 1, 0, 0, 1, 0, 0]],
        [6, [0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0], [0, 0, 1, 0, 0, 1, 1, 0]],
      ]) {
        const input = makeStripGlb({ mode, points: new Float32Array(points), uvs: new Float32Array(uv) });
        const result = await packGlb(input);
        assert.equal(result.stats.vertices, 6);
        const mesh = parseAndValidateScene001(result.bytes);
        assert.deepEqual(Array.from(mesh.indices, i => mesh.vertices[16 * i + 11]), [-1, -1, -1, 1, 1, 1]);
      }

      // 3. UV-mirrored seam without TANGENT: every triangle corner must get its side's UV tangent frame
      const mirroredRes = await packGlb(makeStripGlb({ uvs: mirroredUvs }));
      assert.deepEqual(mirroredRes.warnings, []);
      assert.equal(mirroredRes.stats.triangles, 4);
      assert.equal(mirroredRes.stats.materials, 1);
      const mirroredParsed = parseAndValidateScene001(mirroredRes.bytes);
      assert.equal(mirroredParsed.draws.length, 1);
      assert(mirroredParsed.materials[0].maps[1] >= 0);

      assert.equal(mirroredRes.stats.vertices, 8);
      assert.equal(mirroredRes.report.stats.vertices, 8);
      const { indices, vertices } = mirroredParsed;
      const seam = new Map([[-1, new Set()], [1, new Set()]]);
      for (let t = 0; t < indices.length; t += 3) {
        const corners = indices.slice(t, t + 3);
        // Infer the patch from its centroid, independent of the vertex order.
        const side = Math.sign(corners.reduce((sum, i) => sum + vertices[16 * i], 0));
        assert.notEqual(side, 0);
        for (const i of corners) {
          const start = i * 16;
          const [x, y, z, nx, ny, nz, u, v, tx, ty, tz, tw] = vertices.subarray(start, start + 12);
          assert.deepEqual([z, nx, ny, nz, u, v], [0, 0, 0, 1, Math.abs(x), y]);
          assert.equal(tx, side, 'Tangent must follow increasing U on this side');
          assert(Math.abs(ty) < 1e-6 && Math.abs(tz) < 1e-6);
          assert.equal(tw, -side, 'Image up follows decreasing V on both sides of the seam');
          if (x === 0) seam.get(side).add(i);
        }
      }
      assert.equal(seam.get(-1).size, 2);
      assert.equal(seam.get(1).size, 2);
      for (const i of seam.get(-1)) assert(!seam.get(1).has(i));
    });
  });
});

describe('packGlb: rejection of malformed, unbounded and hostile inputs', () => {
  test('rejects invalid input types, bad headers, truncation, trailing bytes and >32MiB files', async () => {
    await assert.rejects(packGlb(null), /ArrayBuffer/);
    await assert.rejects(packGlb('not a buffer'), /ArrayBuffer/);
    await assert.rejects(packGlb(new ArrayBuffer(8)), /truncated/i);

    const valid = new Uint8Array(makeSimpleTriangleGlb());
    // Wrong magic
    const badMagic = valid.slice();
    badMagic[0] = 0x00;
    await assert.rejects(packGlb(badMagic.buffer), /magic/i);
    // Wrong version
    const badVer = valid.slice();
    new DataView(badVer.buffer).setUint32(4, 1, true);
    await assert.rejects(packGlb(badVer.buffer), /version/i);
    // Truncated body
    await assert.rejects(packGlb(valid.slice(0, valid.length - 4).buffer), /mismatch|truncated/i);
    // Trailing extra bytes
    const trailing = new Uint8Array(valid.length + 4);
    trailing.set(valid);
    await assert.rejects(packGlb(trailing.buffer), /mismatch/i);
    // Oversized > 32 MiB
    await assert.rejects(packGlb(new Uint8Array(32 * 1024 * 1024 + 1)), /32 MiB|maximum size/i);
  });

  test('rejects unsupported required extensions', async () => {
    const glb = buildGlb({
      asset: { version: '2.0' },
      extensionsUsed: ['KHR_draco_mesh_compression'],
      extensionsRequired: ['KHR_draco_mesh_compression'],
      scenes: [{ nodes: [] }],
    });
    await assert.rejects(packGlb(glb), /KHR_draco_mesh_compression/);
  });

  test('rejects external buffer and image URIs', async () => {
    const extBufGlb = buildGlb({
      asset: { version: '2.0' },
      scenes: [{ nodes: [0] }],
      nodes: [{ mesh: 0 }],
      meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
      buffers: [{ uri: 'external.bin', byteLength: 36 }],
      bufferViews: [{ buffer: 0, byteLength: 36 }],
      accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' }],
    });
    await assert.rejects(packGlb(extBufGlb), /External URI/i);

    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const buf = bin.finish();
    const extImgGlb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        images: [{ uri: 'https://example.com/tex.png' }],
        textures: [{ source: 0 }],
        materials: [{ pbrMetallicRoughness: { baseColorTexture: { index: 0 } } }],
        meshes: [{ primitives: [{ attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 0 }] }],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...uv },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
        ],
      },
      buf,
    );
    await assert.rejects(packGlb(extImgGlb), /External URI/i);
  });

  test('rejects scene graph cycles, self-loops and shared children', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const buf = bin.finish();
    const base = {
      asset: { version: '2.0' },
      meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
      buffers: [{ byteLength: buf.byteLength }],
      bufferViews: [{ buffer: 0, ...pos }],
      accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' }],
    };

    // Self-cycle
    await assert.rejects(
      packGlb(
        buildGlb({ ...base, scenes: [{ nodes: [0] }], nodes: [{ children: [0], mesh: 0 }] }, buf),
      ),
      /Cycle/i,
    );
    // 2-node closed cycle
    await assert.rejects(
      packGlb(
        buildGlb(
          {
            ...base,
            scenes: [{ nodes: [0] }],
            nodes: [{ children: [1], mesh: 0 }, { children: [0] }],
          },
          buf,
        ),
      ),
      /Cycle/i,
    );
    // Shared child (diamond)
    await assert.rejects(
      packGlb(
        buildGlb(
          {
            ...base,
            scenes: [{ nodes: [0, 1] }],
            nodes: [{ children: [2] }, { children: [2] }, { mesh: 0 }],
          },
          buf,
        ),
      ),
      /multiple parents/i,
    );
  });

  test('rejects invalid transforms (singular, projective, mixed matrix+TRS, bad quaternion, f32 overflow)', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const buf = bin.finish();
    const makeWithNode = (node) =>
      buildGlb(
        {
          asset: { version: '2.0' },
          scenes: [{ nodes: [0] }],
          nodes: [{ ...node, mesh: 0 }],
          meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
          buffers: [{ byteLength: buf.byteLength }],
          bufferViews: [{ buffer: 0, ...pos }],
          accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' }],
        },
        buf,
      );

    await assert.rejects(packGlb(makeWithNode({ scale: [0, 1, 1] })), /singular/i);
    await assert.rejects(
      packGlb(makeWithNode({ matrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 2] })),
      /non-affine/i,
    );
    await assert.rejects(
      packGlb(
        makeWithNode({
          matrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1],
          translation: [1, 0, 0],
        }),
      ),
      /both matrix and TRS/i,
    );
    await assert.rejects(packGlb(makeWithNode({ rotation: [0, 0, 0, 2] })), /non-unit/i);
    await assert.rejects(
      packGlb(makeWithNode({ translation: [1e39, 0, 0] })),
      /invalid translation/i,
    );
  });

  test('rejects invalid indices, out-of-bounds bufferViews/accessors, sparse order violations and non-finite vertex data', async () => {
    // Out-of-bounds vertex index
    const bin1 = new BinaryBuilder();
    const pos1 = bin1.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const badIdx = bin1.append(new Uint16Array([0, 1, 5]));
    const buf1 = bin1.finish();
    await assert.rejects(
      packGlb(
        buildGlb(
          {
            asset: { version: '2.0' },
            scenes: [{ nodes: [0] }],
            nodes: [{ mesh: 0 }],
            meshes: [{ primitives: [{ attributes: { POSITION: 0 }, indices: 1 }] }],
            buffers: [{ byteLength: buf1.byteLength }],
            bufferViews: [
              { buffer: 0, ...pos1 },
              { buffer: 0, ...badIdx },
            ],
            accessors: [
              { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
              { bufferView: 1, componentType: 5123, count: 3, type: 'SCALAR' },
            ],
          },
          buf1,
        ),
      ),
      /outside primitive vertex count/i,
    );

    // Non-finite float (NaN) in POSITION
    const bin2 = new BinaryBuilder();
    const nanPos = bin2.append(new Float32Array([0, Number.NaN, 0, 1, 0, 0, 0, 1, 0]));
    const buf2 = bin2.finish();
    await assert.rejects(
      packGlb(
        buildGlb(
          {
            asset: { version: '2.0' },
            scenes: [{ nodes: [0] }],
            nodes: [{ mesh: 0 }],
            meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
            buffers: [{ byteLength: buf2.byteLength }],
            bufferViews: [{ buffer: 0, ...nanPos }],
            accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' }],
          },
          buf2,
        ),
      ),
      /Non-finite/i,
    );

    // Accessor exceeding bufferView
    await assert.rejects(
      packGlb(
        buildGlb(
          {
            asset: { version: '2.0' },
            scenes: [{ nodes: [0] }],
            nodes: [{ mesh: 0 }],
            meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
            buffers: [{ byteLength: buf1.byteLength }],
            bufferViews: [{ buffer: 0, byteOffset: 0, byteLength: 24 }],
            accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' }],
          },
          buf1,
        ),
      ),
      /exceeds bufferView/i,
    );

    // Duplicate/non-increasing sparse indices
    const bin3 = new BinaryBuilder();
    const pos3 = bin3.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const spIdx = bin3.append(new Uint8Array([1, 1]));
    const spVal = bin3.append(new Float32Array([1, 0, 0, 2, 0, 0]));
    const buf3 = bin3.finish();
    await assert.rejects(
      packGlb(
        buildGlb(
          {
            asset: { version: '2.0' },
            scenes: [{ nodes: [0] }],
            nodes: [{ mesh: 0 }],
            meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
            buffers: [{ byteLength: buf3.byteLength }],
            bufferViews: [
              { buffer: 0, ...pos3 },
              { buffer: 0, ...spIdx },
              { buffer: 0, ...spVal },
            ],
            accessors: [
              {
                bufferView: 0,
                componentType: 5126,
                count: 3,
                type: 'VEC3',
                sparse: {
                  count: 2,
                  indices: { bufferView: 1, componentType: 5121 },
                  values: { bufferView: 2 },
                },
              },
            ],
          },
          buf3,
        ),
      ),
      /sparse index/i,
    );
  });

  test('bounds image dimensions and total texture memory BEFORE calling createImageBitmap', async () => {
    // Forged tiny PNG claiming 16384x16384 in IHDR
    const fakeIh = new Uint8Array(13);
    const dv = new DataView(fakeIh.buffer);
    dv.setUint32(0, 16384, false);
    dv.setUint32(4, 16384, false);
    fakeIh[8] = 8;
    fakeIh[9] = 6;
    const bombPng = Buffer.concat([
      Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
      pngChunk('IHDR', fakeIh),
      pngChunk('IDAT', new Uint8Array([1])),
      pngChunk('IEND', new Uint8Array(0)),
    ]);

    const makeImgGlb = (imgBytes, mimeType, materialCount = 1) => {
      const bin = new BinaryBuilder();
      const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
      const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
      const images = [];
      const textures = [];
      const materials = [];
      const primitives = [];
      const bufferViews = [
        { buffer: 0, ...pos },
        { buffer: 0, ...uv },
      ];
      for (let i = 0; i < materialCount; i++) {
        const iv = bin.append(new Uint8Array(imgBytes));
        const bvIdx = bufferViews.length;
        bufferViews.push({ buffer: 0, ...iv });
        images.push({ bufferView: bvIdx, mimeType });
        textures.push({ source: i });
        materials.push({ pbrMetallicRoughness: { baseColorTexture: { index: i } } });
        primitives.push({ attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: i });
      }
      const buf = bin.finish();
      return buildGlb(
        {
          asset: { version: '2.0' },
          scenes: [{ nodes: [0] }],
          nodes: [{ mesh: 0 }],
          images,
          textures,
          materials,
          meshes: [{ primitives }],
          buffers: [{ byteLength: buf.byteLength }],
          bufferViews,
          accessors: [
            { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
            { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
          ],
        },
        buf,
      );
    };

    await withMockBrowserImageEnv(async (tracker) => {
      // Oversized PNG rejected before decode
      await assert.rejects(packGlb(makeImgGlb(bombPng, 'image/png')), /exceed maximum/i);
      assert.equal(tracker.decodeCalls, 0);

      // Oversized JPEG (8192x8192) rejected before decode
      const bombJpeg = makeMinimalJpeg(8192, 8192);
      await assert.rejects(packGlb(makeImgGlb(bombJpeg, 'image/jpeg')), /exceed maximum/i);
      assert.equal(tracker.decodeCalls, 0);

      // MIME mismatch rejected before decode
      const smallPng = makePng(2, 2, new Uint8Array(16).fill(255));
      await assert.rejects(packGlb(makeImgGlb(smallPng, 'image/jpeg')), /MIME type mismatch/i);
      assert.equal(tracker.decodeCalls, 0);

      // Total texture memory budget (4 x 4096x4096 mip chains > 256 MiB) rejected BEFORE decoding any image.
      const bigHeaderJpeg = makeMinimalJpeg(4096, 4096);
      await assert.rejects(packGlb(makeImgGlb(bigHeaderJpeg, 'image/jpeg', 4)), /memory budget/i);
      assert.equal(tracker.decodeCalls, 0);

      // Cumulative reservation across albedo + normal + ORM expansion (4096x1 + 1x4096 -> 4096x4096) + extra 2x2 map
      const bin = new BinaryBuilder();
      const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
      const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
      const jFull = bin.append(makeMinimalJpeg(4096, 4096));
      const jNorm = bin.append(makeMinimalJpeg(4096, 4096));
      const jMr = bin.append(makeMinimalJpeg(4096, 1));
      const jAo = bin.append(makeMinimalJpeg(1, 4096));
      const jTiny = bin.append(makeMinimalJpeg(2, 2));
      const buf = bin.finish();
      const ormExpandGlb = buildGlb(
        {
          asset: { version: '2.0' },
          scenes: [{ nodes: [0] }],
          nodes: [{ mesh: 0 }],
          images: [
            { bufferView: 2, mimeType: 'image/jpeg' },
            { bufferView: 3, mimeType: 'image/jpeg' },
            { bufferView: 4, mimeType: 'image/jpeg' },
            { bufferView: 5, mimeType: 'image/jpeg' },
            { bufferView: 6, mimeType: 'image/jpeg' },
          ],
          textures: [{ source: 0 }, { source: 1 }, { source: 2 }, { source: 3 }, { source: 4 }],
          materials: [
            {
              pbrMetallicRoughness: {
                baseColorTexture: { index: 0 },
                metallicRoughnessTexture: { index: 2 },
              },
              normalTexture: { index: 1 },
              occlusionTexture: { index: 3 },
            },
            {
              pbrMetallicRoughness: { baseColorTexture: { index: 4 } },
            },
          ],
          meshes: [
            {
              primitives: [
                { attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 0 },
                { attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 1 },
              ],
            },
          ],
          buffers: [{ byteLength: buf.byteLength }],
          bufferViews: [
            { buffer: 0, ...pos },
            { buffer: 0, ...uv },
            { buffer: 0, ...jFull },
            { buffer: 0, ...jNorm },
            { buffer: 0, ...jMr },
            { buffer: 0, ...jAo },
            { buffer: 0, ...jTiny },
          ],
          accessors: [
            { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
            { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
          ],
        },
        buf,
      );
      await assert.rejects(packGlb(ormExpandGlb), /memory budget/i);
      assert.equal(tracker.decodeCalls, 0);
    });
  });

  test('preflights vertex and expanded index budgets from metadata before decoding or allocating', async () => {
    // 1. Authored-normal primitive with 5M vertices + UV (zero-bufferView metadata-only GLB)
    const bigAuthoredGlb = buildGlb({
      asset: { version: '2.0' },
      scenes: [{ nodes: [0] }],
      nodes: [{ mesh: 0 }],
      meshes: [
        {
          primitives: [{ attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3 }],
        },
      ],
      accessors: [
        { componentType: 5126, count: 5_000_000, type: 'VEC3' },
        { componentType: 5126, count: 5_000_000, type: 'VEC3' },
        { componentType: 5126, count: 5_000_000, type: 'VEC2' },
        { componentType: 5125, count: 3, type: 'SCALAR' },
      ],
    });
    await assert.rejects(packGlb(bigAuthoredGlb), /maximum vertex limit/i);

    // 2. Cumulative remaining vertex budget across two primitives (3 + 2_000_000 > 2_000_000)
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const norm = bin.append(new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1]));
    const idx = bin.append(new Uint16Array([0, 1, 2]));
    const buf = bin.finish();
    const cumulativeVertsGlb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        meshes: [
          {
            primitives: [
              { attributes: { POSITION: 0, NORMAL: 1 }, indices: 2 },
              { attributes: { POSITION: 3, NORMAL: 4 }, indices: 5 },
            ],
          },
        ],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...norm },
          { buffer: 0, ...idx },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 2, componentType: 5123, count: 3, type: 'SCALAR' },
          { componentType: 5126, count: 2_000_000, type: 'VEC3' },
          { componentType: 5126, count: 2_000_000, type: 'VEC3' },
          { componentType: 5125, count: 3, type: 'SCALAR' },
        ],
      },
      buf,
    );
    await assert.rejects(packGlb(cumulativeVertsGlb), /maximum vertex limit/i);

    // 3. Unwelded TRIANGLE_STRIP expansion exceeding MAX_VERTICES (700k strip -> 2.1M vertices)
    const stripExpandGlb = buildGlb({
      asset: { version: '2.0' },
      scenes: [{ nodes: [0] }],
      nodes: [{ mesh: 0 }],
      meshes: [{ primitives: [{ mode: 5, attributes: { POSITION: 0 } }] }],
      accessors: [{ componentType: 5126, count: 700_000, type: 'VEC3' }],
    });
    await assert.rejects(packGlb(stripExpandGlb), /maximum vertex limit/i);

    // 4. TRIANGLE_FAN index expansion exceeding MAX_INDICES ((2_000_003 - 2) * 3 > 6_000_000)
    const fanExpandGlb = buildGlb({
      asset: { version: '2.0' },
      scenes: [{ nodes: [0] }],
      nodes: [{ mesh: 0 }],
      meshes: [{ primitives: [{ mode: 6, attributes: { POSITION: 0, NORMAL: 1 }, indices: 2 }] }],
      accessors: [
        { componentType: 5126, count: 3, type: 'VEC3' },
        { componentType: 5126, count: 3, type: 'VEC3' },
        { componentType: 5125, count: 2_000_003, type: 'SCALAR' },
      ],
    });
    await assert.rejects(packGlb(fanExpandGlb), /maximum index limit/i);
  });
});
