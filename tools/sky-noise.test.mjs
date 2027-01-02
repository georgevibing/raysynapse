import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

// The smaller levels of the cloud noise go into a buffer first. The smallest are narrower than a group of threads. When two threads
// write the same place there, the one that comes last wins, and clouds look a little different from start to start.
const read = (name) => readFileSync(new URL(`../raysynapse/device/${name}`, import.meta.url), 'utf8');

test('no two threads write the same texels of a noise level', () => {
  const shader = read('shaders/open-sky-cloud-bodies.slang'), plan = read('open-sky-clouds.hpp');
  const [, threads, body] = shader.match(/\[numthreads\((.*?)\)\]\s+void csCloudNoiseLevel\(.*?\{([\s\S]*?)\n\}/) ?? [];
  const place = shader.match(/cloudNoiseOut\[(.*)\]=/)?.[1], shares = [...plan.matchAll(/std::max\(1, \(n >> level\) \/ (\d+)\)/g)].map(([, by]) => Number(by));
  assert.ok(body && place && shares.length === 3, 'It finds the pass, where it writes and how many groups run');
  const size = threads.split(',').map(Number), js = (code) => code.replaceAll('uint(tiles.size.w)', 'n').replace(/(\d)u\b/g, '$1');
  const at = new Function('id', 'n', `return ${js(place)}`), stops = js(body.match(/if\((.*)\) return;/)?.[1] ?? 'false').replace(/any\(id\.(\w+)>=n\)/, "[...'$1'].some((axis)=>id[axis]>=n)");
  const stays = new Function('id', 'n', `return !(${stops})`);
  for (let n = 64; n >= 1; n /= 2) {
    const writers = new Map(), [x, y, z] = shares.map((by, i) => Math.max(1, Math.floor(n / by)) * size[i]);
    for (let i = 0; i < x * y * z; ++i) {
      const id = { x: i % x, y: Math.floor(i / x) % y, z: Math.floor(i / x / y) };
      if (stays(id, n)) writers.set(at(id, n), (writers.get(at(id, n)) ?? 0) + 1);
    }
    for (let k = 0; k < n; ++k) for (let j = 0; j < n; ++j) for (let i = 0; i < Math.max(1, n / 4); ++i)
      assert.equal(writers.get(at({ x: i, y: j, z: k }, n)), 1, `Level of ${n} texels, row ${j} of slice ${k}`);
  }
});
