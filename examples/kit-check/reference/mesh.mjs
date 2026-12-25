import { PNG } from 'pngjs';

// Three square images of a rough painted surface, `side` texels wide, with detail down to single texels. They repeat.
export function paint(side, seed, colour) {
  const hash = (x, y, z) => { let h = Math.imul(x, 374761393) ^ Math.imul(y, 668265263) ^ Math.imul(z + seed * 977, 2147483647); h = Math.imul(h ^ (h >>> 13), 1274126177); return ((h ^ (h >>> 16)) >>> 0) / 2 ** 32; };
  const height = new Float32Array(side * side);
  for (let cells = 8, high = .5, layer = 0; cells <= side; cells *= 4, high *= .6, ++layer) {
    const grid = Float32Array.from({ length: cells * cells }, (_, i) => high * (hash(i % cells, Math.floor(i / cells), layer) - .5)), wide = side / cells;
    for (let y = 0; y < side; ++y) for (let x = 0; x < side; ++x) {
      const X = Math.floor(x / wide), Y = Math.floor(y / wide), u = x / wide - X, v = y / wide - Y, right = (X + 1) % cells, down = ((Y + 1) % cells) * cells;
      height[y * side + x] += (1 - v) * ((1 - u) * grid[Y * cells + X] + u * grid[Y * cells + right]) + v * ((1 - u) * grid[down + X] + u * grid[down + right]);
    }
  }
  // Dark pores of one to three texels with a hard edge. Without them a blurred image looks like a sharp one.
  const pore = new Uint8Array(side * side);
  for (let y = 0; y < side; ++y) for (let x = 0; x < side; ++x) {
    const roll = hash(x, y, 77);
    if (roll < .02) for (let k = 0, wide = 1 + Math.floor(roll * 150); k < wide * wide; ++k) pore[((y + Math.floor(k / wide)) % side) * side + (x + k % wide) % side] = 1;
  }
  for (let i = 0; i < pore.length; ++i) if (pore[i]) height[i] -= .25;
  const image = (at) => {
    const png = new PNG({ width: side, height: side });
    for (let y = 0, i = 0; y < side; ++y) for (let x = 0; x < side; ++x, i += 4) { png.data.set(at(x, y), i); png.data[i + 3] = 255; }
    return PNG.sync.write(png, { colorType: 2, deflateLevel: 1 });
  };
  const at = (x, y) => height[((y + side) % side) * side + (x + side) % side], byte = (v) => Math.round(255 * Math.min(1, Math.max(0, v)));
  return {
    colour: image((x, y) => colour.map((c) => byte(Math.max(0, c * (pore[y * side + x] ? .3 : 1) * (1 + 1.1 * at(x, y))) ** (1 / 2.2)))),
    normal: image((x, y) => {
      const n = [2.5 * (at(x - 1, y) - at(x + 1, y)), 2.5 * (at(x, y + 1) - at(x, y - 1)), 1], l = Math.hypot(...n);
      return n.map((v) => byte(.5 + .5 * v / l));
    }),
    orm: image((x, y) => [255, byte(.8 - .6 * at(x, y)), 0]),
  };
}
// The images of paint() for the only material of a glTF file: adds their bytes to its parts and views.
export function dress(json, parts, images) {
  json.images = []; json.textures = [];
  const add = (file) => {
    const last = json.bufferViews.at(-1), bytes = new Uint8Array(Math.ceil(file.length / 4) * 4);
    bytes.set(file);
    parts.push(bytes);
    json.bufferViews.push({ buffer: 0, byteOffset: Math.ceil((last.byteOffset + last.byteLength) / 4) * 4, byteLength: file.length });
    json.images.push({ bufferView: json.bufferViews.length - 1, mimeType: 'image/png' });
    json.textures.push({ source: json.images.length - 1 });
    return { index: json.textures.length - 1 };
  };
  const material = json.materials[0], orm = add(images.orm);
  material.pbrMetallicRoughness = { ...material.pbrMetallicRoughness, baseColorFactor: [1, 1, 1, 1], roughnessFactor: 1, metallicFactor: 1, baseColorTexture: add(images.colour), metallicRoughnessTexture: orm };
  material.occlusionTexture = orm;
  material.normalTexture = add(images.normal);
  json.buffers[0].byteLength = parts.reduce((n, p) => n + p.byteLength, 0);
}

// The two files of a comparison mesh { at, normal, uv, index }: glTF for Cycles and Unreal, and plain
// numbers for kit-check. `images` come from paint().
export function glb({ at, normal, uv, index }, images = null) {
  const low = [0, 1, 2].map((k) => Math.min(...at.map((p) => p[k]))), high = [0, 1, 2].map((k) => Math.max(...at.map((p) => p[k])));
  const parts = [Float32Array.from(at.flat()), Float32Array.from(normal.flat()), Float32Array.from(uv.flat()), Uint32Array.from(index)];
  let offset = 0;
  const views = parts.map((p) => { const v = { buffer: 0, byteOffset: offset, byteLength: p.byteLength }; offset += p.byteLength; return v; });
  const json = {
    asset: { version: '2.0' }, buffers: [{ byteLength: offset }], bufferViews: views, scenes: [{ nodes: [0] }], scene: 0, nodes: [{ mesh: 0 }],
    materials: [{}], meshes: [{ primitives: [{ attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 }] }],
    accessors: [{ bufferView: 0, componentType: 5126, count: at.length, type: 'VEC3', min: low.map(Math.fround), max: high.map(Math.fround) },
                { bufferView: 1, componentType: 5126, count: at.length, type: 'VEC3' }, { bufferView: 2, componentType: 5126, count: at.length, type: 'VEC2' },
                { bufferView: 3, componentType: 5125, count: index.length, type: 'SCALAR' }],
  };
  if (images) dress(json, parts, images);
  offset = json.buffers[0].byteLength;
  let text = JSON.stringify(json);
  text = text.padEnd(Math.ceil(text.length / 4) * 4);
  const file = Buffer.alloc(28 + text.length + offset);
  file.write('glTF'); file.writeUInt32LE(2, 4); file.writeUInt32LE(file.length, 8);
  file.writeUInt32LE(text.length, 12); file.write('JSON', 16); file.write(text, 20);
  file.writeUInt32LE(offset, 20 + text.length); file.write('BIN\0', 24 + text.length);
  parts.forEach((p, i) => Buffer.from(p.buffer).copy(file, 28 + text.length + views[i].byteOffset));
  return file;
}
export function plain({ at, normal, uv, index }) {
  const vertices = Float32Array.from(at.flatMap((p, i) => [...p, ...normal[i], ...uv[i]]));
  return Buffer.concat([Buffer.from(Uint32Array.of(at.length, index.length).buffer), Buffer.from(vertices.buffer), Buffer.from(Uint32Array.from(index).buffer)]);
}
