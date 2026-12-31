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
const compile = /\b(?:CreateComputePipeline|CreateRenderPipeline|CreatePipelineLayout|CreateBindGroupLayout|build|signature|kernel|screen)\s*\(/;
function graphOwnership(source) {
  const programs = body(source, 'class Programs');
  const view = body(source, 'class View');
  assert.match(programs, compile, 'immutable programs own compilation');
  assert.doesNotMatch(view, compile, 'a view must not compile programs or layouts');
  assert.doesNotMatch(programs, /\b(?:Image|Buffer|Set|Held|LiveTables|Block)\b/, 'shared programs must not own view data');
  assert.match(view, /std::optional<Held> now, next;/);
  assert.match(body(view, 'struct Held'), /Schedule plan;/, 'each view keeps its own history');
  assert.doesNotMatch(programs, /\b(?:Schedule|Recording)\b/, 'shared programs must not own a history');
  assert.match(view, /const Programs<Gpu>& programs/);
  assert.match(view, /const auto& kernel = programs\[/);
}
test('FSR shares immutable programs and keeps history private', () => {
  const source = clean(read('passes', 'fsr31.hpp'));
  graphOwnership(source);
  assert.throws(() => graphOwnership(source.replace('class View {', 'class View { void wrong() { gpu.kernel(); }')), /must not compile/);
  assert.throws(() => graphOwnership(source.replace('class Programs {', 'class Programs { typename Gpu::Set wrong;')), /must not own view data/);
});
{
  const backend = 'webgpu';
  test(`${backend}: Pipeline retains programs outside its replaceable views`, () => {
    const source = clean(read(backend, 'transport.cpp'));
    assert.match(source, /UpscalePart::SharedPrograms upscalePrograms;/);
    assert.doesNotMatch(body(source, 'struct UpscaleView'), /SharedPrograms/);
    // The part of a view and the one for its next size come from one place, which gives both the same programs.
    assert.equal(source.match(/webgpu::makeUpscale\(\)/g).length, 1);
    assert.match(body(source, ' part->create(', '()'), /upscalePrograms\s*$/);
    assert.match(source, /upscalePrograms = view\.part->sharedPrograms\(\);/);
  });
  test(`${backend}: bridge reuse never recompiles for another view`, () => {
    const source = clean(read(backend, 'upscale-part.cpp'));
    const programs = body(source, 'struct BridgePrograms final');
    const view = body(source, 'class UpscaleBridge final');
    assert.match(programs, /up::Shared<EffectContext> made;/);
    assert.doesNotMatch(view, compile);
    assert.doesNotMatch(view, /(?:programs\.(?:begin|kind)|around\.add|fsr\.create)\s*\(/);
    assert.match(view, /std::optional<up::Upscaler<EffectContext, Browser>> view;/, 'each view has images, histories, tables and clouds of its own');
    assert.match(view, /view\.emplace\(effects, shared->made, /);
    assert.match(view, /programSet \? std::static_pointer_cast<BridgePrograms>/);
    assert.match(view, /SharedPrograms sharedPrograms\(\) const override \{ return shared; \}/);
    assert.doesNotMatch(body(view, 'void release()'), /shared\s*=|shared\.reset/);
    assert.match(body(programs, 'void initialize()'), /if \(started \|\| made\.lost\) return;[^]*started = true;[^]*prepareFsr\(\);/, 'once for all views');
    assert.equal(source.match(/prepareFsr\(\);/g).length, 1);
    assert.doesNotMatch(programs, /gpu\.request\(|up::(?:View|Upscaler|Around|Pictures)/);
  });
}

test('the shared part of a view takes programs that it does not make', () => {
  const source = clean(read('passes', 'upscale-view.hpp'));
  const check = text => {
    const programs = body(text, 'struct Shared'), view = body(text, 'class Upscaler');
    assert.match(programs, /Programs<Gpu> around;\s*reconstruction::Programs<Gpu> fsr;/);
    assert.doesNotMatch(programs, /Pictures|View<|Set\b/);
    assert.match(view, /const Shared<Gpu>& shared;/);
    assert.match(view, /reconstruction::View<Gpu> histories;/);
    assert.doesNotMatch(view, compile);
  };
  check(source);
  assert.throws(() => check(source.replace('const Shared<Gpu>& shared;', 'Shared<Gpu> shared;')));
});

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
  assert.match(view, /fsr31::View<EffectContext> fsr;/);
  assert.match(view, /fsr\.prepare\(shared->effects, shared->fsr,/);
  assert.match(clean(read('d3d12', 'transport.cpp')), /if \(!p\.upscaleShared\)\s*p\.upscaleShared = d3d12::makeUpscale\(/);
});

test('spatial encoding never silently abandons an output', () => {
  assert.match(body(clean(read('webgpu', 'upscale-part.cpp')), 'void spatial('), /^\s*view->around\.spatial\([^;]*\);\s*$/);
  assert.match(body(clean(read('passes', 'upscale-view.hpp')), 'void spatial('), /throw std::logic_error\("The spatial filter has no scene"\)/);
});
