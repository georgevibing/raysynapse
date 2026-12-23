// The two files of a comparison mesh { at, normal, uv, index }: glTF for Cycles and Unreal, and plain
// numbers for kit-check.
export function glb({ at, normal, uv, index }) {
  const low = [0, 1, 2].map((k) => Math.min(...at.map((p) => p[k]))), high = [0, 1, 2].map((k) => Math.max(...at.map((p) => p[k])));
  const parts = [Float32Array.from(at.flat()), Float32Array.from(normal.flat()), Float32Array.from(uv.flat()), Uint32Array.from(index)];
  let offset = 0;
  const views = parts.map((p) => { const v = { buffer: 0, byteOffset: offset, byteLength: p.byteLength }; offset += p.byteLength; return v; });
  let text = JSON.stringify({
    asset: { version: '2.0' }, buffers: [{ byteLength: offset }], bufferViews: views, scenes: [{ nodes: [0] }], scene: 0, nodes: [{ mesh: 0 }],
    materials: [{}], meshes: [{ primitives: [{ attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 }] }],
    accessors: [{ bufferView: 0, componentType: 5126, count: at.length, type: 'VEC3', min: low.map(Math.fround), max: high.map(Math.fround) },
                { bufferView: 1, componentType: 5126, count: at.length, type: 'VEC3' }, { bufferView: 2, componentType: 5126, count: at.length, type: 'VEC2' },
                { bufferView: 3, componentType: 5125, count: index.length, type: 'SCALAR' }],
  });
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
