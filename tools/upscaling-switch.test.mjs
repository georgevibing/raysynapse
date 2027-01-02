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
  for (const name of ['fsr31.hpp', 'upscale-part.cpp', 'upscale-load.cpp']) {
    assert.doesNotMatch(files[name], blockingCreate, `${name}: blocking pipeline create call remains`);
  }
  assert.match(files['fsr31.hpp'], /gpu\.kernel\(\{[^;]*\.later = true, \.behind = true\}\);/,
    'FSR compute programs must use async compilation on the shared queue');
  assert.equal(files['fsr31.hpp'].match(/gpu\.(?:kernel|screen)\(/g).length, 1, 'one call makes every program of FSR');
  assert.match(body(files['effects.hpp'], 'Kernel kernel(const gpu::rhi::KernelDesc& desc)'), /if \(desc\.behind && turns\)\s*turns->add\(std::move\(start\), true\);/,
    'compute programs must take their turn on the shared queue');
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
  assert.match(startCamera, /pipeline\(biasedRecipe, false\)/,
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
    'fsr31.hpp': clean(read('raysynapse/device/passes/fsr31.hpp')),
    'effects.hpp': clean(read('raysynapse/device/webgpu/effects.hpp')),
    'upscale-part.cpp': clean(read('raysynapse/device/webgpu/upscale-part.cpp')),
    'upscale-load.cpp': clean(read('raysynapse/device/webgpu/upscale-load.cpp')),
    'scene-pass.cpp': clean(read('raysynapse/device/webgpu/scene-pass.cpp')),
    'transport.cpp': clean(read('raysynapse/device/webgpu/transport.cpp')),
    'upscale.hpp': clean(read('raysynapse/device/passes/upscale.hpp')),
  };
  assertNoBlockingUpscaling(files);

  // Negative controls: any blocking create call or counted camera must fail.
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'fsr31.hpp': files['fsr31.hpp'] + '\nvoid bad() { gpu.CreateComputePipeline(&d); }',
  }), /blocking pipeline create/);
  assert.throws(() => assertNoBlockingUpscaling({
    ...files,
    'effects.hpp': files['effects.hpp'].replace('turns->add(std::move(start), true)', 'start()'),
  }), /turn on the shared queue/);
  for (const late of ['.later = true, .behind = true', '.later = true'])
    assert.throws(() => assertNoBlockingUpscaling({
      ...files,
      'fsr31.hpp': files['fsr31.hpp'].replace(late, late === '.later = true' ? '.later = false' : '.later = true'),
    }), /async compilation on the shared queue/);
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
      /(biasedRecipe, )false\)/,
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
  const queue = clean(read('raysynapse/device/webgpu/program-queue.hpp'));
  const own = clean(read('raysynapse/device/webgpu/own.hpp'));
  const pass = clean(read('raysynapse/device/webgpu/scene-pass.cpp'));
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
  const part = clean(read('raysynapse/device/webgpu/upscale-part.cpp'));
  const transport = clean(read('raysynapse/device/webgpu/transport.cpp'));
  const pass = clean(read('raysynapse/device/webgpu/scene-pass.cpp'));

  const init = body(part, 'void initialize()');
  assert.match(init, /prepareFsr\(\)/, 'BridgePrograms::initialize starts FSR programs too');
  const progress = body(clean(read('raysynapse/device/passes/upscale-view.hpp')), 'void progress(std::uint64_t room)');
  const first = progress.match(/if \(([^;]*)\)\s*return;/)[1];
  assert.match(first, /asked == Size\{\}/, 'prepared-off never allocates FSR images');
  assert.match(first, /!shared\.sharpens/, 'images wait until FSR programs are ready');
  assert.match(first, /histories\.pending\(\)/, 'no size changes under a frame');
  assert.ok(progress.indexOf('gpu.request(') > progress.indexOf('return;') && progress.indexOf('histories.prepare(') > progress.indexOf('gpu.request('));
  assert.match(body(part, 'void progress(std::uint64_t bytes)'), /shared->advance\(\), view->progress\(bytes\);/);
  assert.doesNotMatch(body(part, 'struct BridgePrograms final'), /(?:histories|view)\b/, 'the programs own no histories');

  const prepareUpscale = body(transport, 'upscaling::Choice Pipeline::prepareUpscale(');
  assert.match(prepareUpscale, /if \(!view\.part\) return;\s*if \(auto answer = advance\(available, !off \|\| p\.drawn\)/);
  assert.match(prepareUpscale, /if \(progress\) view\.part->progress\(budget\)/);
  assert.match(transport, /submission\.submitted\(\);\s*drawn = true;/, 'prepared Off starts after the first picture, a requested mode at once');
  assert.match(prepareUpscale, /status\.groupReady && !view\.policy\.refuses\(2\)\) \{\s*auto camera = p\.prepareUpscaleCamera\(\)/);
  const policy = body(clean(read('raysynapse/device/upscaling/policy.cpp')), 'Choice UpscalePolicy::prepare(');
  assert.match(policy, /if \(!tried\)\s*host\.background\(off, input\.availableBytes\);/, 'every view goes on preparing');
  assert.match(policy, /upscaling::choosePending\(/);

  const prepareCameras = body(pass, 'ScenePass::UpscaleCameraStatus ScenePass::prepareUpscaleCameras(');
  assert.match(prepareCameras, /state && state->upscalePrewarm[\s\S]*startCamera\(state, false\)/);
});

test('spatial output after live FSR uses the scene, even after both stock histories were released', () => {
  const transport = clean(read('raysynapse/device/webgpu/transport.cpp'));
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
    // What lies over the picture tests the distances in it. picture-steps-tests.cpp has the readers.
    assert.match(source, /\.result = EffectContext::Lent\{\{\.view = feedback\}\},/);
  };
  validate(transport);
  for (const token of ['images.hdr.view', 'images.hdr.texture', 'imageId(feedbackTexture)', '{{.view = feedback}}']) {
    const broken = transport.replaceAll(token, 'images.history[images.write].texture');
    assert.throws(() => validate(broken), assert.AssertionError);
  }
});

test('reopened WebGPU glass and blend passes restore the same reduced viewport as opaque draws', () => {
  const check = (source, view) => {
    // Every opening takes its place anew, with the part that the camera covers.
    assert.match(source, /made\{[^;]*?\};\s*if \(opening\.place != At::foreground && \(packet\.temporal\.scale != TemporalScale::off \|\| fsr \|\| spatial\)\)\s*made\.part = \{packet\.temporal\.width, packet\.temporal\.height\};/);
    assert.match(view, /marks = beginPass\([^;]*\);\s*if \(const auto size = now->size\.width \? now->size : place\.part; size\.width\)\s*marks\.SetViewport\(0, 0, float\(size\.width\), float\(size\.height\), 0, 1\);/);
    // The surfaces below a mirrored view, in its pass.
    assert.match(view, /Recorder& next\([^)]*\) \{[^}]*marks\.SetViewport\(0, float\(below\.top\), float\(below\.part\.width\), float\(below\.part\.height\), 0, 1\);/);
    // What draws in front opens its places through the same view.
    assert.match(source, /fo::record<fo::webgpu>\(sceneView, body\)/);
    assert.match(clean(read('raysynapse/device/passes/frame-steps.hpp')), /scene::front\(view,/);
    assert.doesNotMatch(source.slice(source.indexOf('fo::Body body{'), source.indexOf('fo::record<fo::webgpu>(')), /beginPass|SetViewport/);
  };
  const transport = clean(read('raysynapse/device/webgpu/transport.cpp')), view = clean(read('raysynapse/device/webgpu/scene-view.hpp'));
  check(transport, view);
  assert.throws(() => check(transport.replace('|| fsr || spatial))', '|| fsr))'), view), assert.AssertionError);
  for (const viewport of ['marks.SetViewport(0, 0, float(size.width)', 'marks.SetViewport(0, float(below.top)'])
    assert.throws(() => check(transport, view.replace(viewport, 'none(')), assert.AssertionError, viewport);
});

test('refused browser upscaling programs name the program in their diagnostic', () => {
  const part = clean(read('raysynapse/device/webgpu/upscale-part.cpp'));
  const pass = clean(read('raysynapse/device/webgpu/scene-pass.cpp'));
  assert.match(body(part, 'bool arrived('), /why = \{Reason::evaluationFailed, std::string\(name\) \+ " program refused: " \+ programs\.fault\(effects\)\};/);
  assert.match(part, /arrived\(made\.around, \*programCheck, "Upscale bridge", made\.lost\)/);
  assert.match(part, /arrived\(made\.fsr, \*fsrCheck, "FSR", made\.refused\)/);
  for (const pass of ['upscale.hpp', 'fsr31.hpp'])
    assert.match(clean(read('raysynapse/device/passes/' + pass)), /== rhi::Compiled::refused\)\s*return gpu\.fault\(kernel\);/, pass);
  assert.match(pass, /if \(\(refused \|\| optional\) && !state->pipeline\)/);
  assert.match(pass, /"The graphics driver refused " \+ shader\.name/);
  assert.match(pass, /"The graphics driver refused " \+ name \+ ": "/);
});

test('Direct3D 12 creates FSR and bridge programs at Pipeline construction, never at a switch', () => {
  const transport = clean(read('raysynapse/device/d3d12/transport.cpp'));
  const sharedTransport = clean(read('raysynapse/device/transport.cpp'));
  const part = clean(read('raysynapse/device/d3d12/upscale-part.cpp'));
  assert.match(transport, /initializeUpscale\(quality/);
  assert.match(body(sharedTransport, 'void Pipeline::initializeUpscale('), /planUpscale\(UINT32_MAX/);
  assert.match(body(transport, 'upscaling::Choice Pipeline::prepareUpscale('), /p\.upscaleShared = d3d12::makeUpscale\(/);
  const shared = body(part, 'Shared(Context& gpu');
  assert.match(shared, /if \(!made\.refused\) made\.fsr\.create\(owner, UpscaleFormatTier::narrow\);/);
  assert.match(part, /UpscalePrograms made;/);
  assert.match(shared, /add\(made\.lost, \{up::finishes\}\);[\s\S]*add\(made\.steps, \{up::masks, up::gas, up::clouds\}\)/);
  assert.doesNotMatch(body(part, 'class Bridge final') + body(clean(read('raysynapse/device/passes/upscale-view.hpp')), 'class Upscaler {'), /\b(?:build|kernel|fsr\.create|CreateComputePipelineState|CreateGraphicsPipelineState)\s*\(/);
});

// Quality to Performance while FSR draws: the accepted size keeps its histories and inputs until the
// images around it are ready too, then both change in one frame.
function replacesTogether(fsr, view, part) {
  const prepare = body(fsr, 'rhi::Fit prepare(Gpu& gpu');
  assert.doesNotMatch(prepare, /leave\(|now\.(?:emplace|reset)|std::move\(\*next\)/, 'a replacement must not be taken over before the caller accepts it');
  assert.equal(fsr.match(/now\.emplace\(/g).length, 1, 'one place changes the size');
  assert.match(body(fsr, 'void accept(Gpu& gpu)'), /!= rhi::Fit::yes\)\s*throw[\s\S]*leave\(gpu\);\s*now\.emplace\(std::move\(\*next\)\);/);
  assert.doesNotMatch(body(fsr, 'std::uint64_t record(Gpu& gpu'), /(?<!\.)\bnext\b/, 'the accepted size must draw meanwhile');
  assert.equal(view.match(/histories\.accept\(/g).length, 1);
  assert.match(body(view, 'void progress(std::uint64_t room)'), /if \(here != rhi::Fit::yes \|\| beside != rhi::Fit::yes\)\s*return;\s*take\(\);/,
    'the images around FSR decide when it changes');
  assert.match(body(view, 'void take()'), /histories\.accept\(gpu\);[^]*around\.draw\(&pictures\);/);
  assert.match(part, /static constexpr bool overlaps = true;/, 'the old size draws until then');
}
test('a new size takes over with its images in one frame, and the old size draws until then', () => {
  const fsr = clean(read('raysynapse/device/passes/fsr31.hpp')), view = clean(read('raysynapse/device/passes/upscale-view.hpp')), part = clean(read('raysynapse/device/webgpu/upscale-part.cpp'));
  replacesTogether(fsr, view, part);
  assert.throws(() => replacesTogether(fsr, view.replace('here != rhi::Fit::yes || beside', 'beside'), part), /images around FSR/);
  assert.throws(() => replacesTogether(fsr.replace('const auto answer = next->memory.state();', 'const auto answer = next->memory.state(); leave(gpu);'), view, part), /before the caller accepts/);
});

test('a reflection snapshot leaves the fourth channel alone', () => {
  const steps = clean(read('raysynapse/device/passes/upscale.hpp')), pass = clean(read('raysynapse/device/webgpu/scene-pass.cpp'));
  assert.match(steps, /Step\{Program::remember,[^;]*?Resource::before, rhi::Format::rgba16f, rhi::Blend::light\}/);
  assert.match(clean(read('raysynapse/device/webgpu/effects.hpp')), /if \(desc\.blend == layer \|\| desc\.blend == light\)\s*first\.writes = Red \| Green \| Blue;/);
  assert.match(pass, /\.writeMask = target\.writes\}/);
});

test('Off leaves the ordinary history to the view until another technique gave it up', () => {
  const web = clean(read('raysynapse/device/webgpu/transport.cpp'));
  const policy = clean(read('raysynapse/device/upscaling/policy.cpp'));
  // A history that does not fit, at 6K for example, must not hold back a picture that draws without it. New
  // pictures of a changed sample count do not mean that the finer history is there.
  assert.match(policy, /const bool detail = off \?[^;]*\(!live\.pictures \|\| gone \|\| live\.unmade\) &&\s*live\.share\.value_or\(detail::temporalBytes\([^;]*2 \* offer\.historyLimit\)\) != 0/);
  const transport = clean(read('raysynapse/device/d3d12/transport.cpp'));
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
