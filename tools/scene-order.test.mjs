// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const read = name => readFileSync(new URL(`../engine/device/${name}`, import.meta.url), 'utf8')
  .replace(/\/\*[^]*?\*\/|\/\/[^\n]*/g, '');

// Every adapter draws skin in a pass after the solid surfaces. The masks of
// the upscaler read that picture, and clouds lie over all of it.
const steps = {
  'd3d12/transport.cpp': ['passes::scene::skin(', 'maskPlan->begin(', 'openSky.over('],
  'webgpu/transport.cpp': ['draw(sceneView.pass(), late.skin,', 'maskPlan->begin(', 'openSky->over('],
  'vulkan/transport-passes.cpp': ['draw(p.late.skin,', 'maskPlan.begin(', 'opened->over('],
};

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

test('skin, upscaler masks and clouds keep one order on every adapter', () => {
  for (const [file, calls] of Object.entries(steps))
    ordered(read(file), calls);
  const [skin, masks, clouds] = steps['vulkan/transport-passes.cpp'];
  assert.throws(() => ordered(`${clouds} ${skin} ${masks}`, [skin, masks, clouds]), /comes too early/);
  assert.throws(() => ordered(`${clouds} ${skin} ${masks} ${clouds}`, [skin, masks, clouds]), /recorded twice/);
});

// The smoke asks how much memory is left and can go on with fewer cells. Clouds cannot, so they come first.
test('smoke asks for its cells after the clouds have their images', () => {
  const calls = { 'd3d12/transport.cpp': ['openSky.encode(', 'volumes.reserve('], 'webgpu/transport.cpp': ['openSky->encode(', 'volumes.reserve('] };
  for (const [file, order] of Object.entries(calls)) {
    ordered(read(file), order);
    assert.throws(() => ordered(order.toReversed().join(' '), order), /comes too early/);
  }
});

test('the Vulkan camera depth holds skin beside the solid surfaces', () => {
  const source = read('vulkan/transport-passes.cpp');
  function check(text) {
    const start = text.indexOf('const auto firstDepth =');
    const body = text.slice(start, text.indexOf('sceneView.close();', start));
    assert.match(body, /for \([^)]*\{opaque, std::span<const unsigned>\(p\.late\.skin\)\}\)\s*materialPass\.depth\(meshBinding\(\), surfaces,/);
  }
  check(source);
  assert.throws(() => check(source.replace('{opaque, std::span<const unsigned>(p.late.skin)}', '{opaque}')));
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
