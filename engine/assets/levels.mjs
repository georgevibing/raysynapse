import assert from 'node:assert/strict';

// The optional LODS chunk of the SCENE002 extension table, version 1. Simpler versions of a draw's
// triangles over the same vertices. A reader that skips it draws every mesh in full.
//   uint32 levels, levels x { uint32 draw, uint32 firstIndex, uint32 indexCount, float32 error },
//   uint32 indices, indices x uint32 vertex
// Writing a pack needs no installed packages. simpler.mjs makes the versions and does.
export const LEVEL_TAG = 'LODS';
export const LEVEL_VERSION = 1;
const CHUNK_BYTES = 0xffffffff; // The length of a chunk is a uint32.

// Draws that share a mesh share its triangles in the file.
export function levelSection(draws) {
  const table = [], chunks = [], at = new Map();
  let total = 0;
  const bytes = () => 8 + table.length * 16 + total * 4;
  for (const [draw, { levels = [] }] of draws.entries())
    for (const level of levels) {
      if (!at.has(level)) {
        if (bytes() + 16 + level.index.byteLength > CHUNK_BYTES) break;
        at.set(level, total);
        chunks.push(level.index);
        total += level.index.length;
      }
      table.push([draw, at.get(level), level.index.length, level.error]);
    }
  if (!table.length) return null;
  const out = new Uint8Array(bytes()), view = new DataView(out.buffer);
  let o = 0;
  const uint = (x) => { view.setUint32(o, x, true); o += 4; };
  uint(table.length);
  for (const [draw, first, count, error] of table) {
    assert(error >= 0 && Number.isFinite(error), 'The error of a detail level must be finite and at least 0');
    uint(draw); uint(first); uint(count);
    view.setFloat32(o, error, true);
    o += 4;
  }
  uint(total);
  for (const chunk of chunks) {
    out.set(new Uint8Array(chunk.buffer, chunk.byteOffset, chunk.byteLength), o);
    o += chunk.byteLength;
  }
  return { tag: LEVEL_TAG, version: LEVEL_VERSION, flags: 0, bytes: out };
}
