import test from 'node:test';
import assert from 'node:assert/strict';
import { width, height, variants, pixels, path, checkNormals, checkMipPalette, checkFrame, parseStage, summary, budgets } from './verify.mjs';

function example() {
  const request = path(8, 'orbit').at(-1);
  const a = request.light + .8;
  const x = request.yaw, y = request.pitch;
  const look = variants.cinema;
  const view = { ...look, width, height, samples: 1, seconds: request.tick / 60, photometric: false,
    shadowResolution: 2048, temporal: true, feedback: .9, jitter: true, eye: [3, 5, -2],
    forward: [-Math.sin(x) * Math.cos(y), -Math.sin(y), -Math.cos(x) * Math.cos(y)],
    direction: [Math.sin(a) * Math.cos(.56), Math.sin(.56), Math.cos(a) * Math.cos(.56)],
    fovY: 42 * Math.PI / 180, exposure: 1 };
  return { request, look, row: { cpuMs: .2, wallMs: 1.5, gpuMs: 1, sceneMs: .4, lightMs: .2,
    resolveMs: .3, videoBytes: 12345, view } };
}
test('Guard the real view, lights, sampling and measured finish', () => {
  const { row, request, look } = example();
  checkFrame(row, request, look, 1, true);
  for (const [k,v] of Object.entries({ width: 20, height: 20, shadowResolution: 1024, seconds: 0,
    samples: 4, jitter: false, photometric: true, temporal: false, exposure: 2, feedback: 0,
    eye: [NaN, 0, 0], forward: [0,0,1], direction: [0,0,1], filmic: false, contrast: 1,
    fovY: .1, bloom: 0, temperature: 0, debug: 3 })) {
    assert.throws(() => checkFrame({ ...row, view: { ...row.view, [k]:v } }, request, look, 1, true), k);
  }
  checkFrame({ ...row, view: { ...row.view, samples: 4, photometric: true } }, request, look, 4, true);
});
test('Normal proof rejects blank frames and a wrong axis even with a valid vector length', () => {
  const rgba = new Uint8Array(width * height * 4);
  assert.throws(() => checkNormals(rgba), /unit normals/);
  for (let y = -5; y < 5; y++) for (let x = -5; x < 5; x++) {
    const i = ((Math.floor(height / 2) + y) * width + Math.floor(width / 2) + x) * 4;
    rgba.set([128, 127, 255, 255], i);
  }
  checkNormals(rgba, [0, 0, 1]);
  assert.throws(() => checkNormals(rgba, [1, 0, 0]), /world normal/);
});

test('Mip inspection needs a visible chain and single-frame sampling', () => {
  const { row, request } = example();
  const look = variants.debug7;
  Object.assign(row.view, look, { temporal: false, jitter: false, feedback: 0 });
  checkFrame(row, request, look, 1, true);
  assert.throws(() => checkFrame({ ...row, view: { ...row.view, temporal: true } }, request, look, 1, true));
  const image = new Uint8Array(width * height * 4).fill(128);
  assert.throws(() => checkMipPalette(image), /mip chain/);
  for (let i = 0; i < 100; ++i) image.set([0, 255, 164, 255], i * 4);
  checkMipPalette(image);
});
test('Normal inspection needs mode 6 with no temporal reconstruction', () => {
  const { row, request } = example();
  const look = variants.debug6;
  Object.assign(row.view, look, { temporal: false, jitter: false, feedback: 0 });
  checkFrame(row, request, look, 1, true);
  for (const change of [{ debug: 5 }, { jitter: true }, { temporal: true }, { feedback: .9 }]) {
    const view = { ...row.view, ...change };
    assert.throws(() => checkFrame({ ...row, view }, request, look, 1, true));
  }
});
test('Reject inferred, reversed and inconsistent sample data', () => {
  const { row, request, look } = example();
  assert.throws(() => checkFrame(row, request, look, 1, false));
  for (const [k,v] of Object.entries({ gpuMs: 0, cpuMs: -2, lightMs: undefined, sceneMs: 2, wallMs: .1,
    videoBytes: Infinity, resolveMs: -1 }))
    assert.throws(() => checkFrame({ ...row, [k]:v }, request, look, 1, true));
});
test('Nearest-rank p95 and strict per-trial limits', () => {
  const rows = Array.from({length: 360}, (_, i) =>
    ({ gpuMs: i < 342 ? 16.67 : 19.999, cpuMs: i < 342 ? 4 : 8, videoBytes: 1024 ** 3 - 1 }));
  const r = summary(rows);
  assert.deepEqual(budgets(r), []);
  assert.equal(r.cpuMs.p95, 4);
  assert.equal(r.gpuMs.p99, 19.999);
  rows[0] = { gpuMs: 17.1, cpuMs: 4.1, videoBytes: 1024 ** 3 };
  assert.deepEqual(budgets(summary(rows)), ['gpu p95', 'CPU p95', 'payload']);
  for (let i = 0; i < 4; ++i) rows[i] = { gpuMs: 20, cpuMs: 8.001, videoBytes: 1024 ** 3 };
  assert.deepEqual(budgets(summary(rows)), ['gpu p95', 'gpu p99', 'CPU p95', 'CPU p99', 'payload']);
  assert.equal(budgets(summary([{ cpuMs: .01 }])), null);
});
test('Compare RGB and alpha separately across one full frame', () => {
  const a = Buffer.alloc(width * height * 4);
  const b = Buffer.from(a);
  b[0] = 2;
  b[1] = 9;
  b[3] = 1;
  b[b.length - 2] = 17;
  assert.deepEqual(pixels(a,b), {changed:2, max:17, alpha:1, mean:28/(width*height*3)});
  assert.throws(() => pixels(a, b.subarray(5)));
});
test('Reproducible route and boundary checks', () => {
  assert.deepEqual(path(10, 'orbit'), path(10, 'orbit'));
  assert.notDeepEqual(path(10, 'orbit'), path(10, 'light'));
  assert.throws(() => path(2, 'orbit', []));
  assert.throws(() => path(1, 'orbit', [{tick:2, zoom:0, yaw:0, pitch:0, light:0}]));
});

test('Stage route starts at author pose, with bounded orbit and step', () => {
  const mixed = 'view 0 0 1 0\nrig-origin -.1 2.4 .3';
  assert.deepEqual(parseStage(mixed).rigOrigin, [-.1, 2.4, .3]);
  assert.throws(() => parseStage(mixed + '\nrig-origin 0 1 2'));
  assert.throws(() => parseStage('view 0 0 1 0\nrig-origin 0 1 NaN'));
  const s = parseStage('# test\nview -.13 -.049 4.1 -.58\nkey .21 .33 .52\npoint 0 1 2 3 4 5 6 7\nspin Seconds -6');
  const route = path(420, 'orbit', null, s);
  assert.equal(s.lights, 1);
  assert.deepEqual(route[0], { tick:0, cut:false, ...s.view });
  for (const [i, p] of route.entries()) {
    assert.equal(p.tick, i);
    assert.equal(p.light, s.view.light);
    assert(Math.abs(p.yaw - s.view.yaw) < .04701);
    assert(Math.abs(p.pitch - s.view.pitch) < .01301);
    assert(p.zoom >= s.view.zoom && p.zoom <= s.view.zoom * 1.03401);
  }
  assert.throws(() => parseStage('spin Broken 0'));
  assert.throws(() => parseStage('view 1 2 3 4\nview 1 2 3 4'));
});
test('Reject simulated time without actual movement, missing lights and a stale camera orbit', () => {
  const { row, request, look } = example();
  const stage = { key:[1, 2, 3], speed:-6, lights:19 };
  const theta = stage.speed * request.tick / 60 * Math.PI / 180;
  const eye = row.view.forward.map(k => -k * 1.22 / request.zoom / Math.sin(row.view.fovY * .5));
  Object.assign(row.view, { stage:true, recenter:look.studio, samples:4, photometric:true, lights:19, key:stage.key,
    eye, radius:1, center:[0,0,0], rotorX:[Math.cos(theta), Math.sin(theta), 0] });
  checkFrame(row, request, look, 4, true, stage);
  for (const [key,x] of Object.entries({ stage:false, lights:18, eye:[10,0,3], rotorX:[1,0,0], key:[2,4,6] }))
    assert.throws(() => checkFrame({...row,view:{ ...row.view,[key]:x }}, request, look, 4, true, stage));
});

test('Take follows a fixed 30 fps clock and resets history at authored cuts', () => {
  const viewLine = 'view 0 0 1 0\n';
  const stage = parseStage(viewLine + 'cut 0 0 1 5 0 1 0\nmove 2 4 1 5 4 1 0\ncut 4 6 1 5 6 1 0');
  assert.throws(() => parseStage(viewLine + 'move 0 0 1 5 0 1 0'));
  assert.throws(() => parseStage(viewLine + 'cut 0 0 1 5 0 1 0\ncut 0 0 1 5 0 1 0'));
  assert.throws(() => path(10, 'take', null, stage));
  assert.throws(() => path(1, 'take', null, parseStage(viewLine)));
  const steps = path(9, 'take', null, stage);
  const { row, look } = example();
  const a = .8;
  Object.assign(row.view, { take: true, stage: true, samples: 4, photometric: true, recenter: true,
    key: stage.key, lights: 0, forward: [0, 0, -1],
    direction: [Math.sin(a) * Math.cos(.56), Math.sin(.56), Math.cos(a) * Math.cos(.56)] });
  for (const [i, x] of [0, .625, 2, 3.375, 4, 4, 4, 4, 6].entries()) {
    Object.assign(row.view, { eye: [x, 1, 5], seconds: i / 60, historyReset: i === 0 || i === 8 });
    checkFrame(row, steps[i], look, 4, true, stage);
  }
  for (const patch of [{ historyReset: false }, { take: false }, { eye: [4, 1, 5] }, { forward: [0, 0, 1] }])
    assert.throws(() => checkFrame({ ...row, view: { ...row.view, ...patch } }, steps[8], look, 4, true, stage));
});

test('Validate rig containment metadata when present without rejecting legacy reports or out-of-bounds controls', () => {
  const { row, request, look } = example();
  // Legacy saved rig capture without P2.4 containment fields stays readable.
  checkFrame({ ...row, view: { ...row.view, rigVertices: 256, rigTime: 0.25, firstPackedDraw: 2 } }, request, look, 1, true);

  // Fresh rig capture with containment fields, including a legitimate out-of-bounds pose at capture time.
  const rigView = {
    ...row.view,
    rigVertices: 256,
    rigTime: 0.25,
    rigClip: 0,
    rigMinimum: [-2, -2, -2],
    rigMaximum: [2, 2, 2],
    modelMinimum: [-1, -1, -1],
    modelMaximum: [1, 1, 1],
    shadowCenter: [0, 0, 0],
    shadowExtent: 2.0,
    firstPackedDraw: 2,
  };
  checkFrame({ ...row, view: rigView }, request, look, 1, true);

  // Incomplete containment fields are rejected.
  for (const key of ['rigClip', 'rigMinimum', 'rigMaximum', 'modelMinimum', 'modelMaximum', 'shadowCenter', 'shadowExtent']) {
    const partial = { ...rigView };
    delete partial[key];
    assert.throws(() => checkFrame({ ...row, view: partial }, request, look, 1, true), key);
  }

  // Malformed, non-finite or inverted containment fields are rejected.
  for (const patch of [
    { rigVertices: 0 },
    { rigTime: -0.1 },
    { rigClip: -2 },
    { rigClip: 0.5 },
    { rigMinimum: [0, NaN, 0] },
    { rigMinimum: [2, 0, 0], rigMaximum: [1, 1, 1] },
    { modelMinimum: [2, 0, 0], modelMaximum: [1, 1, 1] },
    { shadowCenter: [0, 0] },
    { shadowExtent: 0 },
    { shadowExtent: Infinity },
  ]) {
    assert.throws(() => checkFrame({ ...row, view: { ...rigView, ...patch } }, request, look, 1, true), JSON.stringify(patch));
  }
});

test('surface draw is one nonnegative actor-local index', () => {
  const view = 'view 0 0 1 0\n';
  assert.equal(parseStage(view + 'rig-surface 0').surfaceDraw, 0);
  const mark = 'rig-stamp 0 0 0 0 1 0 1 1 1 0 0 1 0 0 0.4';
  assert.equal(parseStage(view + 'rig-surface 0\n' + mark).stamp.length, 15);
  assert.throws(() => parseStage(view + mark));
  assert.throws(() => parseStage(view + 'rig-surface 0\n' + mark + ' 1'));
  for (const arg of ['-1', '1.2', '+2', '', '1 2', '2147483648', '0\nrig-surface 0'])
    assert.throws(() => parseStage(view + 'rig-surface ' + arg));
});
