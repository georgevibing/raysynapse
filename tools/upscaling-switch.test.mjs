// SPDX-License-Identifier: MIT
// Portable source contracts for asynchronous upscaling preparation and live switches.
// Browser GPU timing and shown-picture measurements remain separate in switch.mjs.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '..');
const read = (file) => readFileSync(resolve(root, file), 'utf8');
const clean = (source) => source.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');

function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, `missing ${signature}`);
  const open = source.indexOf('{', start);
  let depth = 1;
  for (let i = open + 1; i < source.length; ++i) {
    if (source[i] === '{') ++depth;
    if (source[i] === '}' && --depth === 0) return source.slice(open + 1, i);
  }
  assert.fail(`unclosed ${signature}`);
}

const blockingCreate = /\bCreate(?:Compute|Render)Pipeline\s*\(/;

function assertNoBlockingUpscaling(files) {
  for (const name of ['upscaling.cpp', 'upscale-part.cpp', 'upscale-load.cpp', 'upscale-async.hpp']) {
    assert.doesNotMatch(files[name], blockingCreate, `${name}: blocking pipeline create call remains`);
  }
  assert.match(files['upscaling.cpp'], /UpscaleAsync::addCompute\(/,
    'FSR compute programs must use async compilation on the shared queue');
  assert.match(files['upscale-part.cpp'], /around\.add\(effects, some, true\);/,
    'the programs around the upscaler must compile later');
  assert.equal(files['upscale-part.cpp'].match(/\.add\(/g).length, 1, 'one call adds every program around the upscaler');
  assert.equal(files['upscale.hpp'].match(/\.later = later, \.behind = later\}/g)?.length, 2,
    'both kinds of program must wait on the shared queue, behind the first picture');
  const startCamera = body(files['scene-pass.cpp'], 'const Prepared* ScenePass::startCamera(');
  const prepareCameras = body(files['scene-pass.cpp'], 'ScenePass::UpscaleCameraStatus ScenePass::prepareUpscaleCameras(');
  const cameraReady = body(files['scene-pass.cpp'], 'bool ScenePass::cameraReady(');
  for (const [label, text] of [['startCamera', startCamera], ['prepareUpscaleCameras', prepareCameras], ['cameraReady', cameraReady]]) {
    assert.doesNotMatch(text, blockingCreate, `${label}: upscaling cameras must not call blocking create`);
  }
  assert.match(startCamera, /pipeline\(biasedRecipe\.program\(recipe\.parts\),\s*recipe\.transparent,\s*recipe\.bothSides,\s*false\)/,
    'upscaling cameras must not be counted as blocking first-picture shaders');
  const single = body(files['scene-pass.cpp'], 'Prepared ScenePass::single(');
  assert.match(single, /if \(!optional\) result\.state->now = \[make\]/,
    'upscaling cameras must never fall back to synchronous compilation');
  // Tools that compare frames bit by bit are the one exception. See Config::repeatable.
  const versionReady = body(files['scene-pass.cpp'], 'bool ScenePass::versionReady(');
  assert.match(versionReady, /if \(!repeatable \|\| !upscaleCamera\)\s*return false;[\s\S]*\bcompileNow\(chosen\);/,
    'only Config::repeatable may compile an upscaling camera on the spot');
  assert.equal(files['scene-pass.cpp'].match(/\bcompileNow\(/g).length, 2, 'compileNow has one caller');
  const calls = files['transport.cpp'].match(/\bversionReady\([^)]*\)/g) ?? [];
  assert.ok(calls.length && calls.every(call => call === 'versionReady(p, repeatable)'), 'versionReady takes the option of the pipeline');
}

test('no blocking create call remains for browser upscaling (with negative controls)', () => {
  const files = {
    'upscaling.cpp': clean(read('engine/device/webgpu/upscaling.cpp')),
    'upscale-part.cpp': clean(read('engine/device/webgpu/upscale-part.cpp')),
    'upscale-load.cpp': clean(read('engine/device/webgpu/upscale-load.cpp')),
    'upscale-async.hpp': clean(read('engine/device/webgpu/upscale-async.hpp')),
    'scene-pass.cpp': clean(read('engine/device/webgpu/scene-pass.cpp')),
    'transport.cpp': clean(read('engine/device/webgpu/transport.cpp')),
    'upscale.hpp': clean(read('engine/device/passes/upscale.hpp')),
  };
  assertNoBlockingUpscaling(files);

  // Negative controls: any blocking create call or counted camera must fail.
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'upscaling.cpp': files['upscaling.cpp'] + '\nvoid bad() { gpu.CreateComputePipeline(&d); }',
  }), /blocking pipeline create/);
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'upscale-part.cpp': files['upscale-part.cpp'].replace('around.add(effects, some, true)', 'around.add(effects, some)'),
  }), /must compile later/);
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'upscale-part.cpp': files['upscale-part.cpp'] + '\nvoid bad() { around.add(effects, up::gas); }',
  }), /one call adds/);
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'upscale.hpp': files['upscale.hpp'].replace('.later = later, .behind = later}', '.later = later}'),
  }), /behind the first picture/);
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'upscale-part.cpp': files['upscale-part.cpp'] + '\nvoid bad() { device.CreateRenderPipeline(&d); }',
  }), /blocking pipeline create/);
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'scene-pass.cpp': files['scene-pass.cpp'].replace(
      /(biasedRecipe\.program\(recipe\.parts\),\s*recipe\.transparent,\s*recipe\.bothSides,\s*)false\)/,
      '$1true)'),
  }), /must not be counted/);
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'scene-pass.cpp': files['scene-pass.cpp'].replace('if (!repeatable || !upscaleCamera)', 'if (!upscaleCamera)'),
  }), /only Config::repeatable/);
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'scene-pass.cpp': files['scene-pass.cpp'] + '\nvoid bad() { compileNow(program); }',
  }), /one caller/);
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'transport.cpp': files['transport.cpp'].replace('versionReady(p, repeatable)', 'versionReady(p, true)'),
  }), /option of the pipeline/);
});

test('shared async queue limits concurrency to two and yields to first-picture shaders', () => {
  const queue = clean(read('engine/device/webgpu/program-queue.hpp'));
  const own = clean(read('engine/device/webgpu/own.hpp'));
  const pass = clean(read('engine/device/webgpu/scene-pass.cpp'));
  assert.match(queue, /!paused && running < 2/);
  assert.match(queue, /void pause\(\)/);
  assert.match(queue, /void resume\(\)/);
  assert.match(queue, /void cancel\(\)/);
  assert.match(own, /list->programs\.cancel\(\)/);
  assert.match(pass, /if \(counted && --\*pending == 0 && compiler\)\s*compiler->resume\(\)/);
  assert.match(pass, /if \(compiler\) compiler->pause\(\)/);
  assert.match(pass, /else if \(!counted && compiler\)\s*compiler->add\(/);
});

test('browser starts FSR, bridge and scene camera preparation while off without allocating FSR images', () => {
  const part = clean(read('engine/device/webgpu/upscale-part.cpp'));
  const transport = clean(read('engine/device/webgpu/transport.cpp'));
  const pass = clean(read('engine/device/webgpu/scene-pass.cpp'));

  const init = body(part, 'void initialize()');
  assert.match(init, /prepareFsr\(\)/, 'BridgePrograms::initialize starts FSR programs too');
  const makeImages = body(part, 'void makeImages()');
  assert.match(makeImages, /if \(!requested\b/, 'prepared-off never allocates FSR images');
  assert.match(makeImages, /if \(!shared->fsrReady\) return;/, 'images wait until FSR programs are ready');
  assert.match(makeImages, /fsr->prepare\(next->render, next->output\)/);
  assert.match(makeImages, /fsr->bindInputs\(/);

  const prepareUpscale = body(transport, 'upscaling::Choice Pipeline::prepareUpscale(');
  assert.match(prepareUpscale, /if \(!view\.part\) return;\s*if \(auto answer = advance\(available, !off \|\| p\.drawn\)/);
  assert.match(prepareUpscale, /if \(progress\) view\.part->progress\(budget\)/);
  assert.match(transport, /submission\.submitted\(\);\s*drawn = true;/, 'prepared Off starts after the first picture, a requested mode at once');
  assert.match(prepareUpscale, /status\.groupReady && !view\.policy\.refuses\(2\)\) \{\s*auto camera = p\.prepareUpscaleCamera\(\)/);
  const policy = body(clean(read('engine/device/upscaling/policy.cpp')), 'Choice UpscalePolicy::prepare(');
  assert.match(policy, /if \(!tried\)\s*host\.background\(off, input\.availableBytes\);/, 'every view goes on preparing');
  assert.match(policy, /upscaling::choosePending\(/);

  const prepareCameras = body(pass, 'ScenePass::UpscaleCameraStatus ScenePass::prepareUpscaleCameras(');
  assert.match(prepareCameras, /state && state->upscalePrewarm[\s\S]*startCamera\(state, false\)/);
});

test('spatial output after live FSR uses the scene, even after both stock histories were released', () => {
  const transport = clean(read('engine/device/webgpu/transport.cpp'));
  const validate = source => {
    const feedback = source.match(/const auto \[feedback, feedbackTexture\]\s*=\s*mx::feedback\(([^]*?)\}\);/)?.[1];
    assert.match(feedback, /mx::resolve\(fsr, spatial\),/);
    const pairs = [...feedback.matchAll(/return std::pair\{([^}]+)\}/g)].map(match => match[1]);
    assert.deepEqual(pairs, [
      'images.history[images.write].view, images.history[images.write].texture',
      'images.hdr.view, images.hdr.texture',
      'upPart->resultView(), upPart->resultTexture()'
    ]);
    assert.match(source, /po::Composition composition\([^;]*delivery\.bind\(imageId\(feedbackTexture\)\)/);
    assert.match(source, /focus\.record\([^;]*\{\{\.view = feedback\}\}/);
  };
  validate(transport);
  for (const token of ['images.hdr.view', 'images.hdr.texture', 'imageId(feedbackTexture)', '{{.view = feedback}}']) {
    const broken = transport.replaceAll(token, 'images.history[images.write].texture');
    assert.throws(() => validate(broken), assert.AssertionError);
  }
});

test('reopened WebGPU glass and blend passes restore the same reduced viewport as opaque draws', () => {
  const check = source => {
    assert.match(body(source, 'const auto viewport ='), /TemporalScale::off \|\| fsr \|\| spatial\)\s*cmds\.SetViewport/);
    const late = source.slice(source.indexOf('"Transmissive and transparent"'));
    assert.match(late, /cmds = beginPass\(encoder, desc\);\s*viewport\(cmds\);\s*cmds\.SetBindGroup/);
  };
  const transport = clean(read('engine/device/webgpu/transport.cpp'));
  check(transport);
  assert.throws(() => check(transport.replace('|| fsr || spatial)', '|| fsr)')), assert.AssertionError);
  assert.throws(() => check(transport.replaceAll('viewport(cmds);', '')), assert.AssertionError);
});

test('refused browser upscaling programs name the program in their diagnostic', () => {
  const fsr = clean(read('engine/device/webgpu/upscaling.cpp'));
  const part = clean(read('engine/device/webgpu/upscale-part.cpp'));
  const async = clean(read('engine/device/webgpu/upscale-async.hpp'));
  const pass = clean(read('engine/device/webgpu/scene-pass.cpp'));
  assert.match(async, /g\.fault\.assign\(e->name\)/);
  assert.match(fsr, /"FSR program refused: " \+ async->fault/);
  assert.match(part, /"Upscale bridge program refused: " \+ around\.fault\(effects\)/);
  assert.match(clean(read('engine/device/passes/upscale.hpp')), /== rhi::Compiled::refused\)\s*return gpu\.fault\(kernel\);/);
  assert.match(pass, /if \(\(refused \|\| optional\) && !state->pipeline\)/);
  assert.match(pass, /"The graphics driver refused " \+ shader\.name/);
  assert.match(pass, /"The graphics driver refused " \+ name \+ ": "/);
});

test('Direct3D 12 creates FSR and bridge programs at Pipeline construction, never at a switch', () => {
  const transport = clean(read('engine/device/d3d12/transport.cpp'));
  const sharedTransport = clean(read('engine/device/transport.cpp'));
  const part = clean(read('engine/device/d3d12/upscale-part.cpp'));
  const graph = clean(read('engine/device/d3d12/upscaling.cpp'));
  assert.match(transport, /initializeUpscale\(quality/);
  assert.match(body(sharedTransport, 'void Pipeline::initializeUpscale('), /planUpscale\(UINT32_MAX/);
  assert.match(body(transport, 'upscaling::Choice Pipeline::prepareUpscale('), /p\.upscaleShared = d3d12::makeUpscale\(/);
  const shared = body(part, 'Shared(Context& gpu');
  assert.match(shared, /fsr = Fsr31::preparePrograms\(gpu, directory\)/);
  assert.match(part, /const UpscalePrograms around;/);
  assert.match(part, /photometric\(exposed\), around\(owner, directory\)/);
  const around = body(clean(read('engine/device/d3d12/upscale/steps.hpp')), 'struct UpscalePrograms');
  assert.match(around, /add\(\{up::finishes\}\);[\s\S]*add\(\{up::masks, up::gas, up::clouds\}\);/);
  assert.doesNotMatch(body(part, 'void prepare('), /\b(?:build|preparePrograms|CreateComputePipelineState|CreateGraphicsPipelineState)\s*\(/);
  assert.match(body(graph, 'Programs(Context& c'), /p\.pipeline = build\(context/);
});

// Quality to Performance while FSR draws: the accepted size keeps its histories and inputs until the
// images around it are ready too, then both change in one frame.
function replacesTogether(fsr, part) {
  const preparation = body(fsr, 'Preparation preparation(bool accept');
  for (const taken of ['set = std::move(candidate)', 'bindings = std::move(candidateBindings);\n            } else']) {
    const at = preparation.indexOf(taken);
    assert.ok(at > 0, taken);
    assert.ok(preparation.lastIndexOf('if (!accept) return', at) > preparation.lastIndexOf('state.state == Preparation::State::ready', at),
      'a replacement must not be taken over before the caller accepts it');
  }
  assert.match(body(fsr, 'void bindInputs('), /preparation\(false\)/, 'binding inputs must not take a replacement over');
  assert.match(body(fsr, 'Ticket encode('), /set && bindings && \(candidate \|\| candidateBindings\)/, 'the accepted size must draw meanwhile');
  assert.match(body(part, 'void advance() {\n        if (fatal) return;'), /fsr->preparation\(bridgeState == State::ready\)/,
    'the images of the bridge decide when FSR changes');
}
test('a new size takes over with its images in one frame, and the old size draws until then', () => {
  const fsr = clean(read('engine/device/webgpu/upscaling.cpp')), part = clean(read('engine/device/webgpu/upscale-part.cpp'));
  replacesTogether(fsr, part);
  assert.throws(() => replacesTogether(fsr, part.replace('preparation(bridgeState == State::ready)', 'preparation()')), /images of the bridge/);
  assert.throws(() => replacesTogether(fsr.replaceAll('if (!accept) return', 'if (false) return'), part), /before the caller accepts/);
});

test('a reflection snapshot leaves the fourth channel alone', () => {
  const steps = clean(read('engine/device/passes/upscale.hpp')), pass = clean(read('engine/device/webgpu/scene-pass.cpp'));
  assert.match(steps, /Step\{Program::remember,[^;]*?Resource::before, rhi::Format::rgba16f, rhi::Blend::light\}/);
  assert.match(clean(read('engine/device/webgpu/effects.hpp')), /program\.light = desc\.blend == light\b/);
  assert.match(pass, /if \(program\.layer \|\| program\.light\)\s*colors\[i\]\.writeMask = ColorWriteMask::Red \| ColorWriteMask::Green \| ColorWriteMask::Blue;/);
});

test('Off leaves the ordinary history to the view until another technique gave it up', () => {
  const web = clean(read('engine/device/webgpu/transport.cpp'));
  const policy = clean(read('engine/device/upscaling/policy.cpp'));
  // A history that does not fit, at 6K for example, must not hold back a picture that draws without it. New
  // pictures of a changed sample count do not mean that the finer history is there.
  assert.match(policy, /const bool detail = off \?[^;]*\(!live\.pictures \|\| gone \|\| live\.unmade\) &&\s*live\.share\.value_or\(detail::temporalBytes\([^;]*windowBudget\)\) != 0/);
  const transport = clean(read('engine/device/d3d12/transport.cpp'));
  const release = body(transport, 'bool releaseStock(unsigned slot) {');
  const noted = release.indexOf('policy.gaveUp()'), gone = release.indexOf('stockDetail(slot) = {}');
  assert.ok(noted > 0 && noted < gone, 'the view notes the history before it goes');
  const attempt = body(web, 'Answer attempt(upscaling::Choice& choice, const upscaling::PlanInput& input) override');
  assert.ok(attempt.indexOf('view.policy.gaveUp()') > 0 && attempt.indexOf('view.policy.gaveUp()') < attempt.indexOf('p.releaseStock(images)'));
  assert.match(body(policy, 'UpscaleHost::Answer UpscalePolicy::restore('), /if \(live\.fields\)\s*gone = false;/);
  // Until it is back, the first draw of a view does not make it outside the budgets of upscaling.
  assert.match(body(web, 'bool windowDetail()'), /upscales\[0\]\.policy\.missesHistory\(\)\)\s*return false;/);
  // A refused history leaves complete pictures, and those draw.
  assert.match(policy, /else if \(off && !restored\) \{\s*choice\.draw = live\.pictures;/);
  assert.match(body(transport, 'upscaling::Choice Pipeline::prepareUpscale('), /\.pictures = p\.stockImage\(slot, 0\) && p\.stockImage\(slot, 1\)/);
});

test('the software check of Windows asks for four samples and draws every triangle', () => {
  const host = clean(read('examples/kit-check/upscaling/diagnostic.cpp'));
  assert.match(host, /\.sceneSamples=mode == -2 \? 1u : 4u/);
  assert.doesNotMatch(host, /sceneSamples\s*\(/);
  assert.match(host, /#ifndef __EMSCRIPTEN__\s*if\(nativeSoftware\) world->stage\.detail\(0\);\s*#endif/);
  const runner = read('examples/kit-check/upscaling/diagnostic-native.mjs');
  assert.doesNotMatch(runner, /samples\s*=\s*software\s*\?\s*1\s*:\s*4/);
  assert.equal(runner.match(/checks\.active\(row,mode,name\)/g)?.length, 2);
  assert.match(runner, /checks\.offEquivalent\(record,records\.find\(row=>row\.name==='absent'\),frameCount\)/);
  assert.match(runner, /checks\.targetSettled\(row,2,targetBox\.width\)/);
});
