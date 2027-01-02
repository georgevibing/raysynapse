import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { basisTestSkipReason } from '../raysynapse/assets/basis.mjs';
import { PAGES_WORDS, checksum } from '../raysynapse/assets/cluster-pack.mjs';
import { LEAST, MIPS_TAG, TAIL, levelsAway, mipSection, streamImage } from '../raysynapse/assets/mips.mjs';
import { compressMipsToUastc, encoder, pngMips } from '../raysynapse/assets/textures.mjs';
import { importModel } from '../raysynapse/animation/model.mjs';
import { glb, paint } from '../examples/kit-check/reference/mesh.mjs';

const chain = (width, height) => {
  const mips = [];
  for (let w = width, h = height; ; w = Math.max(1, w >> 1), h = Math.max(1, h >> 1)) {
    mips.push(Uint8Array.from({ length: 4 * w * h }, (_, i) => i * 7 + mips.length));
    if (w === 1 && h === 1) return { name: 'paint', width, height, format: 0, mips };
  }
};
// What PagesFile does, in memory.
const memory = () => ({ first: PAGES_WORDS, parts: [], add(parts) { for (const p of parts) { this.parts.push(p); this.first += p.length; } } });

test('the large levels of an image go and at most 128 texels stay', () => {
  const away = (width, height) => levelsAway(chain(width, height));
  assert.equal(LEAST, 512);
  assert.equal(TAIL, 128);
  assert.deepEqual([away(256, 256), away(511, 511), away(512, 512), away(1024, 1024), away(4096, 4096)], [0, 0, 2, 3, 5]);
  assert.deepEqual([away(1024, 256), away(1024, 8), away(1024, 4)], [3, 1, 0], 'Every first level has whole blocks');
  assert.equal(away(1000, 1000), 1, '500 texels can go to a card in blocks, 250 cannot');
  assert.equal(levelsAway({ ...chain(1024, 1024), mips: chain(1024, 1024).mips.slice(0, 1) }), 0, 'An image without mip levels stays');
});

test('an image comes back whole from both files', () => {
  const image = chain(1024, 512), pages = memory(), { tail, record } = streamImage(image, pages);
  assert.deepEqual([tail.width, tail.height, tail.mips.length, record.away, record.kinds.length], [128, 64, 8, 3, 1]);
  const words = Uint32Array.from(pages.parts.flatMap((p) => [...p]));
  const read = record.kinds[0].map(({ at, words: size, sum }) => {
    const part = words.slice(at - PAGES_WORDS, at - PAGES_WORDS + size);
    assert.equal(checksum(part), sum);
    return new Uint8Array(part.buffer);
  });
  assert.deepEqual([...read, ...tail.mips], image.mips);
  assert.equal(streamImage(chain(256, 256), pages), null);
  // The chunk, and one far inside a large file.
  assert.equal(mipSection([]), null);
  const { tag, version, flags, bytes } = mipSection([{ image: 3, width: 1024, height: 512, levels: 11, away: 1, kinds: [[{ at: 5 * 2 ** 32 + 7, words: 9, sum: 11 }]] }]);
  assert.deepEqual([tag, version, flags], [MIPS_TAG, 1, 1]);
  assert.deepEqual([...new Uint32Array(bytes.buffer)], [1, 3, 1024, 512, 11, 1, 1, 7, 5, 9, 11]);
});

test('universal blocks are there a second time as a desktop card reads them', async (t) => {
  const skip = basisTestSkipReason('encoder');
  if (skip) return t.skip(skip);
  const basis = await encoder(), side = 512, data = Uint8Array.from({ length: 4 * side * side }, (_, i) => (i % 4 === 3 ? 255 : (i * 31 + (i >> 11)) & 255));
  const map = pngMips({ width: side, height: side, data }, true), usual = compressMipsToUastc(basis, map, true), both = compressMipsToUastc(basis, map, true, { stream: true });
  assert.equal(usual.bc7, undefined);
  assert.deepEqual(both.mips, usual.mips, 'The universal blocks are the same');
  assert.deepEqual(both.bc7.map((x) => x.length), [side * side, side * side / 4]);
  assert.notDeepEqual(both.bc7[0], both.mips[0]);
  // The mode of a BC7 block is its lowest set bit. No bit at all is an invalid block.
  assert(both.bc7.every((level) => level.every((x, i) => i % 16 || x)));
  const pages = memory(), { tail, record } = streamImage(both, pages);
  assert.equal(tail.bc7, undefined);
  assert.equal(record.kinds.length, 2);
  assert.equal(pages.first - PAGES_WORDS, 2 * (side * side + side * side / 4) / 4);
});

test('a model with --stream leaves the levels of its images beside it', async (t) => {
  const folder = mkdtempSync(join(tmpdir(), 'rs-mips-'));
  t.after(() => rmSync(folder, { recursive: true, force: true }));
  const source = join(folder, 'wall.glb'), plate = { at: [[0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0]], normal: Array(4).fill([0, 0, 1]), uv: [[0, 1], [1, 1], [1, 0], [0, 0]], index: [0, 1, 2, 0, 2, 3] };
  const { writeFileSync } = await import('node:fs');
  writeFileSync(source, glb(plate, paint(512, 1, [.4, .3, .2])));
  await importModel(source, join(folder, 'whole.pack'));
  const usual = readFileSync(join(folder, 'whole.pack')), whole = await importModel(source, join(folder, 'whole.pack'));
  assert.equal(whole.pages, undefined);
  assert(!usual.includes(MIPS_TAG));
  const split = await importModel(source, join(folder, 'wall.pack'), { stream: true }), pack = readFileSync(join(folder, 'wall.pack')), file = readFileSync(join(folder, 'wall.pages'));
  assert.equal(split.pages.bytes, file.length);
  const away = 3 * 4 * (512 ** 2 + 256 ** 2);
  assert.equal(file.length, 4 * PAGES_WORDS + away);
  const chunk = pack.indexOf(MIPS_TAG);
  assert.deepEqual([pack.readUInt32LE(chunk + 4), pack.readUInt32LE(chunk + 8), pack.readUInt32LE(chunk + 16)], [1, 1, 3]);
  assert.equal(usual.length - pack.length, away - 16 - pack.readUInt32LE(chunk + 12), 'Nothing else changes');
  // The report names whole images.
  assert.deepEqual(split.textures.map(({ width, levels, storedBytes }) => [width, levels, storedBytes]), whole.textures.map(({ width, levels, storedBytes }) => [width, levels, storedBytes]));
});
