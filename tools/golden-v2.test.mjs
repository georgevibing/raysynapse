// SPDX-License-Identifier: MIT
// Freeze checks for v2 compiled binary assets (I3) and fuzz checks for the JS pack reader
// examples/game/bake-surfaces.mjs (M6).
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { writePack } from '../engine/assets/pack.mjs';
import { decodeLevel } from '../engine/animation/level.mjs';
import { bakeSurfaces } from '../examples/game/bake-surfaces.mjs';
import { goldenLevel } from './golden-level.mjs';

const ROOT = resolve(import.meta.dirname, '..');
const GOLDEN = resolve(ROOT, 'tests/fixtures/golden');

function readMinimalSceneV1(buf) {
  const dv = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  let p = 8;
  const u32 = () => { const v = dv.getUint32(p, true); p += 4; return v; };
  const i32 = () => { const v = dv.getInt32(p, true); p += 4; return v; };
  const f32 = () => { const v = dv.getFloat32(p, true); p += 4; return v; };
  const str = () => { const n = u32(); const s = buf.subarray(p, p + n).toString('utf8'); p += n; return s; };
  const [nN, nD, nM, nT, nV, nI] = [u32(), u32(), u32(), u32(), u32(), u32()];
  const nodes = Array.from({ length: nN }, () => ({ name: str(), parent: i32(), matrix: Array.from({ length: 16 }, f32) }));
  const draws = Array.from({ length: nD }, () => ({
    node: u32(), material: u32(), first: u32(), count: u32(),
    min: [f32(), f32(), f32()], max: [f32(), f32(), f32()],
  }));
  const materials = Array.from({ length: nM }, () => ({
    name: str(), factors: Array.from({ length: 11 }, f32), maps: [i32(), i32(), i32()],
    blend: u32() !== 0, both: u32() !== 0,
  }));
  const verts = new Float32Array(nV * 16);
  for (let i = 0; i < verts.length; ++i) verts[i] = f32();
  const indices = new Uint32Array(nI);
  for (let i = 0; i < nI; ++i) indices[i] = u32();
  const textures = Array.from({ length: nT }, () => {
    const name = str(), width = u32(), height = u32(), format = u32(), levels = u32();
    let w = width, h = height;
    const mips = [];
    for (let l = 0; l < levels; ++l) {
      const len = format >= 3 ? Math.ceil(w / 4) * Math.ceil(h / 4) * 16 : w * h * (format === 2 ? 8 : 4);
      mips.push(new Uint8Array(buf.subarray(p, p + len)));
      p += len;
      w = Math.max(1, w >> 1);
      h = Math.max(1, h >> 1);
    }
    return { name, width, height, format, mips };
  });
  return { nodes, draws, materials, vertices: [verts], indices: [indices], textures };
}

function readV2ToolRevision(buf, expectedMagic, label) {
  assert(buf.length >= 24, `${label}: truncated v2 header`);
  const magic = buf.subarray(0, 8).toString('ascii');
  assert.equal(magic, expectedMagic, `${label}: unexpected magic '${magic}'`);
  const dv = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  const revLen = dv.getUint32(20, true);
  assert(revLen >= 1 && revLen <= 128, `${label}: invalid frozen toolRevision length ${revLen}`);
  assert(24 + revLen <= buf.length, `${label}: truncated toolRevision`);
  const rev = buf.subarray(24, 24 + revLen).toString('utf8');
  assert(!rev.includes('\0'), `${label}: toolRevision contains NUL`);
  return rev;
}

test('current SCENE002 and SKIN0002 writers reproduce frozen v2 golden fixtures byte-for-byte (I3)', () => {
  const dir = mkdtempSync(join(tmpdir(), 'rs-golden-v2-'));
  try {
    const frozenStudio = readFileSync(join(GOLDEN, 'v2-studio.pack'));
    const studioRev = readV2ToolRevision(frozenStudio, 'SCENE002', 'v2-studio.pack');
    const studioOut = join(dir, 'v2-studio.pack');
    execFileSync(
      process.execPath,
      [resolve(ROOT, 'engine/assets/studio.mjs'), studioOut, '--tool-revision', studioRev],
      { stdio: 'pipe' },
    );
    assert.ok(
      readFileSync(studioOut).equals(frozenStudio),
      'studio.mjs output drifted from frozen tests/fixtures/golden/v2-studio.pack',
    );

    const frozenRibbon = readFileSync(join(GOLDEN, 'v2-ribbon.rig'));
    const ribbonRev = readV2ToolRevision(frozenRibbon, 'SKIN0002', 'v2-ribbon.rig');
    const ribbonOut = join(dir, 'v2-ribbon.rig');
    execFileSync(
      process.execPath,
      [resolve(ROOT, 'engine/animation/ribbon.mjs'), ribbonOut, '--tool-revision', ribbonRev],
      { stdio: 'pipe' },
    );
    assert.ok(
      readFileSync(ribbonOut).equals(frozenRibbon),
      'ribbon.mjs output drifted from frozen tests/fixtures/golden/v2-ribbon.rig',
    );

    const frozenUastc = readFileSync(join(GOLDEN, 'v2-uastc.pack'));
    const uastcRev = readV2ToolRevision(frozenUastc, 'SCENE002', 'v2-uastc.pack');
    const uastcScene = readMinimalSceneV1(readFileSync(join(GOLDEN, 'baseline-uastc.pack')));
    const uastcOut = join(dir, 'v2-uastc.pack');
    writePack(uastcOut, uastcScene, { toolRevision: uastcRev });
    assert.ok(
      readFileSync(uastcOut).equals(frozenUastc),
      'writePack UASTC output drifted from frozen tests/fixtures/golden/v2-uastc.pack',
    );
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('writeLevel reproduces the frozen LEVEL001 fixture byte-for-byte and decodeLevel refuses its damage by name', () => {
  const frozen = readFileSync(join(GOLDEN, 'v1-level.level'));
  const revision = readV2ToolRevision(frozen, 'LEVEL001', 'v1-level.level');
  assert.ok(goldenLevel(revision).equals(frozen), 'writeLevel output drifted from frozen tests/fixtures/golden/v1-level.level');
  const level = decodeLevel(frozen, 'v1-level.level');
  assert.equal(level.models.length, 2);
  assert.ok(level.models.every((m) => m.pack.equals(readFileSync(join(GOLDEN, 'v2-studio.pack')))));
  assert.deepEqual(level.nodes.map((n) => n.name).slice(0, 3), ['Group', 'Studio', 'Studio.mirrored']);
  const newer = Buffer.from(frozen);
  newer.write('LEVEL002', 0, 'latin1');
  assert.throws(() => decodeLevel(newer, 'v1-level.level'), /v1-level\.level: level file v2 is not supported/);
  const feature = Buffer.from(frozen);
  feature.writeUInt32LE(1 << 3, 12);
  assert.throws(() => decodeLevel(feature, 'v1-level.level'), /unsupported feature bits 0x00000008/);
  const required = Buffer.concat([frozen.subarray(0, frozen.length - 4), Buffer.from([1, 0, 0, 0]), Buffer.from('NEXT'), Buffer.from([1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0])]);
  assert.throws(() => decodeLevel(required, 'v1-level.level'), /requires unsupported extension 'NEXT' v1/);
  const optional = Buffer.concat([frozen.subarray(0, frozen.length - 4), Buffer.from([1, 0, 0, 0]), Buffer.from('NEXT'), Buffer.from([1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0])]);
  assert.equal(decodeLevel(optional, 'v1-level.level').skippedOptionalExtensions, 1);
  // Chunks that carry bytes: the reader must skip each payload, or the next chunk and the end are misread.
  const chunk = (tag, flags, payload) => {
    const head = Buffer.alloc(12);
    head.writeUInt32LE(1, 0), head.writeUInt32LE(flags, 4), head.writeUInt32LE(payload.length, 8);
    return Buffer.concat([Buffer.from(tag, 'latin1'), head, payload]);
  };
  const withChunks = (...chunks) => {
    const count = Buffer.alloc(4);
    count.writeUInt32LE(chunks.length);
    return Buffer.concat([frozen.subarray(0, frozen.length - 4), count, ...chunks]);
  };
  const filled = withChunks(chunk('NEXT', 0, Buffer.from('twelve bytes', 'latin1')));
  assert.equal(decodeLevel(filled, 'v1-level.level').skippedOptionalExtensions, 1);
  assert.equal(decodeLevel(filled, 'v1-level.level').nodes.length, level.nodes.length);
  const two = withChunks(chunk('NEXT', 0, Buffer.alloc(5, 0xab)), chunk('MORE', 0, Buffer.alloc(3, 0xcd)));
  assert.equal(decodeLevel(two, 'v1-level.level').skippedOptionalExtensions, 2);
  const thenRequired = withChunks(chunk('NEXT', 0, Buffer.alloc(5, 0xab)), chunk('MUST', 1, Buffer.alloc(3)));
  assert.throws(() => decodeLevel(thenRequired, 'v1-level.level'), /requires unsupported extension 'MUST' v1/);
  assert.throws(() => decodeLevel(filled.subarray(0, filled.length - 1), 'v1-level.level'), /v1-level\.level/);
  for (let cut = 0; cut < frozen.length; cut += 7) assert.throws(() => decodeLevel(frozen.subarray(0, cut), 'v1-level.level'), /v1-level\.level/);
});

test('examples/game/bake-surfaces.mjs rejects truncations, bad header/chunk flags and bit flips cleanly (M6)', () => {
  const paletteStride = 768 + (4 * 256 * 256 - 1) / 3;
  const palette = Buffer.alloc(4 * paletteStride, 0x40);
  const validPack = readFileSync(join(GOLDEN, 'v2-studio.pack'));

  // Valid SCENE002 pack with no matching station material passes through unchanged.
  assert.ok(bakeSurfaces(validPack, palette).equals(validPack));

  // Nonzero headerFlags and unknown requiredFeatures must be rejected (M1).
  const badHeaderFlags = Buffer.from(validPack);
  badHeaderFlags.writeUInt32LE(0xdeadbeef, 16);
  assert.throws(() => bakeSurfaces(badHeaderFlags, palette), /headerFlags|Invalid pack field/);

  const badFeatures = Buffer.from(validPack);
  badFeatures.writeUInt32LE(1 << 2, 12);
  assert.throws(() => bakeSurfaces(badFeatures, palette), /requiredFeatures|Invalid pack field/);

  // Trailing required extension chunk must be rejected; optional chunk with version >= 1 is accepted.
  const baseWithoutExtCount = validPack.subarray(0, validPack.length - 4);
  const makeWithChunk = (tag, ver, flags, payloadLen) => {
    const hdr = Buffer.alloc(4 + 16 + payloadLen);
    hdr.writeUInt32LE(1, 0);
    hdr.write(tag, 4, 'ascii');
    hdr.writeUInt32LE(ver, 8);
    hdr.writeUInt32LE(flags, 12);
    hdr.writeUInt32LE(payloadLen, 16);
    return Buffer.concat([baseWithoutExtCount, hdr]);
  };
  assert.ok(bakeSurfaces(makeWithChunk('LOBE', 2, 0, 16), palette).length === baseWithoutExtCount.length + 36);
  assert.throws(() => bakeSurfaces(makeWithChunk('LOBE', 2, 1, 16), palette), /Unsupported required extension/);
  assert.throws(() => bakeSurfaces(makeWithChunk('LOBE', 2, 2, 16), palette), /Invalid pack field/);
  assert.throws(() => bakeSurfaces(makeWithChunk('LOBE', 0, 0, 16), palette), /Invalid pack field/);

  // Exhaustive prefix truncations: every cut 0..len-1 must throw AssertionError, never RangeError.
  for (let cut = 0; cut < validPack.length; ++cut) {
    assert.throws(
      () => bakeSurfaces(validPack.subarray(0, cut), palette),
      (err) => err instanceof assert.AssertionError,
      `Expected AssertionError at cut=${cut}`,
    );
  }

  // Flip all 8 bits at every byte offset across the entire pack: never throw RangeError/TypeError.
  const mutated = Buffer.from(validPack);
  for (let i = 0; i < validPack.length; ++i) {
    for (let b = 0; b < 8; ++b) {
      mutated[i] = validPack[i] ^ (1 << b);
      try {
        const out = bakeSurfaces(mutated, palette);
        assert(Buffer.isBuffer(out));
      } catch (err) {
        assert(err instanceof assert.AssertionError, `Unexpected ${err.name} at byte ${i} bit ${b}: ${err.message}`);
      }
      mutated[i] = validPack[i];
    }
  }
});
