// SPDX-License-Identifier: MIT
// Freeze checks for v2 compiled binary assets (I3) and fuzz checks for the JS pack reader
// examples/game/bake-surfaces.mjs (M6).
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readdirSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { packed } from '../engine/assets/fidelity-reference.mjs';
import { neutralLobes, readLobeChunk } from '../engine/assets/lobes.mjs';
import { writePack } from '../engine/assets/pack.mjs';
import { decodeLevel } from '../engine/animation/level.mjs';
import { writeRig } from '../engine/animation/pack.mjs';
import { bakeSurfaces } from '../examples/game/bake-surfaces.mjs';
import { goldenLevel, goldenShots } from './golden-level.mjs';
import { decodeRigPack, decodeScenePack } from './pack-decode.mjs';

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

// The lobed scene of v2-lobed.pack: the decoded records of baseline-uastc.pack with material
// lobes on its first material, the sRGB texture as the sheen colour map and the linear one as
// the transmission map.
function lobedScene() {
  const scene = readMinimalSceneV1(readFileSync(join(GOLDEN, 'baseline-uastc.pack')));
  const lobes = {
    ...neutralLobes(), transmission: 0.5, ior: 1.4, thickness: 0.25, attenuationColour: [0.6, 0.8, 1],
    attenuationDistance: 0.75, sheenColour: [0.9, 0.7, 0.8], sheenRoughness: 0.5, specular: 0.8,
    specularColour: [1, 0.9, 0.8], anisotropy: 0.6, anisotropyRotation: 0.25,
  };
  const srgb = scene.textures.findIndex((t) => t.format === 10);
  const linear = scene.textures.findIndex((t) => t.format === 9);
  assert(srgb >= 0 && linear >= 0, 'baseline-uastc.pack has an sRGB and a linear texture');
  scene.materials[0].lobes = { ...lobes, sheenColourMap: srgb, transmissionMap: linear };
  return scene;
}

test('current writers reproduce the frozen lobed v2 fixtures byte-for-byte (v2-lobed.pack, v2-lobed.rig)', () => {
  const dir = mkdtempSync(join(tmpdir(), 'rs-golden-lobed-'));
  try {
    const frozenPack = readFileSync(join(GOLDEN, 'v2-lobed.pack'));
    const packRev = readV2ToolRevision(frozenPack, 'SCENE002', 'v2-lobed.pack');
    const packOut = join(dir, 'v2-lobed.pack');
    writePack(packOut, lobedScene(), { toolRevision: packRev });
    assert.ok(readFileSync(packOut).equals(frozenPack), 'writePack lobed output drifted from frozen v2-lobed.pack');

    const frozenRig = readFileSync(join(GOLDEN, 'v2-lobed.rig'));
    const rigRev = readV2ToolRevision(frozenRig, 'SKIN0002', 'v2-lobed.rig');
    execFileSync(
      process.execPath,
      [resolve(ROOT, 'engine/animation/ribbon.mjs'), join(dir, 'ribbon.rig'), join(dir, 'v2-lobed.rig'), '--tool-revision', rigRev],
      { stdio: 'pipe' },
    );
    assert.ok(readFileSync(join(dir, 'v2-lobed.rig')).equals(frozenRig), 'ribbon.mjs lobed output drifted from frozen v2-lobed.rig');
    // The plain ribbon from the same run is still the frozen v2 ribbon.
    assert.ok(readFileSync(join(dir, 'ribbon.rig')).equals(readFileSync(join(GOLDEN, 'v2-ribbon.rig'))),
      'ribbon.mjs plain output drifted from frozen v2-ribbon.rig');
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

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

test('writeLevel reproduces the frozen film shots byte-for-byte, and a reader that does not know them skips them', () => {
  const frozen = readFileSync(join(GOLDEN, 'v1-shots.level'));
  assert.ok(goldenShots(readV2ToolRevision(frozen, 'LEVEL001', 'v1-shots.level')).equals(frozen), 'the film shots drifted from frozen tests/fixtures/golden/v1-shots.level');
  const { shots, skippedOptionalExtensions } = decodeLevel(frozen, 'v1-shots.level');
  assert.deepEqual(shots.map((s) => [s.name, s.node, s.seconds, s.keys.length]), [['Arrive', 0, 0, 3], ['Hold', 1, 2, 1]]);
  assert.equal(skippedOptionalExtensions, 0);
  const later = Buffer.from(frozen), tag = later.indexOf('SHOT');
  later.writeUInt32LE(2, tag + 4); // A later version of the chunk.
  assert.equal(decodeLevel(later, 'v1-shots.level').skippedOptionalExtensions, 1);
  for (let cut = 0; cut < frozen.length; ++cut) assert.throws(() => decodeLevel(frozen.subarray(0, cut), 'v1-shots.level'), /v1-shots\.level/);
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

// The LOBE chunk through every JavaScript reader that walks a pack: the matrix decoder sets the
// lobes (scene and rig), fidelity-reference and bake-surfaces skip it as optional data.
test('JavaScript pack readers read or skip the LOBE chunk, and refuse damaged chunks by name', () => {
  const lobedPack = readFileSync(join(GOLDEN, 'v2-lobed.pack'));
  const decoded = decodeScenePack(lobedPack);
  assert.deepEqual(decoded.extensions.map(({ tag, version, flags }) => [tag, version, flags]), [['LOBE', 1, 0]]);
  assert.equal(decoded.skippedOptionalExtensions, 0);
  const expected = lobedScene().materials[0].lobes;
  const lobes = decoded.materials[0].lobes;
  for (const key of ['transmission', 'ior', 'sheenRoughness', 'anisotropy', 'attenuationDistance', 'transmissionMap', 'sheenColourMap'])
    assert.equal(lobes[key], Math.fround(expected[key]), key);
  assert.equal(decoded.materials[1]?.lobes, undefined, 'Only the first material has lobes');
  const rig = decodeRigPack(readFileSync(join(GOLDEN, 'v2-lobed.rig')));
  assert.deepEqual(rig.scene.extensions.map(({ tag }) => tag), ['LOBE']);
  assert.equal(rig.scene.materials[0].lobes.sheenColourMap, 0);
  assert.equal(rig.scene.materials[0].lobes.anisotropyMap, 1);
  // Control: the plain v2 fixtures have no chunk and no lobes.
  assert.deepEqual(decodeScenePack(readFileSync(join(GOLDEN, 'v2-uastc.pack'))).extensions, []);
  assert.equal(decodeRigPack(readFileSync(join(GOLDEN, 'v2-ribbon.rig'))).scene.materials[0].lobes, undefined);

  const at = lobedPack.indexOf(Buffer.from('LOBE\x01\0\0\0', 'latin1'));
  assert(at > 0 && lobedPack.indexOf(Buffer.from('LOBE', 'latin1'), at + 1) < 0);
  const payload = lobedPack.subarray(at + 16);
  // A reader without lobes support (unknown tag) and a newer version skip and count it.
  for (const patch of [(b) => b.write('XOBE', at, 'latin1'), (b) => b.writeUInt32LE(2, at + 4)]) {
    const copy = Buffer.from(lobedPack);
    patch(copy);
    const skipped = decodeScenePack(copy);
    assert.equal(skipped.skippedOptionalExtensions, 1);
    assert.equal(skipped.materials[0].lobes, undefined, 'The base material is kept');
  }
  // A newer version marked required is refused naming the chunk.
  {
    const copy = Buffer.from(lobedPack);
    copy.writeUInt32LE(2, at + 4);
    copy.writeUInt32LE(1, at + 8);
    assert.throws(() => decodeScenePack(copy), /'LOBE' v2/);
  }
  // Damaged payloads, read directly: truncated, short record, map past the textures, NaN factor.
  const textures = decoded.textures.length;
  assert.throws(() => readLobeChunk(payload.subarray(0, 3), 4, textures), /LOBE v1: the chunk is shorter/);
  assert.throws(() => readLobeChunk(payload.subarray(0, payload.length - 4), 4, textures), /length does not match/);
  const map = Buffer.from(payload);
  map.writeInt32LE(textures, 4 + 4 + 17 * 4); // transmissionMap
  assert.throws(() => readLobeChunk(map, 4, textures), /past the texture count/);
  const nan = Buffer.from(payload);
  nan.writeFloatLE(Number.NaN, 8);
  assert.throws(() => readLobeChunk(nan, 4, textures), /MaterialLobes::transmission/);
  assert.equal(readLobeChunk(payload, 4, textures).length, 1, 'Control: the unchanged payload reads');
  // Length past the file, through the decoder.
  const past = Buffer.from(lobedPack);
  past.writeUInt32LE(payload.length + 64, at + 12);
  assert.throws(() => decodeScenePack(past), /'LOBE' is truncated/);
  // Every cut inside the extension table is refused with an assertion, never a RangeError.
  for (let cut = at - 4; cut < lobedPack.length; ++cut)
    assert.throws(() => decodeScenePack(lobedPack.subarray(0, cut)), (err) => !(err instanceof RangeError), `cut ${cut}`);

  // fidelity-reference reads uncompressed packs: a lobed RGBA pack is accepted, the chunk skipped.
  const dir = mkdtempSync(join(tmpdir(), 'rs-lobed-readers-'));
  try {
    const scene = readMinimalSceneV1(readFileSync(join(GOLDEN, 'baseline-studio.pack')));
    scene.textures = [{ name: 'sheen', width: 1, height: 1, format: 1, mips: [new Uint8Array([255, 200, 150, 255])] }];
    scene.materials[0].lobes = { ...neutralLobes(), sheenColour: [1, 1, 1], sheenColourMap: 0 };
    const file = join(dir, 'lobed-rgba.pack');
    writePack(file, scene);
    assert.equal(packed(file).textures.length, 1);
    assert.equal(decodeScenePack(readFileSync(file)).materials[0].lobes.sheenColourMap, 0);
    // A clear coat beside the lobes of another material, and on one that has both.
    const coat = { coat: 0.75, coatRoughness: 0.25, coatNormalScale: 0.5, coatMap: 0, coatRoughnessMap: -1, coatNormalMap: 0 };
    scene.materials[0].lobes = { ...scene.materials[0].lobes, ...coat };
    if (scene.materials[1]) scene.materials[1].lobes = { ...neutralLobes(), ...coat, coat: 0.5 };
    const varnished = join(dir, 'coated.pack');
    writePack(varnished, scene);
    const coated = decodeScenePack(readFileSync(varnished));
    assert.deepEqual(coated.extensions.map(({ tag }) => tag), ['LOBE', 'COAT']);
    assert.equal(coated.skippedOptionalExtensions, 0);
    assert.deepEqual({ ...coated.materials[0].lobes, ...coat }, coated.materials[0].lobes);
    assert.equal(coated.materials[0].lobes.sheenColourMap, 0);
    if (scene.materials[1]) assert.equal(coated.materials[1].lobes.coat, 0.5);
    // A reader that does not know COAT skips it and keeps the other lobes.
    const older = readFileSync(varnished);
    older.write('XOAT', older.lastIndexOf('COAT'), 'latin1');
    const uncoated = decodeScenePack(older);
    assert.equal(uncoated.skippedOptionalExtensions, 1);
    assert.equal(uncoated.materials[0].lobes.coat, undefined);
    assert.equal(uncoated.materials[0].lobes.sheenColourMap, 0);
    // bake-surfaces passes a lobed pack through unchanged; the chunk is optional data. (It reads
    // uncompressed station packs only, so not the UASTC v2-lobed.pack.)
    const palette = Buffer.alloc(4 * (768 + (4 * 256 * 256 - 1) / 3), 0x40);
    assert.ok(bakeSurfaces(readFileSync(file), palette).equals(readFileSync(file)));
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

// The rig-level extension table sits before the embedded SCENE002. No frozen fixture carries a
// chunk there, so write one: decodeRigPack must step over it by its length and read the same
// scene, LOBE chunk included. Until 47ac8d7 the decoder added the length before reading it and
// failed here (review G2).
test('decodeRigPack steps over an optional rig-level chunk (writeRig rigExtensions)', () => {
  const dir = mkdtempSync(join(tmpdir(), 'rs-rig-chunk-'));
  try {
    const corners = [[-0.5, 0, 0], [0.5, 0, 0], [0, 1, 0]];
    const vertices = new Float32Array(corners.flatMap((p) => [...p, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 1, 1, 1]));
    const skin = new Uint32Array(16 * 3);
    const weights = new Float32Array(skin.buffer);
    for (let i = 0; i < 3; ++i) weights[i * 16 + 8] = 1;
    const rig = { bones: [{ name: 'base', parent: -1 }], bindings: [{ bone: 0 }], influences: [skin] };
    const mesh = {
      draws: [{ node: 0, material: 0, first: 0, count: 3, min: [-0.5, 0, 0], max: [0.5, 1, 0] }],
      materials: [{ name: 'Velvet', factors: [0.5, 0.5, 0.5, 1, 0, 0, 0, 1, 0, 1, 0], maps: [-1, -1, -1], both: true,
        lobes: { ...neutralLobes(), sheenColour: [0.9, 0.7, 0.8], sheenRoughness: 0.5 } }],
      vertices: [vertices],
      indices: [new Uint32Array([0, 1, 2])],
    };
    const plain = join(dir, 'plain.rig'), chunked = join(dir, 'chunked.rig');
    writeRig(plain, rig, mesh, { name: 'Strip' });
    const payload = Buffer.from('rig-level chunk payload', 'latin1');
    writeRig(chunked, rig, mesh, { name: 'Strip', rigExtensions: [{ tag: 'XRIG', version: 1, flags: 0, bytes: payload }] });
    const [a, b] = [readFileSync(plain), readFileSync(chunked)];
    // Control: the chunk is written (16-byte header and payload), so the read below steps over it.
    assert.equal(b.length - a.length, 16 + payload.length);
    assert(b.indexOf(Buffer.from('XRIG', 'latin1')) > 0 && a.indexOf(Buffer.from('XRIG', 'latin1')) < 0);
    const [left, right] = [decodeRigPack(a), decodeRigPack(b)];
    assert.deepEqual(right.bones, left.bones);
    assert.deepEqual(right.scene.extensions.map(({ tag }) => tag), ['LOBE']);
    assert.deepEqual(right.scene.materials, left.scene.materials);
    assert.equal(right.scene.materials[0].lobes.sheenRoughness, 0.5);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

// The C++ golden test compares the JSON fixtures byte for byte. A checkout that converts them to
// CRLF (core.autocrlf on Windows) fails there, so keep them out of line-ending conversion.
test('frozen golden text fixtures keep LF and are excluded from line-ending conversion', () => {
  const texts = readdirSync(GOLDEN).filter((name) => name.endsWith('.json'));
  assert.ok(texts.length >= 4, 'golden JSON fixtures are missing');
  for (const name of texts) assert.ok(!readFileSync(join(GOLDEN, name)).includes(13), `${name} contains CR bytes`);
  let inRepository = true;
  try {
    execFileSync('git', ['rev-parse', '--is-inside-work-tree'], { cwd: ROOT, stdio: 'ignore' });
  } catch {
    inRepository = false; // A source archive has no attributes to check.
  }
  if (!inRepository) return;
  const attributes = execFileSync('git', ['check-attr', 'text', '--', ...texts.map((name) => `tests/fixtures/golden/${name}`)], {
    cwd: ROOT,
    encoding: 'utf8',
  });
  for (const line of attributes.trim().split('\n')) assert.match(line, /: text: unset$/, line);
});
