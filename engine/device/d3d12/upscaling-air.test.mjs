// SPDX-License-Identifier: MIT
// Direct3D 12, Vulkan and WebGPU: cloud mask transition, lifecycle and ordering contracts.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import test from 'node:test';

const device = resolve(import.meta.dirname, '..');
const read = file => readFileSync(resolve(device, file), 'utf8');
const clean = text => text.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
const nativeBridge = read('d3d12/upscale-part.cpp');
const steps = read('d3d12/upscale/steps.hpp');
const vendorBridge = read('d3d12/upscale/vendor-part.cpp');
const webBridge = read('webgpu/upscale-part.cpp');
const vulkanBridge = read('vulkan/upscale-part.hpp') + read('vulkan/upscale-part.cpp');
const shared = read('passes/upscale.hpp');
const viewPart = read('passes/upscale-view.hpp');
const nativeTransport = clean(read('d3d12/transport.cpp'));
const webTransport = clean(read('webgpu/transport.cpp'));
const vulkanTransport = clean(read('vulkan/transport-passes.cpp'));
const bridgePlan = clean(read('passes/upscale-bridge.hpp'));
// Every adapter gives its part of a step by name to the shared body, which calls it in the order of the frame.
const frame = clean(read('passes/frame-steps.hpp'));
const order = /constexpr std::array shared\{([^}]+)\}/.exec(read('passes/frame-order.hpp'))[1].split(',').map(step => step.trim());

function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  const open = source.indexOf('{', start);
  let depth = 1;
  for (let i = open + 1; i < source.length; ++i) {
    if (source[i] === '{') ++depth;
    if (source[i] === '}' && --depth === 0) return clean(source.slice(open + 1, i));
  }
  assert.fail(`Unclosed ${signature}`);
}
const noAlloc = /\b(?:tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared)\s*\(|\.create\s*\(/;

test('one cloud pass serves every upscaler and allocates nothing while recording', () => {
  for (const name of ['bool take(', 'bool drift(', 'void run('])
    assert.doesNotMatch(body(shared, name), noAlloc);
  for (const name of ['bool take(', 'bool clouds('])
    assert.doesNotMatch(body(viewPart, name), noAlloc);
  // A program marks with the larger value, so clouds never take away what something else has marked.
  assert.match(shared, /Step\{Program::clouds, "upscale-cloud-mask", [^}]*rhi::Blend::most\}/);
  // The constants of the comparison belong to a view that compares, and there they are made between frames.
  assert.match(body(shared, 'void create('), /if \(compares && !placed\) \{\s*constants = gpu\.block\(/);
  assert.match(body(shared, 'void release()'), /if \(std::exchange\(placed, false\)\)\s*gpu\.retire\(std::move\(constants\)\);/);
  for (const [name, source] of [['d3d12', nativeBridge], ['vendors', vendorBridge], ['webgpu', webBridge], ['vulkan', vulkanBridge], ['steps', steps], ['shared part', viewPart]])
    assert.doesNotMatch(source, /cloudConstants\(|upscale-cloud-(?:mask|picture)/, `${name} compares clouds by itself`);
  // NVIDIA takes one mask as a hint. It keeps no picture, and clouds do not stop it.
  const prepVendor = body(vendorBridge, 'void prepareVendor(');
  assert.match(prepVendor, /const bool wantSnapshot = amd && compositeSnapshot;/);
  assert.match(prepVendor, /passes::upscale::wanted\(pictures\.render, pictures\.output, wantSnapshot\)/);
  assert.match(prepVendor, /around->use\(inputs, &pictures, nvidia\);/);
  assert.match(body(viewPart, 'bool take('), /return view\.take\(hinted \? CloudInputs\{\} : of, compares\(\)\);/);
});

test('all bridges treat inactive clouds as ready and commit previous state only on submit', () => {
  assert.match(body(shared, 'bool take('), /if \(!of\.active\)\s*return true;/, 'inactive clouds must not stall a clear sky or low clouds alone');
  assert.match(body(shared, 'void submitted()'), /if \(std::exchange\(recorded, false\)\)\s*last = pending, valid = true;/);
  assert.match(body(shared, 'void discarded()'), /^\s*recorded = false;\s*$/);
  assert.match(body(shared, 'void cut()'), /valid = recorded = false;/);
  const forwards = (label, source) => {
    for (const [name, call] of [['submitted', 'submitted'], ['discarded', 'discarded'], ['reset', 'cut']])
      assert.match(body(source, `void ${name}(`), new RegExp(`around(?:\\.|->)${call}\\(\\);`), `${label} ${name}`);
  };
  // The shared part of a view does it for each bridge that hands these three calls on.
  const hands = (label, source) => {
    for (const [name, call] of [['submitted', 'submitted(ticket.value)'], ['discarded', 'discarded(ticket.value)'], ['reset', 'reset()']])
      assert.match(body(source, `void ${name}(`), new RegExp(`^\\s*view(?:\\.|->)${call.replace(/[().]/g, '\\$&')};\\s*$`), `${label} ${name}`);
  };
  const upscaler = text => text.slice(text.indexOf('class Upscaler {')), steps = text => text.slice(text.indexOf('class Around {'), text.indexOf('class Upscaler {'));
  forwards('shared', upscaler(viewPart));
  for (const call of ['submitted', 'discarded', 'cut'])
    assert.match(body(steps(viewPart), `void ${call}()`), new RegExp(`^\\s*view\\.${call}\\(\\);\\s*$`), `steps ${call}`);
  forwards('d3d12-vendor', vendorBridge);
  for (const one of [['d3d12-fsr', nativeBridge], ['webgpu', webBridge]])
    hands(...one);
  for (const call of ['submitted', 'discarded', 'cut'])
    assert.throws(() => forwards('shared', upscaler(viewPart).replaceAll(`around.${call}();`, '')), { message: /^shared / });
  for (const call of ['submitted(ticket.value)', 'discarded(ticket.value)', 'reset()']) {
    assert.throws(() => hands('webgpu', webBridge.replaceAll(`view->${call};`, '')), { message: /^webgpu / });
    assert.throws(() => hands('d3d12-fsr', nativeBridge.replaceAll(`view.${call};`, '')), { message: /^d3d12-fsr / });
  }
  // On Vulkan the shared part is what the transport calls.
  assert.match(vulkanBridge, /using UpscalePart = passes::upscale::Upscaler<EffectContext, UpscaleLoans>;/);
  assert.match(body(vendorBridge, 'bool evaluateVendor('), /if \(!accepted\)[\s\S]*?around->discarded\(\);/);
  assert.match(nativeTransport, /if \(vendor\) \{\s*upPart->submitted\(\{\}\);/);
});

test('Vulkan names the frame of the upscaler that the queue took or that was given up', () => {
  const named = (part, transport) => {
    for (const name of ['submitted', 'discarded'])
      assert.match(body(part.slice(part.indexOf('class Upscaler {')), `void ${name}(`), new RegExp(`if \\(!histories\\.${name}\\(ticket\\)\\)\\s*throw std::invalid_argument`), `stale ${name}`);
    assert.doesNotMatch(transport, /upscale->pending\(\)/, 'whatever waits is not the answer');
    const keep = transport.indexOf('~Sharpened()'), make = transport.indexOf('sharpened.ticket = upscale->encode('), sent = transport.indexOf('upscale->submitted(std::exchange(sharpened.ticket, 0));');
    assert.ok(keep > 0 && make > keep && sent > make, 'the ticket of the frame');
    assert.match(body(transport, '~Sharpened()'), /if \(ticket\)\s*try \{ part->discarded\(ticket\); \}/, 'given up');
  };
  named(viewPart, vulkanTransport);
  assert.throws(() => named(viewPart.replace('histories.submitted(ticket)', 'histories.submitted(histories.pending())'), vulkanTransport), /stale submitted/);
  assert.throws(() => named(viewPart, vulkanTransport.replace('part->discarded(ticket);', '')), /given up/);
  assert.throws(() => named(viewPart, vulkanTransport.replace('sharpened.ticket = upscale->encode(', '(void)upscale->encode(')), /the ticket of the frame/);
});

test('clouds borrow the snapshot only after the preceding reflections were compared', () => {
  const ordered = (text, mask, clouds, snap, save) => {
    const at = [mask, clouds, snap, save].map(call => text.indexOf(call));
    assert.ok(at[0] > 0 && at.every((value, i) => i === 0 || value > at[i - 1]), `order of ${at}`);
  };
  const d = ['reflections(list,', 'clouds(list,', 'snapshot(list,', 'remember(list,'].map(call => 'upPart->steps().' + call);
  const w = ['upPart->reflections(encoder,', 'upPart->clouds(encoder,', 'upPart->snapshot(encoder,', 'upPart->remember(encoder)'];
  const v = ['reflections(cmd,', 'clouds(cmd,', 'snapshot(cmd,', 'remember(cmd,'].map(call => 'upscale->around.' + call);
  ordered(nativeTransport, ...d); ordered(webTransport, ...w); ordered(vulkanTransport, ...v);
  assert.throws(() => ordered(webTransport.replace(w[0], '').replace(w[1], w[1] + w[0]), ...w));
  assert.throws(() => ordered(vulkanTransport.replace(v[1], '').replace(v[2], v[2] + v[1]), ...v));
  // Both transports give their facts to one shared plan, which keeps the receiver depth for a
  // reflection also when nothing else needs the snapshot.
  assert.match(nativeTransport, /passes::bridge::masks\(fsr, needColour, opened && pictured && openSky\.marched\(\), smoke\.any\(\), reflecting,/);
  assert.match(webTransport, /passes::bridge::masks\(fsr, needColour, opened && pictured && openSky->marched\(\), smoke\.any\(\), reflections\)/);
  assert.match(bridgePlan, /snapshot\(reconstruct && \(compare \|\| save\)\)/, 'reflections keep their receiver depth without a compositor');
  assert.match(bridgePlan, /if \(history\)\s*read\(\);\s*if \(sky\)\s*drift\(\);\s*if \(snapshot\)\s*copy\(\);/);
});

test('both transports run cloud masks after opaque+sky and before snapshot/over/composite', () => {
  const at = ['sky', 'opaque', 'skin', 'snapshot', 'clouds', 'front', 'masks'].map(step => order.indexOf(step));
  assert.ok(at.every((place, i) => place > (at[i - 1] ?? -1)), 'cloud pass order');
  for (const step of ['snapshot', 'clouds', 'masks'])
    assert.equal(frame.split(`case Step::${step}: return hooks.${step}();`).length, 2, step);
  for (const [name, text, part, sky] of [['d3d12', nativeTransport, 'upPart->steps().', 'openSky.'], ['webgpu', webTransport, 'upPart->', 'openSky->']]) {
    const steps = ['.snapshot = [&]', '.clouds = [&]', '.masks = [&]'].map(step => body(text, step));
    const calls = [[`${part}clouds(`, `${part}snapshot(`], [`${sky}over(`], [`${part}composite(`]];
    for (const [i, wanted] of calls.entries())
      for (const call of wanted)
        assert.ok(steps.every((step, j) => step.includes(call) === (i === j)), `${name}: ${call} belongs to another step`);
    assert.match(body(text, 'const auto after = [&](fo::Step step)'), /case fo::sky:[^]*?take\(openSky(?:\.|->)cloudInputs\(\)\)/, name);
    assert.match(steps[0], /maskPlan\.begin\(trace\.usable, opened && pictured,/);
  }
  // No pass of the scene is open while the masks draw. Whatever comes next opens one, and that binds what is missing.
  assert.match(frame, /const bool split = copies \|\| blurs \|\| cloudy \|\| effects\.smoke\.any\(\) \|\| content\.camera\.view\.upscale;/);
  assert.match(body(frame, 'case Step::opaque:'), /if \(split\)\s*view\.close\(\);\s*return;\s*$/, 'A pass of the scene stays open');

  assert.doesNotMatch(nativeTransport, /if \(fsr && packet\.view\.reset\) upPart->reset\(\);/, 'cut resets are passed to clouds() directly');
  assert.doesNotMatch(webTransport, /if \(fsr && packet\.view\.reset\) upPart->reset\(\);/, 'cut resets are passed to clouds() directly');
});

test('native fog, smoke and drops let go of the shadow pages before a new pool replaces them', () => {
  const check = text => {
    const resize = body(text, 'bool resizePages(UINT');
    const swap = resize.indexOf('shadowDepth = std::move(next);');
    assert.ok(swap > 0);
    for (const effect of ['fog', 'falling', 'volumes']) {
      const at = resize.indexOf(`${effect}.unbind()`);
      assert.ok(resize.indexOf('context.drain();') < at && at < swap, `${effect} keeps the old pool`);
    }
  };
  check(nativeTransport);
  for (const effect of ['fog', 'falling', 'volumes'])
    assert.throws(() => check(nativeTransport.replaceAll(`${effect}.unbind()`, '')), { message: `${effect} keeps the old pool` });
});
