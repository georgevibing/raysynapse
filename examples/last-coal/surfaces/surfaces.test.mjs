import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import sources from './sources.json' with { type: 'json' };

const bytes = readFileSync(new URL(sources.output, import.meta.url));
const chain = 1398100;

test('four complete texture chains match the registered pack', () => {
  assert.equal(bytes.length, 4 * chain);
  assert.equal(createHash('sha256').update(bytes).digest('hex'), sources.outputSha256);
});

for (const [material, { id }] of sources.materials.entries()) {
  test(`${id} normal and height channels agree`, () => {
    let offset = (material * 2 + 1) * chain;
    for (let size = 512; size >= 1; size /= 2) {
      const height = (x, y) => bytes[offset + 4 * (((y + size) % size) * size + (x + size) % size) + 2];
      let u = 0, v = 0;
      for (let y = 0; y < size; y++) {
        for (let x = 0; x < size; x++) {
          const i = offset + 4 * (y * size + x);
          const nx = bytes[i] / 127.5 - 1;
          const ny = bytes[i + 1] / 127.5 - 1;
          assert(nx * nx + ny * ny < 1, 'normal must reconstruct positive Z');
          if (size === 512) {
            u += nx * (height(x - 1, y) - height(x + 1, y));
            v += ny * (height(x, y - 1) - height(x, y + 1));
          }
        }
      }
      // Positive DirectX normal components follow falling height, including
      // the row and column where the repeating sampler crosses the tile.
      if (size === 512) assert(u > 0 && v > 0, 'check orientation or registration');
      offset += size * size * 4;
    }
    assert.equal(offset, (material * 2 + 2) * chain);
  });
}
