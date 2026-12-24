// Mirrors the little-endian wire format in pack.cpp. Keep geometry chunks and
// image suppliers separate to avoid building a second, scene-sized buffer.
import assert from 'node:assert/strict';
import { closeSync, mkdirSync, openSync, renameSync, rmSync, writeSync } from 'node:fs';
import { endianness } from 'node:os';
import { dirname } from 'node:path';
import { coatSection, lobeSection } from './lobes.mjs';
import { clusterSection } from './cluster-pack.mjs';
import { levelSection } from './levels.mjs';
import { TOOL_REVISION } from './tool-revision.mjs';

export { TOOL_REVISION };
export const SCENE_VERSION = 2;
export const SCENE_MAGIC = 'SCENE002';
export const SCENE_FEATURE = Object.freeze({
  none: 0,
  uastcTextures: 1 << 0,
  mobileBlockTextures: 1 << 1,
});
export const EXTENSION_FLAG = Object.freeze({
  none: 0,
  required: 1 << 0,
  knownMask: 1 << 0,
});

function count(n, max, min = 1) {
  assert(Number.isInteger(n) && n >= min && n <= max, 'Invalid scene record count');
  return n;
}

function elements(chunks, type, stride) {
  let total = 0;
  for (const chunk of chunks) {
    assert(chunk instanceof type && chunk.length % stride === 0, 'Invalid mesh buffer');
    total += chunk.length / stride;
  }
  return total;
}

// Check local and inherited transforms in pack precision before replacing
// a usable file. Propagate the matrices in the same order as Scene::updateWorld.
function affine(matrix, parent) {
  const m = new Float32Array(matrix);
  if (parent)
    for (let i = 0; i < 16; ++i) {
      const r = i % 4,
        c = i - r;
      m[i] =
        parent[r] * matrix[c] +
        parent[r + 4] * matrix[c + 1] +
        parent[r + 8] * matrix[c + 2] +
        parent[r + 12] * matrix[c + 3];
    }
  const det =
    m[0] * (m[5] * m[10] - m[6] * m[9]) -
    m[4] * (m[1] * m[10] - m[2] * m[9]) +
    m[8] * (m[1] * m[6] - m[2] * m[5]);
  assert(
    m.length === 16 &&
      m[3] === 0 &&
      m[7] === 0 &&
      m[11] === 0 &&
      m[15] === 1 &&
      m.every(Number.isFinite) &&
      Number.isFinite(Math.fround(det)) &&
      Math.abs(det) > 1e-12,
    'Invalid node transform',
  );
  return m;
}

function emit(
  fd,
  { nodes, draws, materials, vertices, indices, textures = [] },
  {
    magic,
    version,
    requiredFeatures,
    headerFlags,
    toolRevision,
    extensions,
    sceneOffset,
  },
) {
  const vertexCount = count(elements(vertices, Float32Array, 16), 16_000_000);
  const indexCount = count(elements(indices, Uint32Array, 3) * 3, 96_000_000);
  function write(bytes) {
    assert.equal(writeSync(fd, bytes), bytes.byteLength, 'Incomplete scene write');
  }
  function ints(...values) {
    write(new Int32Array(values));
  }
  function uints(...values) {
    write(new Uint32Array(values));
  }
  function floats(values, length) {
    const data = new Float32Array(values);
    assert(
      values.length === length && values.every(Number.isFinite) && data.every(Number.isFinite),
      'Invalid numeric record',
    );
    write(data);
  }
  function string(value, max = 4096, min = 1) {
    const bytes = Buffer.from(value, 'utf8');
    ints(count(bytes.length, max, min));
    if (bytes.length) write(bytes);
  }
  let detectedFeatures = requiredFeatures >>> 0;
  const textureRecords = [];
  function image({ name, width, height, format, mips, sourceFormat }) {
    string(name);
    const levels = Math.floor(Math.log2(Math.max(width, height))) + 1;
    ints(
      count(width, 16384),
      count(height, 16384),
      count(format, 10, 0),
      count(mips.length, levels),
    );
    if (format === 9 || format === 10) detectedFeatures |= SCENE_FEATURE.uastcTextures;
    else if (format >= 5 && format <= 8) detectedFeatures |= SCENE_FEATURE.mobileBlockTextures;
    const block = format >= 3;
    assert(!block || (width % 4 === 0 && height % 4 === 0), 'Misaligned block-compressed image');
    let bytes = 0;
    let w = width,
      h = height;
    for (const mip of mips) {
      const expected = block
        ? Math.ceil(w / 4) * Math.ceil(h / 4) * 16
        : w * h * (format === 2 ? 8 : 4);
      bytes += expected;
      assert(
        ArrayBuffer.isView(mip) && mip.byteLength === expected && bytes <= 512 * 1024 ** 2,
        'Invalid mip payload',
      );
      write(mip);
      w = Math.max(1, w >> 1);
      h = Math.max(1, h >> 1);
    }
    textureRecords.push({
      name,
      width,
      height,
      levels: mips.length,
      format,
      storedBytes: bytes,
      ...(sourceFormat ? { sourceFormat } : {}),
    });
  }

  assert.equal(endianness(), 'LE');
  assert(version === 1 || version === 2, 'Unsupported scene pack version');
  assert(version >= 2 || !materials.some((m) => m.lobes), 'Material lobes need a SCENE002 pack: version 1 has no extension table');
  assert.equal(Buffer.byteLength(magic), 8, 'Expected eight magic bytes');
  write(Buffer.from(magic));
  if (version >= 2) {
    assert(typeof toolRevision === 'string' && !toolRevision.includes('\0'), 'Invalid toolRevision');
    uints(version, detectedFeatures, headerFlags >>> 0);
    string(toolRevision, 128, 0);
  }
  ints(
    count(nodes.length, 65536),
    count(draws.length, 65536),
    count(materials.length, 16384),
    count(textures.length, 4096, 0),
    vertexCount,
    indexCount,
  );
  const world = [];
  for (const [i, node] of nodes.entries()) {
    string(node.name);
    ints(count(node.parent, i - 1, -1));
    floats(node.matrix, 16);
    const local = affine(node.matrix);
    world.push(node.parent < 0 ? local : affine(local, world[node.parent]));
  }
  for (const draw of draws) {
    assert(draw.count % 3 === 0, 'Expected triangles');
    assert(
      draw.min.every((x, i) => x <= draw.max[i]),
      'Reversed mesh bounds',
    );
    ints(
      count(draw.node, nodes.length - 1, 0),
      count(draw.material, materials.length - 1, 0),
      count(draw.first, indexCount - draw.count, 0),
      count(draw.count, indexCount),
    );
    floats(draw.min, 3);
    floats(draw.max, 3);
  }
  for (const material of materials) {
    string(material.name);
    floats(material.factors, 11);
    assert.equal(material.maps.length, 3);
    for (const id of material.maps) count(id, textures.length - 1, -1);
    ints(...material.maps, Number(!!material.blend), Number(!!material.both));
  }
  for (const chunk of vertices) {
    for (let i = 0; i < chunk.length; ++i)
      if (!Number.isFinite(chunk[i])) throw Error('Invalid vertex data');
    write(chunk);
  }
  for (const chunk of indices) {
    for (let i = 0; i < chunk.length; ++i)
      if (chunk[i] >= vertexCount) throw Error('Vertex index outside scene mesh');
    write(chunk);
  }
  for (const source of textures) image(typeof source === 'function' ? source() : source);
  if (version >= 2) {
    assert(Array.isArray(extensions), 'Invalid extensions list');
    // Material lobes and clear coats travel as the optional LOBE and COAT chunks (engine/assets/lobes.mjs).
    const lobes = lobeSection(materials, textures.length);
    assert(!lobes || !extensions.some((ext) => ext.tag === 'LOBE'), 'The LOBE extension is written from materials');
    const coats = coatSection(materials, textures.length);
    assert(!coats || !extensions.some((ext) => ext.tag === coats.tag), 'The COAT extension is written from materials');
    const levels = levelSection(draws);
    assert(!levels || !extensions.some((ext) => ext.tag === levels.tag), 'The LODS extension is written from draws');
    const clusters = clusterSection(draws);
    assert(!clusters || !extensions.some((ext) => ext.tag === clusters.tag), 'The CLUS extension is written from draws');
    const chunks = [lobes, coats, levels, clusters, ...extensions].filter(Boolean);
    assert(chunks.length <= 64, 'Invalid extensions list');
    uints(chunks.length);
    for (const ext of chunks) {
      const tag = Buffer.from(ext.tag ?? '', 'ascii');
      assert.equal(tag.length, 4, 'Extension tag must be four ASCII bytes');
      for (const byte of tag) assert(byte >= 0x21 && byte <= 0x7e, 'Invalid extension tag byte');
      const chunkVersion = (ext.version ?? 1) >>> 0;
      assert(chunkVersion >= 1, 'Extension chunk version must be >= 1');
      const payload = ext.bytes instanceof Uint8Array ? ext.bytes : Buffer.from(ext.bytes ?? []);
      const flags = (ext.flags ?? (ext.required ? EXTENSION_FLAG.required : 0)) >>> 0;
      assert.equal(flags & ~EXTENSION_FLAG.knownMask, 0, 'Unsupported extension chunk flags');
      write(tag);
      uints(chunkVersion, flags, payload.byteLength);
      if (payload.byteLength) write(payload);
    }
    if (detectedFeatures !== (requiredFeatures >>> 0)) {
      const patch = Buffer.alloc(4);
      patch.writeUInt32LE(detectedFeatures >>> 0, 0);
      assert.equal(writeSync(fd, patch, 0, 4, sceneOffset + 12), 4, 'Failed to patch feature bits');
    }
  }
  return {
    version,
    magic,
    requiredFeatures: detectedFeatures >>> 0,
    toolRevision: version >= 2 ? toolRevision : '',
    vertexCount,
    indexCount,
    textures: textureRecords,
  };
}

// A synchronous prefix writer lets a container share all mesh records and
// atomic replacement. Its callback is valid only for the duration of this call.
export function writePack(
  output,
  scene,
  {
    version = SCENE_VERSION,
    magic = version === 1 ? 'SCENE001' : SCENE_MAGIC,
    requiredFeatures = 0,
    headerFlags = 0,
    toolRevision = TOOL_REVISION,
    extensions = [],
    writePrefix,
  } = {},
) {
  mkdirSync(dirname(output), { recursive: true });
  const tmp = `${output}.${process.pid}.tmp`;
  const fd = openSync(tmp, 'w');
  try {
    let result;
    try {
      let sceneOffset = 0;
      if (writePrefix) {
        const prefix = writePrefix((bytes) => {
          assert(ArrayBuffer.isView(bytes), 'Expected a prefix byte view');
          if (bytes.byteLength) {
            assert.equal(writeSync(fd, bytes), bytes.byteLength, 'Incomplete prefix');
            sceneOffset += bytes.byteLength;
          }
        });
        assert(!prefix?.then, 'The prefix writer must be synchronous');
      }
      result = emit(fd, scene, {
        magic,
        version,
        requiredFeatures,
        headerFlags,
        toolRevision,
        extensions,
        sceneOffset,
      });
    } finally {
      closeSync(fd);
    }
    renameSync(tmp, output);
    return result;
  } catch (error) {
    rmSync(tmp, { force: true });
    throw error;
  }
}
