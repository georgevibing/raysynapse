import assert from 'node:assert/strict';
import test from 'node:test';
import { lookAt, problemsOf } from './draw-windows.mjs';

const image = (paint) => {
  const data = Buffer.alloc(640 * 360 * 4);
  for (let i = 0; i < 640 * 360; ++i) paint(data, i * 4, i);
  return { width: 640, height: 360, data };
};
const good = { code: 0, output: 'Drew 12 frames\n', state: { stats: { triangles: 9 } }, profile: { graphics: [{ name: 'Depth', ms: 1 }] },
  picture: lookAt(image((data, at, i) => data.set([i % 256, (i >> 8) % 256, 90, 255], at))) };

test('a good run has no problems', () => assert.deepEqual(problemsOf(good), []));

test('a black picture, a message of the debug layer and an early end are found', () => {
  assert.match(problemsOf({ ...good, picture: lookAt(image((data, at) => data.set([0, 0, 0, 255], at))) }).join(), /only 1 colours.*brightness of 0%/);
  assert.deepEqual(problemsOf({ ...good, output: 'gpu: D3D12 [538] INVALID_SUBRESOURCE_STATE\ngpu: D3D12 [538] INVALID_SUBRESOURCE_STATE\n' }), ['gpu: D3D12 [538] INVALID_SUBRESOURCE_STATE']);
  assert.deepEqual(problemsOf({ code: 1, output: 'one\nCannot create a device\n' }), ['it ended with 1: Cannot create a device']);
  assert.match(problemsOf({ ...good, profile: { graphics: [] } }).join(), /no pass was timed/);
  assert.match(problemsOf({ ...good, state: {} }).join(), /nothing was drawn/);
  assert.deepEqual(problemsOf({ ...good, lines: 'shapes on; memory' }), ['the debug shapes are missing']);
});
