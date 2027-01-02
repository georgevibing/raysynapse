// The helpers of the starter that make shapes. Every triangle has to face the way its light says, or the inside of the shape shows.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { join } from 'node:path';
import test from 'node:test';

const code = stripTypeScriptTypes(readFileSync(join(import.meta.dirname, 'template/src/build.ts'), 'utf8')).replace(/^import .*$/gm, '');
const { Build, bumps } = await import(`data:text/javascript,${encodeURIComponent(code)}`);
const white = [1, 1, 1], faces = (make) => {
  let mesh = null;
  const build = new Build();
  make(build), build.model({ createMesh: (given) => (mesh = given) }, 'shape');
  const { positions, normals, indices } = mesh, three = (from, i) => [from[i * 3], from[i * 3 + 1], from[i * 3 + 2]], count = { out: 0, in: 0 };
  for (const list of [positions, normals]) assert.ok(list.every(Number.isFinite));
  for (let i = 0; i < normals.length; i += 3) assert.ok(Math.abs(Math.hypot(normals[i], normals[i + 1], normals[i + 2]) - 1) < 1e-6);
  for (let i = 0; i < indices.length; i += 3) {
    const [a, b, c] = [0, 1, 2].map((corner) => three(positions, indices[i + corner])), light = [0, 1, 2].map((axis) => [0, 1, 2].reduce((sum, corner) => sum + three(normals, indices[i + corner])[axis], 0));
    const [u, w] = [b, c].map((corner) => corner.map((value, axis) => value - a[axis])), front = [u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]];
    if (Math.hypot(...front) > 1e-10) ++count[front.reduce((sum, value, axis) => sum + value * light[axis], 0) > 0 ? 'out' : 'in'];
  }
  return count;
};

test('shapes of the starter show their outside', () => {
  const shapes = {
    box: (build) => build.box([1, 2, 3], white),
    pot: (build) => build.lathe([[0, 0], [0.4, 0], [0.5, 0.5], [0.3, 1], [0, 1]], white),
    trunk: (build) => build.tube([[0, 0, 0], [0, 1, 0], [0, 2, 0.2]], [0.2, 0.15, 0.1], white),
    'hanging rope': (build) => build.tube([[0, 2, 0], [0.1, 1, 0], [0, 0, 0]], 0.1, white),
    'rail along x': (build) => build.tube([[-1, 0, 0], [0, -0.1, 0], [1, 0, 0]], 0.1, white),
    'rail along z': (build) => build.tube([[0, 0, -1], [0, 0.1, 0], [0, 0, 1]], 0.1, white),
    arm: (build) => build.tube([[0, 0, 0], [0.4, -0.5, 0.3]], 0.05, white),
    stone: (build) => build.blob([1, 0.6, 0.8], white, { rough: 0.3 }),
    ground: (build) => build.sheet(8, 8, (u, v) => [u, bumps(u, 0, v) * 0.1, 1 - v], white),
    'sharp cone': (build) => build.sheet(16, 8, (u, v) => [(1 - v) ** 0.85 * Math.cos(u * 2 * Math.PI), v * 3, -((1 - v) ** 0.85) * Math.sin(u * 2 * Math.PI)], white),
  };
  for (const [name, make] of Object.entries(shapes)) {
    const { out, in: wrong } = faces(make);
    assert.ok(out > 0 && wrong === 0, `${name}: ${wrong} of ${out + wrong} triangles show the inside`);
  }
});

test('leaves have both sides', () => {
  const { out, in: back } = faces((build) => build.leaves(1, 50, 0.2, white));
  assert.deepEqual([out, back], [100, 100]);
});

test('the starter and the example can be walked by touch, with the controls that their pages draw', () => {
  for (const [controls, page] of [['template/src/controls.ts', 'template/index.html'], ['../../examples/typescript/controls.ts', '../../examples/typescript/index.html']]) {
    const [code, html] = [controls, page].map((file) => readFileSync(join(import.meta.dirname, file), 'utf8'));
    assert.match(code, /^ *walk: .*'Touch\.stick'/m, controls);
    for (const name of new Set(code.match(/Touch\.(?:stick|button\d+)/g))) assert.ok(html.includes(`data-input="${name}"`), `${page} has no element for ${name}`);
    const knob = html.match(/#stick div \{([^}]*)\}/)?.[1] ?? '';
    assert.match(knob, /transform: translate\(.*var\(--x, 0\).*var\(--y, 0\)/, `The knob of ${page} follows the finger`);
    assert.doesNotMatch(knob, /transition/, `The knob of ${page} follows without a delay`);
  }
});
