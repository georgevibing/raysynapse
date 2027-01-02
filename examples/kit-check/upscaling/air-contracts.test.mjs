// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { basename, join, resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '../../..');
const read = path => readFileSync(join(root, path), 'utf8').replaceAll('\r\n', '\n');
const clean = text => text.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
const web = clean(read('raysynapse/device/webgpu/transport.cpp'));
const native = clean(read('raysynapse/device/d3d12/transport.cpp'));
const vulkan = clean(read('raysynapse/device/vulkan/transport.cpp'));
const shared = clean(read('raysynapse/device/transport.cpp'));
const temporal = clean(read('raysynapse/device/passes/temporal.hpp'));
const steps = clean(read('raysynapse/device/passes/picture-steps.hpp'));
const cmake = read('raysynapse/device/stage.cmake').replace(/#[^\n]*/g, '');
const compilation = read('raysynapse/device/compile.cmake').replace(/#[^\n]*/g, '');
function between(text, start, end) {
  const first = text.indexOf(start), last = text.indexOf(end, first + start.length);
  assert.ok(first >= 0 && last > first, `Missing range: ${start} … ${end}`);
  return text.slice(first, last);
}
function cmakeBody(text, name) {
  const body = text.match(new RegExp(`function\\(${name}(?:\\s+[^)]*)?\\)([^]*?)endfunction\\(\\)`));
  assert.ok(body, `Missing CMake function ${name}`);
  return body[1];
}
// The picture that a resolve or an upscaler has made is there before the drops, and shown after them.
function rainOver(text) {
  const order = ['on.upscale(', 'on.thin()', 'on.rain->drops(gpu, recorder, slot, way.turn, on.drops, loans, on.result, on.over, way.size);', 'parts.mapping.record('];
  const found = order.map(step => text.indexOf(step));
  assert.ok(found.every((at, i) => at > (i ? found[i - 1] : 0)), 'The way to the screen has another order');
}
function rainWeb(text) {
  const call = '.rain = falling.get(), .drops = airPlan.work.drops,';
  const selected = between(text, 'const auto [feedback, feedbackTexture]', '});');
  assert.match(selected, /mx::feedback\(\s*mx::resolve\(fsr, spatial\),/);
  assert.match(selected, /std::pair\{upPart->resultView\(\), upPart->resultTexture\(\)\}/);
  assert.ok(text.includes('upPart->encode(encoder'));
  assert.ok(text.includes(call));
  assert.ok(text.includes('.result = EffectContext::Lent{{.view = feedback}}'));
  assert.match(text, /const auto finished = linear \? linearTarget : output;[^]*\.over = EffectContext::Target\{\.view = finished\}/);
}
function rainNative(text) {
  assert.match(text, /auto& feedback = \*feedbackImage\(\);/);
  assert.match(text, /mx::feedback\(mx::resolve\(fsr, spatial\),[^]*?return upPart->result\(\);/);
  const before = 'transition(list, feedback, READABLE, READ);';
  const call = '.rain = &falling, .drops = airPlan.work.drops,';
  assert.ok(text.includes(call) && text.includes('const EffectContext::Lent result{{&feedback}, READ, READABLE};') && text.includes('.result = result,'),
    'drops read the result');
  const after = 'transition(list, feedback, READ, READABLE);';
  // One pair for all readers of the result. A second pair inside it would name a wrong state.
  assert.equal(text.split(before).length, 2);
  assert.equal(text.split(after).length, 2);
  const shows = text.indexOf('po::picture(');
  assert.ok(shows > 0 && shows < text.indexOf(before) && text.indexOf(before) < text.indexOf(after));
  assert.match(text, /READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE/);
}
test('rain consumes the sharp RGB/depth result before output mapping on both backends', () => {
  rainWeb(web); rainNative(native); rainOver(steps);
  assert.throws(() => rainOver(steps.replace('on.result, on.over, way.size);', 'on.linear, on.over, way.size);')));
  assert.throws(() => rainWeb(web.replace('std::pair{upPart->resultView()', 'std::pair{images.history[images.write].view')));
  const leave = 'transition(list, feedback, READ, READABLE);';
  assert.throws(() => rainNative(native.replace(leave, '')));
  assert.throws(() => rainNative(native.replace('po::picture(', `${leave} po::picture(`)));
});

function stockFeedback(text, rules = temporal, adapters = [web, native, vulkan]) {
  assert.match(rules, /bool stockOnly\(upscaling::PlanInput& input\) \{\s*const bool only = input\.spatialNeedsDepth \|\| \(!input\.allowSuperResolution/);
  assert.ok(text.includes('stock = temporal::stockOnly(input);'));
  assert.match(text, /const bool spatial = [^;]*!stock\b[^;]*;/);
  assert.match(text, /const bool filter = [^;]*\bspatial\b[^;]*;/);
  for (const adapter of adapters) assert.match(adapter, /[pP]olicy\)?\.stockOnly\(\)/);
}
test('weather and atmosphere fallback preserve stock RGB/depth while successful FSR stays eligible', () => {
  const input = between(shared, 'upscaling::PlanInput Pipeline::upscaleInput', 'void Pipeline::selectViews');
  assert.match(input, /input\.spatialNeedsDepth = [^;]*\|\| weatherReserved \|\| atmosphereHeight > 0;/);
  const policy = clean(read('raysynapse/device/upscaling/policy.cpp'));
  stockFeedback(policy);
  assert.match(policy, /if \(reason != UpscaleReason::none\)\s*choice\.reason = reason;/);
  assert.match(read('raysynapse/device/upscaling/plan.hpp'), /bool spatialNeedsDepth = false;/);
  assert.throws(() => stockFeedback(policy, temporal.replace('input.spatialNeedsDepth || ', '')));
  assert.throws(() => stockFeedback(policy.replace('temporal::stockOnly(input)', 'false')));
  assert.throws(() => stockFeedback(policy.replace('!enlarging && !stock', '!enlarging')));
  for (const adapter of [web, native, vulkan])
    assert.throws(() => stockFeedback(policy, temporal, [adapter.replaceAll('.stockOnly()', '.none()')]));
});

function skyMotion(text) {
  assert.match(text, /float4 motion\s*:\s*SV_Target1/);
  assert.match(text, /before\s*=\s*frame\.previous\.apply\(float4\(d,0\)\)/);
  assert.match(text, /motion\s*=\s*projectUV\(before\)-i\.position\.xy\*frame\.screen\.zw\+frame\.jitter\.zw/);
  assert.match(text, /before\.w>1e-6\s*\?\s*float4\(motion,SKY_DEPTH,SKY_DEPTH\)/);
}
test('picture and clear open sky supply rotational motion with the existing jitter convention', () => {
  for (const file of ['sky.slang', 'open-sky-picture.slang']) {
    const source = clean(read(`raysynapse/device/shaders/${file}`));
    skyMotion(source);
    assert.throws(() => skyMotion(source.replace('float4(d,0)', 'float4(d,1)')));
    assert.throws(() => skyMotion(source.replace('float4(motion,SKY_DEPTH,SKY_DEPTH)', 'float4(0,0,SKY_DEPTH,SKY_DEPTH)')));
  }
});

function webSkyTargets(text) {
  assert.match(text, /std::array<ColorTargetState, 2> colors/);
  assert.match(text, /colors\[0\]\.format = colors\[1\]\.format = /);
  assert.match(text, /\.targetCount = colors\.size\(\)/);
  assert.doesNotMatch(text, /colors\[1\]\.writeMask = ColorWriteMask::None/);
}
function nativeSkyTargets(text) {
  assert.match(text, /\b(desc|drawn)\.NumRenderTargets = 2;/);
  assert.match(text, /\b(desc|drawn)\.RTVFormats\[0\] = \1\.RTVFormats\[1\] = HDR_FORMAT/);
  assert.doesNotMatch(text, /RenderTarget\[1\]\.RenderTargetWriteMask = 0/);
}
test('both sky backends write the existing motion attachment; only additive stars suppress it', () => {
  // Only a backdrop that lies over the scene, as the fog does, leaves the motion alone. So does a draw that blends and asks for it.
  const made = (api, name, over) => {
    const text = between(clean(read(`raysynapse/device/${api}/effects.hpp`)), `${name}(const SceneLayout`, '\n    }\n');
    assert.match(text, over);
    return text.replace(over, '');
  };
  const backdrop = (api, over) => made(api, 'Backdrop backdrop', over);
  const ws = backdrop('webgpu', /if \(wanted\.over\) \{[^}]*writeMask = ColorWriteMask::None;\s*\}/);
  const wo = made('webgpu', 'Kernel cover', /if \(desc\.blend != Blend::none\) \{[^}]*if \(!desc\.moves\)\s*colors\[1\]\.writeMask = ColorWriteMask::None;\s*\}/);
  const ns = backdrop('d3d12', /if \(wanted\.over\) \{[^}]*RenderTargetWriteMask = 0;\s*\}/);
  const no = made('d3d12', 'Kernel cover', /if \(blend != rhi::Blend::none\) \{[^}]*if \(!moves\)\s*drawn\.BlendState\.RenderTarget\[1\]\.RenderTargetWriteMask = 0;\s*\}/);
  webSkyTargets(ws); webSkyTargets(wo); nativeSkyTargets(ns); nativeSkyTargets(no);
  const open = clean(read('raysynapse/device/passes/open-sky.hpp')), [picture, stars] = open.match(/gpu\.cover\(scene\.open, \{[^}]*\}/g);
  assert.match(picture, /"psOpenSky"[^}]*\.moves = true/);
  assert.doesNotMatch(picture, /\.blend/);
  assert.match(stars, /"psOpenStars"[^}]*\.blend = rhi::Blend::add/);
  assert.doesNotMatch(stars, /\.moves/);
  const panorama = clean(read('raysynapse/device/passes/sky-picture.hpp')), calls = panorama.match(/gpu\.backdrop\(scene, \{[^}]*\}/g);
  assert.equal(calls?.length, 2);
  for (const call of calls) assert.doesNotMatch(call, /true/, 'the sky picture draws its own motion');
  assert.match(clean(read('raysynapse/device/passes/fog-volume.hpp')), /gpu\.backdrop\(scene, \{[^}]*"Fog background", true\}/);
  assert.throws(() => webSkyTargets(wo.replace('ColorTargetState, 2', 'ColorTargetState, 1')));
  assert.throws(() => nativeSkyTargets(ns.replace('NumRenderTargets = 2', 'NumRenderTargets = 1')));
});

function exclusions(text) {
  const list = text.match(/foreach\(option IN ITEMS ([^)]+)\)/)?.[1].trim().split(/\s+/);
  assert.deepEqual(list, ['UPSCALE_CAMERA', 'UPSCALE_BLEND', 'RAY', 'SURFACE_ONLY', 'SAMPLE_CUTOUTS', 'JOINT_FILTER']);
}
test('air camera recipes admit clouds and atmosphere; only clouds below 256 pixels remain refused', () => {
  exclusions(compilation);
  assert.throws(() => exclusions(compilation.replace('ITEMS UPSCALE_CAMERA', 'ITEMS SKY UPSCALE_CAMERA')));
  assert.throws(() => exclusions(compilation.replace('RAY SURFACE_ONLY', 'RAY ATMOSPHERE SURFACE_ONLY')));
  const refused = between(shared, 'input.compositeSnapshot =', 'const bool foreground');
  assert.match(refused, /effects\.openSky\.clouds\.any\(\)\s*\|\|\s*effects\.openSky\.highClouds\.any\(\)\s*\|\|\s*cloudsShown > 0/);
  assert.match(refused, /upscaling::renderSize\(\{w, h\}, up\.requested\.mode\)\.width < 256/);
  assert.throws(() => exclusions(compilation.replace('RAY SURFACE_ONLY', 'RAY RAY_SHADOWS SURFACE_ONLY')));
  assert.doesNotMatch(refused, /if \([^)]*activeViews\.screenReflections/, 'screen reflections and mirrors draw with FSR');
  assert.doesNotMatch(refused, /atmosphereHeight > 0/, 'atmosphere draws through FSR rather than refusing');
  assert.doesNotMatch(refused, /const bool clouded|clouded \|\| (?:activeViews\.)?screenReflections/);
  assert.doesNotMatch(refused, /[^.]screenReflections/, 'reflections prepared for another level draw nothing in this one');
  assert.match(shared, /bool Pipeline::compositeSnapshot\(\) const noexcept \{\s*return [^;]*\|\| upscaleClouds;/);
});

test('atmosphere FSR sky reuses the scene atlas and sampler on both backends and stages only with atmosphere', () => {
  const sky = clean(read('raysynapse/device/shaders/sky.slang'));
  assert.match(sky, /#ifdef UPSCALE_ATMOSPHERE[\s\S]*?#include "atmosphere\.slang"/);
  assert.match(sky, /\[\[vk::binding\(11,0\)\]\]\s*Texture2D<float4>\s*atmosphereAtlas;/);
  assert.match(sky, /Texture2D<float4>\s*atmosphereAtlas\s*:\s*register\(t4,space1\);/);
  assert.match(sky, /atmosphereSky\(atmosphereAtlas,wrap,i\.position\.xy\)\*\(frame\.reserved\[1\]\.x\*frame\.reserved\[1\]\.w\)/);
  const upCmake = read('raysynapse/device/upscaling.cmake').replace(/#[^\n]*/g, '');
  assert.match(upCmake, /upscale-camera-atmosphere-sky-vs[^]*-DUPSCALE_ATMOSPHERE=1/);
  assert.match(upCmake, /upscale-camera-atmosphere-sky-ps[^]*-DUPSCALE_ATMOSPHERE=1/);
  assert.match(cmakeBody(cmake, 'raysynapse_stage_atmosphere'), /RAYSYNAPSE_HAS_ATMOSPHERE TRUE/);
  assert.match(cmakeBody(cmake, '_raysynapse_upscale_programs'), /if\(hasAtmosphere\)[^]*raysynapse-upscaling-atmosphere-shaders/);
  assert.match(clean(read('raysynapse/device/passes/sky-picture.hpp')),
    /gpu\.backdrop\(scene, \{"upscale-camera-atmosphere-sky-vs", "upscale-camera-atmosphere-sky-ps", "vsSky", "psSky", "Atmosphere"\}, nullptr\)/);
  assert.match(web, /sky\.createAtmosphere\(shared\(\), \{sceneLayout\}\)/);
  const drawn = /\.behind = \{\.opened = opened, \.panorama = sky\.isPanorama\(\), \.atmosphere = sky\.isAtmosphere\(\), \.fsr = fsr\}/;
  assert.match(clean(read('raysynapse/device/passes/view-plan.hpp')), /view\.pictured = sky::pictured\(has\.behind, packet\.camera, effects\);/);
  assert.match(clean(read('raysynapse/device/passes/sky.hpp')), /from\.fsr && from\.atmosphere/);
  assert.match(web, drawn);
  assert.match(web, /sky\.draw\(behind, reverse\)/);
  assert.match(native, /p\.sky\.createAtmosphere\(p\.shared\(\), \{p\.primary\.states\.mesh\.Get\(\)\}\)/);
  assert.match(native, drawn);
  assert.match(native, /sky\.draw\(behind, reverse\)/);
  assert.match(native, /if \(atmosphere\)\s*bindings\.table\(ATMOSPHERE, firstMaterial - 1\);/);
  assert.doesNotMatch(read('examples/kit-check/upscaling/effects-air.hpp'), /"atmosphere"[^\n]*\.fallback/);
});

function deferredOrder(text, first) {
  const queued = [], completed = [];
  function invoke(name) {
    if (name.endsWith('_programs')) { completed.push(name); return; }
    const body = cmakeBody(text, name);
    const call = body.match(/DEFER CALL ([a-z_]+)/)?.[1];
    assert.ok(call, `Missing deferred call from ${name}`);
    queued.push(call);
  }
  for (const name of first) invoke(name);
  while (queued.length) invoke(queued.shift());
  assert.deepEqual(completed, ['_raysynapse_air_programs', '_raysynapse_upscale_programs']);
}
test('optional cameras observe final air recipes regardless of the public call order', () => {
  const order = ['raysynapse_stage_upscaling', '_raysynapse_air_later'];
  deferredOrder(cmake, order); deferredOrder(cmake, order.toReversed());
  const early = cmake.replace('DEFER CALL _raysynapse_upscale_later', 'DEFER CALL _raysynapse_upscale_last');
  assert.throws(() => deferredOrder(early, order));
});

function finalRecipes(text, profiles = compilation) {
  const assemble = cmakeBody(text, '_raysynapse_upscale_programs'), chosen = cmakeBody(text, '_raysynapse_last_named');
  for (const list of ['cameras', 'blended']) assert.ok(assemble.includes(`_raysynapse_last_named(${list})`));
  assert.match(chosen, /if\(NOT EMSCRIPTEN\)\s*return\(\)/);
  assert.match(chosen, /list\(REVERSE files\)[^]*cmake_path\(GET file FILENAME name\)\s*if\(NOT name IN_LIST names\)/, 'last input wins');
  assert.match(chosen, /list\(REVERSE chosen\)\s*set\(\$\{list\} \$\{chosen\} PARENT_SCOPE\)/);
  const variants = cmakeBody(text, '_raysynapse_camera_variants');
  assert.match(variants, /if\(kind MATCHES "\^UPSCALE" AND EMSCRIPTEN\)\s*cmake_path\(GET name FILENAME name\)/, 'both camera outputs use the basename');
  const air = cmakeBody(text, '_raysynapse_air_programs');
  assert.match(air, /if\(EMSCRIPTEN AND kinds\)\s*set\(kinds WEATHER\)/);
  assert.match(profiles, /_raysynapse_camera_profile\(SKY sky- -DSKY=1\)/, 'native sky prefix');
  assert.match(profiles, /if\(EMSCRIPTEN\)\s*_raysynapse_camera_profile\(WEATHER air\/ -DWEATHER=1\)\s*else\(\)\s*_raysynapse_camera_profile\(WEATHER weather- -DWEATHER=1\)\s*endif\(\)/, 'weather profile for each platform');
  assert.match(air, /_raysynapse_camera_variants\(\$\{kind\} \$\{target\}-\$\{name\}-cameras \$\{programs\}\)/, 'use the selected air profile');
}
test('browser cameras select the last basename; native sky and weather names remain distinct', () => {
  finalRecipes(cmake);
  assert.throws(() => finalRecipes(cmake.replace('list(REVERSE files)', '')), /last input wins/);
  assert.throws(() => finalRecipes(cmake.replace('kind MATCHES "^UPSCALE" AND EMSCRIPTEN', 'kind STREQUAL "UPSCALE" AND EMSCRIPTEN')), /both camera outputs/);
  for (const prefix of ['air/', 'weather-'])
    assert.throws(() => finalRecipes(cmake, compilation.replace('WEATHER ' + prefix, 'WEATHER wrong-')), /weather profile/);
  assert.throws(() => finalRecipes(cmake.replace('_raysynapse_camera_variants(${kind}', '_raysynapse_camera_variants(SKY')), /selected air profile/);
});

function bindings(code) {
  const slots = [...code.matchAll(/@binding\((\d+)\)\s*@group\((\d+)\)/g)]
    .map(([, binding, group]) => `${group}:${binding}`).sort();
  assert.ok(slots.length);
  return slots;
}
const built = process.env.RAYSYNAPSE_UPSCALING_DIAGNOSTIC;
if (built) test('compiled optional cameras keep final air flags, material bindings and packed identities', () => {
  const dir = resolve(root, built);
  const files = readFileSync(join(dir, 'game-upscaling/programs.txt'), 'utf8').trim().split('\n');
  const packed = JSON.parse(readFileSync(join(dir, 'player/upscaling/shaders.json'), 'utf8')).files;
  const commands = readFileSync(join(dir, 'build.ninja'), 'utf8').split('\n').filter(line => /^  COMMAND = /.test(line));
  assert.deepEqual(Object.keys(packed).sort(), files.map(file => basename(file)).sort());
  for (const required of ['upscale-cloud-picture.wgsl', 'upscale-cloud-mask.wgsl',
      'upscale-camera-atmosphere-sky-vs.wgsl', 'upscale-camera-atmosphere-sky-ps.wgsl'])
    assert.ok(Object.hasOwn(packed, required), `Missing packed shader: ${required}`);
  const cameras = files.filter(file => basename(file).startsWith('upscale-camera-'));
  assert.ok(cameras.length > 0);
  for (const file of cameras) {
    const name = basename(file);
    const code = readFileSync(file, 'utf8');
    assert.equal(packed[name], code, name);
    const command = commands.find(line => line.includes(`-o ${file} `));
    if (name.startsWith('upscale-camera-atmosphere-sky-')) {
      assert.ok(command?.includes('-DUPSCALE_ATMOSPHERE=1'), name);
      continue;
    }
    const blended = name.startsWith('upscale-camera-blend-');
    const ordinary = name.slice((blended ? 'upscale-camera-blend-' : 'upscale-camera-').length);
    const isAtmosphere = ordinary.includes('atmosphere-');
    assert.ok(command?.includes('-DUPSCALE_CAMERA=1'), name);
    if (blended) assert.ok(command?.includes('-DUPSCALE_BLEND=1'), name);
    if (isAtmosphere) assert.ok(command?.includes('-DATMOSPHERE=1'), name);
    else assert.ok(command?.includes('-DWEATHER=1'), name);
    const plain = readFileSync(join(dir, isAtmosphere ? 'game-shaders' : 'game-weather-cameras/air', ordinary), 'utf8');
    assert.deepEqual(bindings(code), bindings(plain), name);
    assert.match(code, /textureSampleBias\(/);
    assert.match(code, /spare(?:_\d+)?\s*\[\s*(?:[iu]32\()?0(?:u)?\)?\s*\]\s*\.x/);
  }
});
