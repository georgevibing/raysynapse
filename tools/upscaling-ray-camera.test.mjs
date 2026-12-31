// SPDX-License-Identifier: MIT
// CPU shader and CMake contracts; no native player, GPU, network or downloads.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { basename, join, resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '..');
const folder = join(root, 'out/upscaling-ray-contracts');
const compiler = process.env.SLANGC ?? join(root, 'out/tools/slang-2026.24/bin', process.platform === 'win32' ? 'slangc.exe' : 'slangc');
const read = file => readFileSync(join(root, file), 'utf8');
const started = Date.now();
function run(command, args) {
  const result = spawnSync(command, args, { cwd: root, encoding: 'utf8',
    timeout: Math.max(1, Math.min(120000, 500000 - (Date.now() - started))), maxBuffer: 32 * 1024 * 1024 });
  assert.ifError(result.error);
  assert.equal(result.status, 0, `${command} ${args.join(' ')}\n${result.stdout}${result.stderr}`);
  return result;
}
const cmake = spawnSync('cmake', ['--version']).status === 0;
const slash = text => text.replaceAll('\\', '/');
let manifests;
function inventories() {
  if (manifests) return manifests;
  const fixture = join(folder, 'fixture');
  mkdirSync(fixture, { recursive: true });
  writeFileSync(join(fixture, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.28)
include("${slash(join(root, 'tools/staging/cameras/CMakeLists.txt'))}")
set(features photometric page_filters ambient_occlusion material diffuse_grid baked_light ray_shadows open_sky weather)
stage(upscaled \${features} upscaling)
stage(absent \${features})
function(capture_later rounds)
  if(rounds GREATER 0)
    math(EXPR next "\${rounds} - 1")
    cmake_language(EVAL CODE "cmake_language(DEFER CALL capture_later \${next})")
    return()
  endif()
  foreach(target IN ITEMS upscaled absent)
    get_target_property(files \${target} LINK_DEPENDS)
    file(WRITE "\${CMAKE_BINARY_DIR}/\${target}.txt" "")
    foreach(file IN LISTS files)
      get_property(recipe GLOBAL PROPERTY "ENGINE_RECIPE_\${file}")
      list(JOIN recipe "|" recipe)
      file(APPEND "\${CMAKE_BINARY_DIR}/\${target}.txt" "\${file}|\${recipe}\n")
    endforeach()
  endforeach()
endfunction()
capture_later(5)
`);
  const source = join(folder, 'source'), installed = join(folder, 'installed');
  for (const [build, options] of [[source, []], [installed, [`-DPACKAGE=${join(source, 'package')}`]]]) {
    const result = run('cmake', ['-S', fixture, '-B', build, '-G', 'Ninja', ...options]);
    writeFileSync(join(build, 'configure.log'), result.stdout + result.stderr);
  }
  // The inventory fixture supplies only a vertex hook; shader compilation also
  // needs a caller surface. Keep that test content in its generated directory.
  writeFileSync(join(source, 'surface.slang'), `void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {}
void materialSurface(MaterialInput i, inout MaterialSurface s) { s.color *= float3(.8, 1., .9); }
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
`);
  const load = (build, target) => new Map(readFileSync(join(build, `${target}.txt`), 'utf8').trim().split(/\r?\n/)
    .map(line => { const [file, name, source, entry, stage, ...flags] = line.split('|');
      return [basename(file), { file, name, source, entry, stage, flags }]; }));
  return manifests = { source: load(source, 'upscaled'), installed: load(installed, 'upscaled'), absent: load(source, 'absent') };
}

const rayNames = [
  'rays-physical-center-pages-ps.dxil', 'bare-rays-physical-center-pages-ps.dxil',
  'rays-grid-physical-center-pages-ps.dxil', 'rays-baked-physical-center-pages-ps.dxil',
  'sky-rays-physical-center-pages-ps.dxil', 'weather-rays-physical-center-pages-ps.dxil',
  'sky-bare-rays-physical-center-pages-ps.dxil', 'weather-bare-rays-physical-center-pages-ps.dxil',
  'sky-rays-grid-physical-center-pages-ps.dxil', 'weather-rays-baked-physical-center-pages-ps.dxil',
  'rays-material-host-center-pages-ps.dxil', 'rays-plain-material-host-center-pages-ps.dxil',
  'rays-material-kept-lobes-center-pages-ps.dxil',
];
test('source and installed packages supply the selected ordinary, biased and blended ray cameras', { skip: !cmake }, () => {
  const { source, installed, absent } = inventories();
  assert.deepEqual([...source.keys()].sort(), [...installed.keys()].sort(), 'the whole installed camera inventory matches the source build');
  for (const name of rayNames) for (const prefix of ['', 'upscale-camera-', 'upscale-camera-blend-']) {
    assert.ok(source.has(prefix + name), `source missing ${prefix + name}`);
    assert.ok(installed.has(prefix + name), `installed package missing ${prefix + name}`);
    if (prefix) {
      const recipe = source.get(prefix + name);
      assert.ok(recipe.flags.includes('-DRAY_SHADOWS=1'), `${prefix + name}: lost ray reads`);
      assert.ok(recipe.flags.includes('-DUPSCALE_CAMERA=1'), `${prefix + name}: lost material bias`);
      assert.equal(recipe.flags.includes('-DUPSCALE_BLEND=1'), prefix === 'upscale-camera-blend-');
    }
  }
  assert.ok([...absent].every(([name]) => !name.startsWith('upscale-') && !name.startsWith('fsr31-')),
    'an absent option cannot stage optional cameras or reconstruction');
  const ordinary = files => [...files.keys()].filter(name => !/^(?:upscale-|fsr31-)/.test(name)).sort();
  assert.deepEqual(ordinary(source), [...absent.keys()].sort(), 'ordinary files are unchanged when optional cameras are staged');
  assert.ok([...source.keys()].every(name => !name.includes('rays-upscale-camera-') && !name.startsWith('bare-upscale-')),
    'ray cameras precede the optional variants, with no unused reversed-prefix or bare-upscale sets');
});

function compile(recipe, name, extra = []) {
  const output = join(folder, `${name}.hlsl`);
  const flags = [...recipe.flags];
  flags[flags.indexOf('-target') + 1] = 'hlsl';
  const result = run(compiler, [recipe.source, '-entry', recipe.entry, '-stage', recipe.stage,
    '-I', join(root, 'engine'), ...flags, ...extra, '-o', output]);
  assert.doesNotMatch(result.stderr, /warning\[/i, name);
  return readFileSync(output, 'utf8');
}
const bindings = code => [...code.matchAll(/register\(([^)]+)\)/g)].map(([, slot]) => slot).sort();
const outputs = code => [...code.matchAll(/:\s*SV_Target(\d+)/gi)].map(([, slot]) => Number(slot));
test('compiled ray cameras keep resource slots, receiver motion and ray reads while adding bias and blend masks',
  { skip: !cmake || !existsSync(compiler), timeout: 290000 }, () => {
    const { source } = inventories();
    for (const name of rayNames) {
      const ordinary = compile(source.get(name), `${name}-ordinary`);
      const biased = compile(source.get('upscale-camera-' + name), `${name}-biased`);
      const blended = compile(source.get('upscale-camera-blend-' + name), `${name}-blended`);
      assert.deepEqual(bindings(biased), bindings(ordinary), `${name}: biased bindings`);
      assert.deepEqual(bindings(blended), bindings(ordinary), `${name}: blended bindings`);
      assert.deepEqual(outputs(ordinary), [0, 1]);
      assert.deepEqual(outputs(biased), [0, 1]);
      assert.deepEqual(outputs(blended), [0, 1, 2]);
      assert.doesNotMatch(ordinary, /\.SampleBias\(/);
      assert.ok([...biased.matchAll(/\.SampleBias\(/g)].length >= 3, `${name}: material bias`);
      assert.ok(/spare_\d+\[(?:int\()?0L?\)?\]\.x/.test(biased), `${name}: caller detail bias`);
      for (const [kind, code] of [['ordinary', ordinary], ['biased', biased], ['blended', blended]]) {
        assert.ok(/rays_\d+\.x/.test(code), `${name}/${kind}: the sun reads the traced shade`);
        if (!name.includes('bare-')) assert.ok(/rays_\d+\.y/.test(code), `${name}/${kind}: lamps read traced shades`);
      }
      assert.ok(/motion_\d+ = float4\(projectUV_[^;]+viewDepth_\d+\)/.test(biased), `${name}: receiver motion and physical depth`);
      assert.ok(/reactiveCoverage_\d+\s*:\s*SV_Target2/.test(blended), `${name}: reactive coverage output`);
    }
  });

test('compiled ray depth and denoising use the same bounded render-size grid',
  { skip: !cmake || !existsSync(compiler), timeout: 290000 }, () => {
    const { source } = inventories();
    for (const name of ['depth', 'depth4', 'first', 'first-cut', 'edge', 'edge-cut', 'smooth']) {
      const code = compile(source.get(`ray-${name}.dxil`), `ray-${name}`);
      assert.ok(/\[numthreads\(8, 8, 1\)\]/.test(code), `${name}: host dispatch dimensions`);
      if (name.startsWith('depth')) {
        assert.ok(/id_\d+\.xy\)? >= \(?rays_\d+\.layout_\d+\.yz/.test(code), `${name}: render extent bounds copy pass`);
      } else {
        assert.ok(/all\(p_\d+ < int2\(rays_\d+\.layout_\d+\.yz\)\)/.test(code) && /if\(!within_\d+\(/.test(code),
          `${name}: render extent bounds trace and denoise pass`);
      }
      const slots = bindings(code);
      assert.ok(slots.includes('b0') && slots.includes('u1'), `${name}: existing constants and work`);
      if (name.startsWith('depth')) assert.deepEqual(slots, ['b0', 't0', 'u1']);
      else assert.ok(slots.includes('u0'), `${name}: filtered shade shares the existing light buffer`);
      if (name === 'smooth') assert.deepEqual(slots, ['b0', 'u0', 'u1']);
    }
  });

function renderExtent(pipeline, native, rays, recipe, vulkan) {
  assert.match(pipeline, /output.temporal.width = output.upscale.render.width;\s*output.temporal.height = output.upscale.render.height;/);
  assert.match(native, /const glm::uvec2 pixels\{packet.temporal.width, packet.temporal.height\};[^]*rayBatch = passes::rays::layout\(pixels.x, pixels.y, samples, shade,/);
  assert.match(native, /rayShadows.prepare\(context, \*rayBatch\)/);
  assert.match(native, /rayPlan = detail::rayView\([^;]+packet.temporal.width,\s*packet.temporal.height,/);
  assert.match(native, /reserveLight\(rayBatch->coverage.offset \+ rayBatch->coverage.size\)/);
  assert.match(native, /rayShadows.record\([^;]+depth,[^;]+\*rayBatch, rayPlan\)/);
  assert.match(recipe, /pixels = std::uint64_t\(width\) \* height;/);
  assert.match(recipe, /scratch = 12 \* pixels;/);
  assert.match(recipe, /coverage\{firstByte, 8 \* pixels\}/);
  assert.match(recipe, /\{\(width \+ 7\) \/ 8, \(height \+ 7\) \/ 8\}/);
  assert.match(rays, /batch\.scratch/);
  assert.match(rays, /batch.record\(scene.cutouts\(\),[\s\S]+Dispatch\(groups.width, groups.height, 1\)/);
  assert.match(vulkan, /const auto \[width, height\] = extent;\s*[^;]+;\s*const auto batch = passes::rays::layout\(width, height, p.samples, first, limit\)/);
  assert.match(vulkan, /p.work = Buffer\(p.context, batch->scratch,/);
  assert.match(vulkan, /p.batch = \*batch;[\s\S]+p.batch.record\(p.holes,[\s\S]+groups.width, groups.height\)/);
}
test('ray depth, work and denoising follow the render extent before reconstruction', () => {
  const pipeline = read('engine/device/view.cpp'), native = read('engine/device/d3d12/transport.cpp');
  const rays = read('engine/device/d3d12/ray-shadows.hpp'), recipe = read('engine/device/passes/rays.hpp');
  const vulkan = read('engine/device/vulkan/ray-shadow-pass.cpp');
  renderExtent(pipeline, native, rays, recipe, vulkan);
  assert.throws(() => renderExtent(pipeline, native.replace(
    'layout(pixels.x, pixels.y, samples, shade', 'layout(viewWidth, viewHeight, samples, shade'),
  rays, recipe, vulkan));
  assert.throws(() => renderExtent(pipeline, native, rays, recipe.replace('12 * pixels', '8 * pixels'), vulkan));
  assert.throws(() => renderExtent(pipeline, native, rays, recipe, vulkan.replace('batch->scratch,', 'bytes,')));
  assert.ok(native.indexOf('rayShadows.record(') < native.indexOf('unsent.upscaleTicket = upPart->encode('));
  assert.match(read('engine/device/ray-shadows.hpp'), /f.eye = \{eye, float\(2 \* glm::length\(down\) \/ height\)\};\s*f.layout = \{first, width, height, 0\}/);
});

test('neither backend can override the prepared route through the removed packet flag', () => {
  for (const file of ['engine/device/pipeline.hpp', 'engine/device/view.cpp', 'engine/device/d3d12/transport.cpp', 'engine/device/webgpu/transport.cpp'])
    assert.doesNotMatch(read(file), /upscaleUnsupported|lateStock/);
  assert.doesNotMatch(read('engine/device/pipeline.hpp') + read('engine/device/view.cpp'), /mutable\s+upscaling::Choice/);
  assert.match(read('engine/device/upscaling/policy.cpp'), /stock = temporal::stockOnly\(input\);/);
  assert.match(read('engine/device/vulkan/transport.cpp'), /passes::temporal::route\(\s*packet\.upscale\.active, packet\.upscalePrepared, stockOnly,/);
  for (const backend of ['d3d12', 'webgpu']) {
    const text = read(`engine/device/${backend}/transport.cpp`);
    assert.match(text, /passes::temporal::route\(packet\.upscale\.active, upPart != nullptr, upscale && upscale->policy\.stockOnly\(\),[^;]*\{ return [^;]*; \},[^;]*\[&\] \{ return upPart->status\(\)\.spatialReady; \}\);/);
  }
  const shared = read('engine/device/passes/temporal.hpp');
  assert.match(shared, /const bool only = input\.spatialNeedsDepth \|\|/);
  assert.match(shared, /case UpscaleActive::single: return !stock && spatial\(\) \?/);
});
