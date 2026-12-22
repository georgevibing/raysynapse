import { MeshoptEncoder } from 'meshoptimizer';

// Vertices a GPU transforms for a list of triangles, with a first in, first out cache of 24.
export function transformed(indices, size = 24) {
  const seen = new Map();
  let count = 0;
  for (const i of indices)
    if (!(seen.get(i) > count - size)) seen.set(i, ++count);
  return count;
}

// The same triangles in an order that reuses vertices the GPU has just transformed. Vertices keep
// their numbers and each triangle its winding. Returns the input when it is as good already.
export async function orderTriangles(indices) {
  await MeshoptEncoder.ready;
  return reorder(indices);
}

// The same without waiting, once MeshoptEncoder.ready has settled.
export function reorder(indices) {
  if (indices.length < 6) return indices;
  const packed = Uint32Array.from(indices);
  const [remap] = MeshoptEncoder.reorderMesh(packed, true, false);
  const original = new Uint32Array(remap.length);
  remap.forEach((to, from) => {
    if (to < original.length) original[to] = from;
  });
  const ordered = packed.map((i) => original[i]);
  return transformed(ordered) < transformed(indices) ? ordered : indices;
}

// Order the triangles of every mesh that writes depth. A blended surface keeps the order of its file,
// because its triangles draw over each other in that order.
export async function orderMeshes(primitives) {
  const blended = (primitive) => primitive.getMaterial()?.getAlphaMode() === 'BLEND';
  const kept = new Set(primitives.filter(blended).map((primitive) => primitive.getIndices()));
  for (const indices of new Set(primitives.map((primitive) => primitive.getIndices()))) {
    if (!indices || kept.has(indices)) continue;
    const source = indices.getArray();
    const ordered = await orderTriangles(source);
    if (ordered !== source) indices.setArray(source.constructor.from(ordered));
  }
}
