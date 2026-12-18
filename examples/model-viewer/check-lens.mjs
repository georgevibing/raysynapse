// Check the public CLI from its JSON alone, including the sign of the principal-point shift.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';

const executable = process.argv[2];
const command = executable.endsWith('.js') ? [process.execPath, executable] : [executable];
const base = ['1672', '941', '64', '50', '2', '2', '0', '180', '0,0,0', '0,0,-1'];
function run(values, expected = 0) {
  const result = spawnSync(command[0], [...command.slice(1), ...values], {encoding: 'utf8'});
  assert.equal(result.status, expected, result.error?.message ?? result.stderr);
  if (expected) {
    assert.equal(result.stdout, '');
    assert.match(result.stderr, /lens-sequence:/);
  } else return JSON.parse(result.stdout);
}
function close(a, b) {
  assert(Math.abs(a - b) < 1e-10, a + ' differs from ' + b);
}
const lens = run([...base, '24', '2']);
assert.equal(lens.samples.length, 64);
assert.equal(lens.sampleCount, 64);
assert.deepEqual([lens.width, lens.height, lens.manualExposureGain], [1672, 941, 4]);
close(lens.apertureRadiusMeters, .0125);
close(lens.shutterOpenSeconds, -1 / 120);
close(lens.shutterCloseSeconds, 1 / 120);
const halfY = .024 * (2 - .05) / (2 * .05 * 2);
close(Math.tan(lens.effectiveFovYRad / 2), halfY);
let extent = 0;
for (const [i, s] of lens.samples.entries()) {
  close(s.timeSeconds, ((i + .5) / 64 - .5) / 60);
  close(s.weight, 1 / 64);
  assert.deepEqual(s.forward, [0, 0, -1]);
  assert.deepEqual(s.eyeMeters, [...s.apertureOffsetMeters, 0]);
  assert.deepEqual(s.subpixelJitterPx, [0, 0]);
  extent = Math.max(extent, Math.hypot(...s.apertureOffsetMeters));
  // A point on the axis at two metres projects to the center for every sample.
  close(s.ndcShift[0] - s.eyeMeters[0] / (2 * halfY * 1672 / 941), 0);
  close(s.ndcShift[1] - s.eyeMeters[1] / (2 * halfY), 0);
}
assert(extent > .011 && extent <= .0125);
const pin = run(['800', '800', '1', '28', '10', '0', '0', '0', '1,2,3', '.6,0,-.8']);
assert.deepEqual(pin.samples[0].eyeMeters, [1, 2, 3]);
assert.deepEqual(pin.samples[0].ndcShift, [0, 0]);
assert.equal(pin.samples[0].timeSeconds, 0);
const jitter = run(base.with(5, '0').with(6, '1'));
for (const sample of jitter.samples) {
  close(sample.ndcShift[0], -2 * sample.subpixelJitterPx[0] / 1672);
  close(sample.ndcShift[1], -2 * sample.subpixelJitterPx[1] / 941);
}
for (const [i, value] of [[0, '0'], [1, '8193'], [2, '4097'], [3, 'NaN'], [4, '.05'], [5, '-1'],
  [6, '2'], [7, '361'], [8, '0,1'], [9, '0,1,0'], [9, '0,0,-2'], [3, '50mm']]) {
  run(base.with(i, value), 2);
}
run(base.slice(1), 2);
