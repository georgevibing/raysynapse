// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const read = name => readFileSync(new URL(`../engine/device/${name}`, import.meta.url), 'utf8')
  .replace(/\/\*[^]*?\*\/|\/\/[^\n]*/g, '');

// The body of the frame is written once. An adapter gives its part of a step by name.
const adapters = { 'd3d12/transport.cpp': 'openSky.', 'webgpu/transport.cpp': 'openSky->', 'vulkan/transport-passes.cpp': 'opened->' };
const frame = read('passes/frame-steps.hpp');

function ordered(source, calls) {
  let last = -1;
  for (const call of calls) {
    const at = source.indexOf(call);
    assert.ok(at >= 0, `Missing ${call}`);
    assert.equal(source.indexOf(call, at + 1), -1, `${call} is recorded twice`);
    assert.ok(at > last, `${call} comes too early`);
    last = at;
  }
}

// Skin draws in a pass after the solid surfaces. The masks of the upscaler read that picture, and clouds lie over all of it.
test('skin, upscaler masks and clouds keep one order on every adapter', () => {
  const steps = ['opaque,', 'skin,', 'snapshot,', 'clouds,', 'front,', 'masks,'];
  const order = /constexpr std::array shared\{([^}]+)\}/.exec(read('passes/frame-order.hpp'))[1];
  ordered(order, steps);
  assert.throws(() => ordered(steps.toReversed().join(' '), steps), /comes too early/);
  assert.throws(() => ordered([...steps, 'skin,'].join(' '), steps), /recorded twice/);
  ordered(frame, ['scene::skin(view, ', 'hooks.snapshot()', 'hooks.clouds()', 'hooks.masks()']);
  for (const [file, sky] of Object.entries(adapters)) {
    const source = read(file);
    for (const call of [`${sky}over(`, 'maskPlan.begin(', 'maskPlan.finish('])
      ordered(source, [call]);
    assert.match(source, /\bfo::record<fo::\w+>\(sceneView, body\)/, file);
  }
});

// The smoke asks how much memory is left and can go on with fewer cells. Clouds cannot, so they come first.
test('smoke asks for its cells after the clouds have their images', () => {
  const calls = {
    'd3d12/transport.cpp': ['openSky.prepare(', 'volumes.reserve(', 'fo::record<fo::d3d12>('],
    'webgpu/transport.cpp': ['openSky->prepare(', 'volumes.reserve(', 'fo::record<fo::webgpu>('],
    'vulkan/transport-passes.cpp': ['opened->plan(', 'volumes.reserve(', 'fo::record<fo::vulkan>('], // Its plan() prepares.
  };
  for (const [file, order] of Object.entries(calls)) {
    ordered(read(file), order);
    assert.throws(() => ordered(order.toReversed().join(' '), order), /comes too early/);
  }
  assert.match(read('vulkan/open-sky.cpp'), /void OpenSkyPass::plan\([^]*?\n    prepare\(effects\);[^]*?\n\}/);
});

test('the camera depth holds skin beside the solid surfaces', () => {
  const calls = ['scene::firstDepth(view, content.solids, ', 'scene::cameraDepth(view, content.work, content.solids, ']
    .map(call => call + '{content.opaque, content.late.skin}');
  ordered(frame, calls);
  assert.throws(() => ordered(frame.replace(calls[0], calls[0].replace(', content.late.skin', '')), [calls[0]]), /Missing/);
});

// A cutaway cuts holes into draws that have no cutoff of their own. Without its frame, a view would trust depth
// that such a draw never wrote and light the ground behind it at the wrong place.
test('light points learn about open cutaways on every adapter', () => {
  const calls = {
    'd3d12/transport.cpp': /depthHolds\(states, packet\.opaque, \{packet\.instances, frame\},/,
    'webgpu/transport.cpp': /depthHolds\(packet\.opaque, \{packet\.instances, frame\},/,
    'vulkan/transport-passes.cpp': /const detail::Holes cutOut\(packet\.instances, frame\);[^]*?depthCoverage\.complete\([^;]*?, cutOut,/,
  };
  for (const [file, call] of Object.entries(calls)) {
    const source = read(file);
    assert.match(source, call, file);
    assert.doesNotMatch(source, /depthCoverage\.complete\([^;]*?detail::Holes\((?:packet\.)?instances\)/, file);
  }
});
