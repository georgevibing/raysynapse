import test from 'node:test';
import assert from 'node:assert/strict';
import { compareCapture } from './compare.mjs';
import { height, width, sha, variants, path } from './verify.mjs';

function fixture() {
  const routeSteps = path(2, 'orbit');
  const source = { mode: 'capture', width, height, samples: 1, frames: 1, warm: 1, route: 'orbit',
    requested: ['studio'], looks: variants, routeSteps, hashRoute: sha(JSON.stringify(routeSteps)) };
  const rows = routeSteps.map(({ tick, yaw, pitch, light }) => ({
    cpuMs: .2, wallMs: 1, view: { ...variants.studio, width, height, seconds: tick / 60,
      samples: 1, photometric: false, shadowResolution: 2048, temporal: true, feedback: .9, jitter: true,
      eye: [3, 5, -2], exposure: 1, fovY: 42 * Math.PI / 180,
      forward: [-Math.sin(yaw) * Math.cos(pitch), -Math.sin(pitch), -Math.cos(yaw) * Math.cos(pitch)],
      direction: [Math.sin(light + .8) * Math.cos(.56), Math.sin(.56), Math.cos(light + .8) * Math.cos(.56)] },
  }));
  const images = { native: Buffer.alloc(width * height * 4), web: Buffer.alloc(width * height * 4) };
  images.web[4] = 71;
  const reports = ['native', 'web'].map(api => ({ api, name: 'studio', profile: 'capture',
    sampleCount: 1, warmup: 1, output: [{ i: 1, digest: sha(images[api]) }] }));
  const run = () => compareCapture(source, { mode: 'capture', reports }, 'studio', () => rows, (dir, i) => {
    assert.equal(i, 1);
    return { width, height, data: images[dir.split('-')[0]] };
  });
  return { run, images, reports, rows, source };
}

test('match warm captures using the file index and submitted simulation time', () => {
  const { run } = fixture();
  const report = run();
  assert.equal(report.frames, 1);
  assert.deepEqual(report.worst, [
    { fileIndex: 1, tick: 1, x: 1, y: 0, peak: 71, a: [0, 0, 0], b: [71, 0, 0] },
  ]);
});

test('reject replaced images, sparse captures, stale views, wrong routes and missing APIs', () => {
  const { run, images, reports, rows, source } = fixture();
  images.web[4]++;
  assert.throws(run, /digest/);
  images.web[4]--;
  rows[1].view.seconds = 0;
  assert.throws(run, /time/);
  rows[1].view.seconds = 1 / 60;
  source.routeSteps[1].yaw++;
  assert.throws(run, /hash/);
  source.hashRoute = sha(JSON.stringify(source.routeSteps));
  reports[0].output.length = 0;
  assert.throws(run, /capture-at/);
  reports.shift();
  assert.throws(run, /one native/);
});
