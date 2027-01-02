import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '../../..');
const read = file => readFileSync(resolve(root, 'raysynapse/device', file), 'utf8');
const clean = source => source.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  const open = source.indexOf('{', start);
  let depth = 1;
  for (let i = open + 1; i < source.length; ++i) {
    if (source[i] === '{') ++depth;
    if (source[i] === '}' && --depth === 0) return source.slice(open + 1, i);
  }
  assert.fail(`Unclosed ${signature}`);
}
function safeAcquisition(record) {
  const acquire = record.indexOf('const auto surfaceImage = acquire()');
  const use = record.indexOf('canvasView = surfaceImage.CreateView()', acquire);
  assert.ok(acquire >= 0 && use > acquire);
  assert.ok(record.lastIndexOf('cameraPending()') < acquire);
  assert.ok(record.lastIndexOf('status().spatialReady') < acquire);
  assert.doesNotMatch(record.slice(use), /return (?:false|sendUnseen)/);
}
test('browser holds acquire the canvas only after every refusal point', () => {
  const record = body(clean(read('webgpu/transport.cpp')), 'bool record(');
  safeAcquisition(record);
  assert.throws(() => safeAcquisition(record.replace('canvasView = surfaceImage.CreateView()',
    'canvasView = surfaceImage.CreateView(); if (cameraPending()) return false')), /cameraPending|return false/);
});
// What a frame renews for later ones, such as the light of the sky, is noted as done while it is recorded.
// A frame that waits for its programs has to hand that work over, or a sky that stands still stays dark.
function keepsWork(record) {
  const begun = record.indexOf('auto encoder = gpu.CreateCommandEncoder()'), shown = record.indexOf('canvasView = surfaceImage.CreateView()', begun);
  assert.ok(begun >= 0 && shown > begun);
  const recording = record.slice(begun, shown), given = body(recording, 'const auto sendUnseen = [&]');
  assert.match(given, /encoder\.Finish\(\)[\s\S]*queue\.Submit\(1, &begun\)[\s\S]*return false;/);
  // A step only ends the walk over the steps, with its pass closed. The view hands over behind it.
  assert.doesNotMatch(recording.replace(given, ''), /return false/);
  assert.match(recording, /if \(!fo::record<fo::webgpu>\(sceneView, body\)\)\s*return sendUnseen\(\)/);
  const after = body(recording, 'const auto after = [&](fo::Step step)');
  assert.match(after, /case fo::opaque: return !cameraPending\(\);/);
  assert.match(after, /case fo::front: return !fsr \|\| !cameraPending\(\);/);
  assert.match(clean(read('passes/frame-steps.hpp')), /return hooks\.after\(step\);\s*\}\);\s*view\.close\(\);\s*return whole;/);
}
test('a browser frame that waits hands over what it renewed for later frames', () => {
  const record = body(clean(read('webgpu/transport.cpp')), 'bool record(');
  keepsWork(record);
  for (const [i, refusal] of [...record.matchAll(/return sendUnseen\(\)/g)].entries())
    assert.throws(() => keepsWork(record.slice(0, refusal.index) + 'return false' + record.slice(refusal.index + refusal[0].length)), /return false/, 'refusal ' + i);
  assert.match(body(clean(read('d3d12/transport.cpp')), 'void giveUp(const Unsent& frame)'), /openSky\.lost\(/);
});
test('nonphotometric requests cannot prepare providers or temporal resolve', () => {
  const guard = body(clean(read('upscaling/policy.cpp')), 'Choice UpscalePolicy::plain(');
  assert.match(guard, /input\.photometric = false/);
  assert.match(guard, /choiceDetail/);
  assert.match(guard, /return choice/);
  assert.doesNotMatch(guard, /host|attempt|restore/);
  // One caller guards every implementation, so none can prepare anything first.
  const shared = clean(read('transport.cpp')) + clean(read('view.cpp'));
  assert.match(body(shared, 'upscaling::Choice Pipeline::planUpscale('),
    /return photometric \? prepareUpscale\(target, input, view\) : passes::temporal::UpscalePolicy::plain\(input, view\.state\);/);
  assert.equal(shared.match(/\bprepareUpscale\(/g).length, 1);
  assert.equal(shared.match(/\bplanUpscale\(/g).length, 4);
  assert.match(read('effect-plan.cpp'), /history = q\.temporalScale != TemporalScale::off \|\| \(q\.photometric && q\.upscale\.has_value\(\)\);/);
  for (const backend of ['webgpu', 'd3d12']) {
    const source = clean(read(`${backend}/transport.cpp`));
    assert.match(source, /\bplan\.history\b/);
  }
});
