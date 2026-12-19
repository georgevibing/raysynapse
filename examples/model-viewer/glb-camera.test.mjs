import assert from 'node:assert/strict';
import test from 'node:test';
import { packGlb } from './web/pack-glb.mjs';
import { REPORT_LIMITS } from './web/import-report.mjs';

const lens = { type: 'perspective', name: 'Lens', perspective: { yfov: 0.9, znear: 0.1 } };
const ortho = { type: 'orthographic', orthographic: { xmag: 2, ymag: 2, znear: 0, zfar: 10 } };

// A real binary triangle plus author-supplied nodes. No DOM or image decoders.
function glb(overrides = {}) {
  const json = Buffer.from(JSON.stringify({
    asset: { version: '2.0' }, scene: 0, scenes: [{ nodes: [0, 1] }],
    nodes: [{ mesh: 0 }, { camera: 0 }], cameras: [lens],
    buffers: [{ byteLength: 36 }], bufferViews: [{ buffer: 0, byteLength: 36 }],
    accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3',
      min: [0, 0, 0], max: [1, 1, 0] }],
    meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }], ...overrides,
  }));
  const size = (json.length + 3) & ~3;
  const bytes = Buffer.alloc(20 + size + 8 + 36, 32);
  [0x46546c67, 2, bytes.length, size, 0x4e4f534a].forEach((v, i) => bytes.writeUInt32LE(v, 4 * i));
  json.copy(bytes, 20);
  bytes.writeUInt32LE(36, 20 + size);
  bytes.writeUInt32LE(0x004e4942, 24 + size);
  [0, 0, 0, 1, 0, 0, 0, 1, 0].forEach((v, i) => bytes.writeFloatLE(v, 28 + size + i * 4));
  return bytes;
}

const extract = (spec) => packGlb(glb(spec), { camera: true });

test('camera metadata is opt-in and leaves SCENE001, warnings and framing report unchanged', async () => {
  const bytes = glb();
  const ordinary = await packGlb(bytes.buffer);
  const { camera, cameraHint, ...packed } = await packGlb(bytes, { camera: true });
  assert.deepEqual(packed, ordinary);
  assert.equal(ordinary.report.features.approximated.some((x) => x.code === 'scene.cameras_omitted'), true);
  assert.deepEqual(camera, {
    node: 1, index: 0, name: 'Lens', eye: [0, 0, 0], forward: [0, 0, -1],
    up: [0, 1, 0], right: [1, 0, 0], yfov: 0.9, aspect: null, znear: 0.1, zfar: null,
  });
  assert.equal(cameraHint, '');
});

test('parent TRS, child matrix and roll share the mesh coordinate frame', async () => {
  const s = Math.SQRT1_2;
  const { camera } = await extract({
    scene: 1, scenes: [{ nodes: [3] }, { nodes: [0, 1] }],
    nodes: [
      { mesh: 0 },
      { translation: [3, 5, 1], rotation: [0, s, 0, s], scale: [2, 2, 2], children: [2] },
      { name: 'Rolled', camera: 1, matrix: [0, 3, 0, 0, -2, 0, 0, 0, 0, 0, 4, 0, 1, 2, 3, 1] },
      { camera: 0 },
    ],
    cameras: [lens, { ...lens, perspective: { ...lens.perspective, zfar: 90, aspectRatio: 1.5 } }],
  });
  assert.deepEqual([camera.node, camera.index, camera.name], [2, 1, 'Rolled']);
  assert.deepEqual([camera.yfov, camera.aspect, camera.znear, camera.zfar], [0.9, 1.5, 0.1, 90]);
  assert.deepEqual(camera.eye, [9, 9, -1]);
  assert.ok(Math.abs(camera.forward[0] + 1) < 1e-6);
  assert.ok(Math.abs(camera.up[2] - 1) < 1e-6);
  assert.ok(Math.abs(camera.right[1] - 1) < 1e-6);
});

test('choose the first usable static instance in scene order, skipping animated ancestors', async () => {
  const spec = {
    nodes: [{ mesh: 0 }, { children: [2] }, { camera: 0 }, { camera: 0 }, { camera: 1 }],
    cameras: [lens, ortho],
    animations: [{ channels: [{ target: { node: 1, path: 'rotation' } }] }],
  };
  const skipped = await extract(spec);
  assert.equal(skipped.camera, null);
  assert.match(skipped.cameraHint, /Animated camera or parent/);
  const mixed = await extract({ ...spec, scenes: [{ nodes: [4, 0, 1, 3] }] });
  assert.equal(mixed.camera.node, 3);
  assert.equal((await extract({ cameras: [ortho] })).camera, null);
  assert.match((await extract({ cameras: [ortho] })).cameraHint, /Orthographic/);
  assert.match((await extract({ scenes: [{ nodes: [0] }] })).cameraHint, /active scene/);
});

test('unsupported transforms, projection precision and unknown animation targets retain the orbit', async () => {
  for (const pose of [
    { translation: [0, 0, 1e20] }, { scale: [-1, 1, 1] },
    { matrix: [1, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1] },
  ]) assert.match((await extract({ nodes: [{ mesh: 0 }, { ...pose, camera: 0 }] })).cameraHint, /transform/);
  for (const invalid of [{ yfov: Math.PI }, { yfov: 1e-50 }, { aspectRatio: 1e50 },
    { znear: 1, zfar: 1 + 1e-9 }, { znear: 1e-50 }, { znear: 1e20, zfar: 2e20 }]) {
    const { camera, cameraHint } = await extract({
      cameras: [{ ...lens, perspective: { ...lens.perspective, ...invalid } }],
    });
    assert.equal(camera, null);
    assert.match(cameraHint, /projection/);
  }
  for (const channels of [[{ target: { path: 'pointer' } }], Array(REPORT_LIMITS.maxScanItems).fill({})])
    assert.match((await extract({ animations: [{ channels }] })).cameraHint, /animation/);
});

test('opt-in still rejects malformed GLBs, references and cycles through the packer', async () => {
  await assert.rejects(packGlb(glb().subarray(0, 15), { camera: true }), /length/);
  await assert.rejects(extract({ cameras: [] }), /Invalid camera reference/);
  await assert.rejects(extract({ nodes: [{ mesh: 0 }, { camera: 0, children: [1] }] }), /Cycle/);
});
