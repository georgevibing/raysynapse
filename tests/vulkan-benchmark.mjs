// SPDX-License-Identifier: MIT
// Checks the benchmark output of the native Vulkan studio and meter on a fixed schedule: adapter, technique, GPU
// counters and images.
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {mkdirSync, readFileSync, writeFileSync} from 'node:fs';
import {join, resolve} from 'node:path';
import {PNG} from 'pngjs';

const [build, output, option, extra] = process.argv.slice(2);
if (!build || !output || extra || (option && option !== '--rays')) {
  console.error('Use node tests/vulkan-benchmark.mjs <build> <fresh-folder> [--rays]');
  process.exit(1);
}
mkdirSync(output);
const program = (dir, name) => resolve(build, 'sample', dir, 'raysynapse-' + name + (process.platform === 'win32' ? '.exe' : ''));
const studio = program('player', 'studio'), meter = program('meter', 'meter');
const schedule = '1 2\n0 0\n0 1\n0 2\n';
let adapter;

function run(tool, id, args, input, rejected) {
  const dst = resolve(output, id);
  const result = spawnSync(tool, [dst, ...args], {input, encoding: 'utf8', windowsHide: true, timeout: 120000});
  if (result.error) throw result.error;
  const log = result.stdout + result.stderr;
  writeFileSync(dst + '.log', log);
  if (rejected) {
    assert(result.status > 0, 'Expected a controlled rejection in ' + id);
    assert.match(log, rejected);
    return;
  }
  assert.equal(result.status, 0, log);
  const api = tool === studio ? args[1] : args[0];
  const rows = result.stdout.trim().split(/\r?\n/);
  const device = rows.find(row => row.startsWith('Adapter '))?.slice(8);
  assert(device && !/software|llvmpipe|lavapipe|swiftshader|basic render|\bwarp\b/i.test(device), log);
  adapter ??= device;
  assert.equal(adapter, device, 'Adapter changed during the benchmark');
  for (const header of ['Backend Vulkan', 'Technique ' + api, 'Tracing ' + Number(api === 'vulkan-ray')])
    assert(rows.includes(header), id + ' missing ' + header);
  return {dst, rows};
}

function counters(values, timed) {
  assert.equal(values.length, 5);
  assert(values.every(n => Number.isFinite(n) && n >= 0));
  const [light, scene, resolve, total, bytes] = values;
  if (!timed) return assert(values.every(n => n === 0));
  assert(total > 0 && bytes > 0 && Number.isSafeInteger(bytes), 'Missing GPU counters');
  // CSV output rounds every counter independently to six significant digits.
  assert(light + scene + resolve <= total * 1.00002, 'Overlapping GPU intervals');
}
const pixels = path => PNG.sync.read(readFileSync(path));
run(studio, 'dxr', ['--benchmark', 'dxr', 'timing'], schedule, /Use vulkan-raster or vulkan-ray/);
run(studio, 'software', ['--benchmark', 'vulkan-raster', 'timing', '--software'], schedule, /omit --software/);
for (const api of ['vulkan-raster', ...(option ? ['vulkan-ray'] : []), 'vulkan-legacy']) {
  if (api !== 'vulkan-legacy') {
    for (const mode of ['capture', 'control', 'timing']) {
      const {dst, rows} = run(studio, 'studio-' + api + '-' + mode, ['--benchmark', api, mode], schedule);
      const frames = rows.filter(row => row.startsWith('Frame '));
      assert.equal(frames.length, mode === 'capture' ? 0 : 2);
      for (let i = 0; i < 2; ++i) {
        if (mode === 'capture') {
          const image = pixels(join(dst, i + '.png'));
          assert.deepEqual([image.width, image.height], [360, 240]);
        } else {
          const frame = frames[i].split(' ').slice(1).map(Number);
          assert.deepEqual(frame.slice(0, 3), [i, 0, i + 1]);
          counters(frame.slice(5), mode === 'timing');
        }
      }
    }
  }
  let picture;
  for (const mode of ['capture', 'timing']) {
    const timing = mode === 'timing';
    const args = [api, mode, '321', '241', '-', '-', '1', '0', '0', '0'];
    if (timing) args.push('-', '-', '--capture-last');
    const {dst} = run(meter, 'meter-' + api + '-' + mode, args, '23 0 0 0 0 2\n');
    const csv = readFileSync(join(dst, 'frames.csv'), 'utf8').trim().split(/\r?\n/);
    assert.equal(csv.length, 2);
    assert.equal(csv[0].split(',').slice(5, 10).join(','), 'lightMs,sceneMs,resolveMs,gpuMs,videoBytes');
    counters(csv[1].split(',').slice(5, 10).map(Number), timing);
    const image = pixels(join(dst, timing ? 'last.png' : '0.png'));
    assert.deepEqual([image.width, image.height], [321, 241]);
    if (timing) assert(image.data.equals(picture), 'Timing changed meter pixels for ' + api);
    else picture = image.data;
  }
  console.log(api + ' passed on ' + adapter);
}
