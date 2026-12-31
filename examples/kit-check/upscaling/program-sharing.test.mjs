// Ownership contracts; actual program counts and pictures require a device run.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '../../..');
const read = (backend, file) => readFileSync(resolve(root, 'engine/device', backend, file), 'utf8');
const clean = (source) => source.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
function body(source, signature, delimiters = '{}') {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  const open = source.indexOf(delimiters[0], start);
  let depth = 1;
  for (let i = open + 1; i < source.length; ++i) {
    if (source[i] === delimiters[0]) ++depth;
    if (source[i] === delimiters[1] && --depth === 0) return source.slice(open + 1, i);
  }
  assert.fail(`Unclosed ${signature}`);
}
const compile = /\b(?:CreateComputePipeline|CreateRenderPipeline|CreatePipelineLayout|CreateBindGroupLayout|build|signature)\s*\(/;
function graphOwnership(source) {
  const programs = body(source, 'struct Fsr31::Programs');
  const view = body(source, 'struct Fsr31::Impl');
  assert.match(programs, compile, 'immutable programs own compilation');
  assert.doesNotMatch(view, compile, 'a view must not compile programs or layouts');
  assert.doesNotMatch(programs, /\b(?:Inputs|Allocation|Set|Bindings|ResourceAllocator)\b/, 'shared programs must not own view data');
  assert.match(view, /SharedPrograms shared;/);
  assert.match(view, /std::unique_ptr<Set> set;/);
  assert.match(body(view, 'struct Set'), /reconstruction::Schedule schedule;/, 'each view keeps its own history');
  assert.doesNotMatch(programs, /\b(?:Schedule|Recording)\b/, 'shared programs must not own a history');
  assert.match(view, /shared->programs\[/);
}
{
  const backend = 'webgpu';
  test(`${backend}: FSR shares immutable programs and keeps history private`, () => {
    const source = clean(read(backend, 'upscaling.cpp'));
    graphOwnership(source);
    assert.match(read(backend, 'upscaling.hpp'), /using SharedPrograms = std::shared_ptr<const Programs>/);
    assert.match(source, /Fsr31::SharedPrograms Fsr31::sharedPrograms\(\) const \{ return impl->shared; \}/);
    assert.throws(() => graphOwnership(source.replace('struct Fsr31::Impl {', 'struct Fsr31::Impl { void wrong() { build(); }')), /must not compile/);
    assert.throws(() => graphOwnership(source.replace('struct Fsr31::Programs {', 'struct Fsr31::Programs { Inputs wrong;')), /must not own view data/);
  });
  test(`${backend}: Pipeline retains programs outside its replaceable views`, () => {
    const source = clean(read(backend, 'transport.cpp'));
    assert.match(source, /UpscalePart::SharedPrograms upscalePrograms;/);
    assert.doesNotMatch(body(source, 'struct UpscaleView'), /SharedPrograms/);
    assert.match(body(source, 'view.part->create(', '()'), /upscalePrograms\s*$/);
    assert.match(source, /upscalePrograms = view\.part->sharedPrograms\(\);/);
  });
  test(`${backend}: bridge reuse never recompiles for another view`, () => {
    const source = clean(read(backend, 'upscale-part.cpp'));
    const programs = body(source, 'struct BridgePrograms final');
    const view = body(source, 'class UpscaleBridge final');
    assert.match(programs, /Fsr31::SharedPrograms fsr;/);
    assert.doesNotMatch(view, compile);
    assert.doesNotMatch(view, /programs\.(?:begin|kind|add)\s*\(/);
    assert.match(view, /std::unique_ptr<Images> images/);
    assert.match(view, /std::unique_ptr<(?:sr::)?Fsr31> fsr;/);
    assert.match(view, /programSet \? std::static_pointer_cast<BridgePrograms>/);
    assert.match(view, /SharedPrograms sharedPrograms\(\) const override \{ return shared; \}/);
    assert.doesNotMatch(body(view, 'void release()'), /shared\s*=|shared\.reset/);
    assert.match(programs, /if \(fsr\) return std::make_unique<sr::Fsr31>\(allocator, fsr\)/);
    assert.match(programs, /if \(fsrAttempted\) return/);
    assert.match(programs, /up::Programs<EffectContext> around;/);
    assert.match(view, /std::optional<up::View<EffectContext>> around;/, 'each view has tables and clouds of its own');
    assert.doesNotMatch(programs, /Allocation|allocate\(|up::View/);
  });
}

test('d3d12: views get their own images and one shared set of programs', () => {
  const source = clean(read('d3d12', 'upscale-part.cpp')), steps = clean(read('d3d12', 'upscale/steps.hpp'));
  const programs = body(source, 'class Shared final'), view = body(source, 'class Bridge final');
  assert.match(programs, /const UpscalePrograms around;/);
  assert.match(body(steps, 'struct UpscalePrograms'), /all\.add\(gpu, some\);/);
  assert.doesNotMatch(body(steps, 'class UpscaleSteps'), /programs?\.(?:all\.)?add\(|gpu\.(?:kernel|screen)\(/);
  assert.match(view, /around\(shared->effects, shared->around, shared->photometric\)/);
  assert.doesNotMatch(view, /\b(?:build|signature)\s*\(/);
  assert.doesNotMatch(programs, /Descriptors|tryCreate|tryBuffer/);
  assert.match(view, /std::shared_ptr<const Shared> shared;/);
  assert.match(view, /std::make_unique<Fsr31>\(shared->fsr\)/);
  assert.match(clean(read('d3d12', 'transport.cpp')), /if \(!p\.upscaleShared\)\s*p\.upscaleShared = d3d12::makeUpscale\(/);
});

test('spatial encoding never silently abandons an output', () => {
  const source = clean(read('webgpu', 'upscale-part.cpp'));
  const spatial = body(source, 'bool spatial(');
  assert.match(spatial, /throw std::logic_error\("Upscale spatial finish is not ready"\)/);
  assert.doesNotMatch(spatial, /return false/);
  assert.match(spatial, /return true/);
});
