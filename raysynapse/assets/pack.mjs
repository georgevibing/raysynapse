// Mirrors the little-endian wire format in pack.cpp. Keep geometry chunks and
// image suppliers separate to avoid building a second, scene-sized buffer.
import assert from 'node:assert/strict';
import { closeSync, mkdirSync, openSync, renameSync, rmSync, writeSync } from 'node:fs';
import { endianness } from 'node:os';
import { dirname } from 'node:path';
import { MATERIAL_MAPS, coatSection, lobeSection, wettingSection } from './lobes.mjs';
import { PAGES_WORDS, clusterSection, pagesHead } from './cluster-pack.mjs';
import { levelSection } from './levels.mjs';
import { mipSection, streamImage } from './mips.mjs';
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

// Limits of the fields that refer to a record: node parents and material maps are int32, all others uint32.
const SIGNED_INDEX = 0x7fffffff, ANY_INDEX = 0xffffffff;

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
    pages,
  },
) {
  const vertexCount = count(elements(vertices, Float32Array, 16), ANY_INDEX);
  const indexCount = count(elements(indices, Uint32Array, 3) * 3, ANY_INDEX);
  // One call of writeSync takes less than 2 GiB.
  function write(bytes) {
    const view = new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    for (let at = 0; at < view.length; ) {
      const written = writeSync(fd, view, at, Math.min(view.length - at, 2 ** 30));
      assert(written > 0, 'Incomplete scene write');
      at += written;
    }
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
  const textureRecords = [], streamed = [];
  // Base colour, normal and ORM maps can stream. A browser packs lobe maps into one texture, and a program may read any
  // other image from its first level.
  const shown = new Set(materials.flatMap((m) => m.maps)), lobed = lobeMaps(materials);
  function image(source, id) {
    const cut = pages && shown.has(id) && !lobed.has(id) ? streamImage(source, pages) : null;
    if (cut) streamed.push({ image: id, ...cut.record });
    const { name, width, height, format, mips, sourceFormat } = cut?.tail ?? source;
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
    let w = width,
      h = height;
    for (const [level, mip] of mips.entries()) {
      const expected = block
        ? Math.ceil(w / 4) * Math.ceil(h / 4) * 16
        : w * h * (format === 2 ? 8 : 4);
      assert(
        ArrayBuffer.isView(mip) && mip.byteLength === expected,
        `Mip level ${level} of the image ${name} has ${mip?.byteLength ?? 'no'} bytes. At ${w} x ${h} pixels it needs ${expected}`,
      );
      write(mip);
      w = Math.max(1, w >> 1);
      h = Math.max(1, h >> 1);
    }
    textureRecords.push({
      name,
      width: source.width,
      height: source.height,
      levels: source.mips.length,
      format,
      storedBytes: source.mips.reduce((sum, mip) => sum + mip.byteLength, 0),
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
  uints(
    count(nodes.length, SIGNED_INDEX),
    count(draws.length, ANY_INDEX),
    count(materials.length, ANY_INDEX),
    count(textures.length, SIGNED_INDEX, 0),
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
  let drawn = 0;
  for (const draw of draws) {
    assert(draw.count % 3 === 0, 'Expected triangles');
    drawn += draw.count;
    assert(drawn <= ANY_INDEX, 'The draws of the scene have more than 4294967295 indices together');
    assert(
      draw.min.every((x, i) => x <= draw.max[i]),
      'Reversed mesh bounds',
    );
    uints(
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
  for (const [id, source] of textures.entries()) image(typeof source === 'function' ? source() : source, id);
  if (version >= 2) {
    assert(Array.isArray(extensions), 'Invalid extensions list');
    // What a material record has no place for travels as the optional chunks LOBE, COAT and WETS (raysynapse/assets/lobes.mjs).
    const lobes = lobeSection(materials, textures.length);
    assert(!lobes || !extensions.some((ext) => ext.tag === 'LOBE'), 'The LOBE extension is written from materials');
    const coats = coatSection(materials, textures.length);
    assert(!coats || !extensions.some((ext) => ext.tag === coats.tag), 'The COAT extension is written from materials');
    const wettings = wettingSection(materials);
    assert(!wettings || !extensions.some((ext) => ext.tag === wettings.tag), 'The WETS extension is written from materials');
    const levels = levelSection(draws);
    assert(!levels || !extensions.some((ext) => ext.tag === levels.tag), 'The LODS extension is written from draws');
    const clusters = clusterSection(draws, pages ? { apart: true, first: pages.first } : {});
    if (clusters?.apart) pages.add(clusters.apart);
    assert(!clusters || !extensions.some((ext) => ext.tag === clusters.tag), 'The CLUS extension is written from draws');
    const mips = mipSection(streamed);
    assert(!mips || !extensions.some((ext) => ext.tag === mips.tag), 'The MIPS extension is written from textures');
    const chunks = [lobes, coats, wettings, levels, clusters, mips, ...extensions].filter(Boolean);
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

// Images used by the lobes and coats of these materials.
export const lobeMaps = (materials) => new Set(materials.flatMap((m) => MATERIAL_MAPS.map(({ field }) => m.lobes?.[field] ?? -1)));

// The .pages file with the streamed detail (cluster-pack.mjs and mips.mjs), for one pack or for all packs of a level.
export class PagesFile {
  #file; #name; #words = 0;
  constructor(name) {
    this.#name = name;
    this.#file = openSync(this.#part, 'w');
    writeSync(this.#file, pagesHead(0));
  }
  get #part() { return `${this.#name}.${process.pid}.tmp`; }
  // Word offset of the next page in the file.
  get first() { return PAGES_WORDS + this.#words; }
  get bytes() { return this.#words ? 4 * this.first : 0; }
  add(pages) {
    for (const page of pages) {
      assert.equal(writeSync(this.#file, page), page.byteLength, 'Incomplete pages');
      this.#words += page.length;
    }
  }
  // Replaces the file atomically, and only when a pack wrote to it. An old one is deleted otherwise.
  finish() {
    writeSync(this.#file, pagesHead(this.#words), 0, 4 * PAGES_WORDS, 0);
    closeSync(this.#file);
    this.#file = null;
    if (this.#words) return renameSync(this.#part, this.#name);
    rmSync(this.#part, { force: true });
    rmSync(this.#name, { force: true });
  }
  abandon() {
    if (this.#file === null) return;
    closeSync(this.#file);
    this.#file = null;
    rmSync(this.#part, { force: true });
  }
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
    pages, // File for the streamed detail: a name, or a PagesFile shared by several packs. Without it the pack holds everything.
  } = {},
) {
  mkdirSync(dirname(output), { recursive: true });
  const own = typeof pages === 'string' ? new PagesFile(pages) : null;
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
        pages: own ?? pages,
      });
    } finally {
      closeSync(fd);
    }
    own?.finish();
    renameSync(tmp, output);
    return { ...result, ...(own?.bytes ? { pages: { file: pages, bytes: own.bytes } } : {}) };
  } catch (error) {
    own?.abandon();
    rmSync(tmp, { force: true });
    throw error;
  }
}
