// SPDX-License-Identifier: MIT
// Which programs raysynapse/device/stage.cmake builds for a game. No shader compiler is needed.
import assert from 'node:assert/strict';
import { execFile, spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { availableParallelism, tmpdir } from 'node:os';
import { basename, join, relative } from 'node:path';
import { describe, it } from 'node:test';
import { fileURLToPath } from 'node:url';
import { runInNewContext } from 'node:vm';
import { core } from '../raysynapse/device/pack-upscaling.mjs';
import { parts as ofBase } from '../packages/raysynapse/pack-shaders.mjs';
import { abilities, gather } from '../packages/raysynapse/cli/shaders.mjs';

const project = fileURLToPath(new URL('staging', import.meta.url));
const cmake = process.env.CI || spawnSync('cmake', ['--version']).status === 0; // CI skips nothing.
const run = (...args) => new Promise(done => execFile('cmake', args, { encoding: 'utf8', maxBuffer: 2 ** 26 },
  (error, stdout, stderr) => done({ status: error ? error.code ?? 1 : 0, stdout, stderr: stderr || (error?.message ?? '') })));
// Each case waits for CMake nearly all the time and has a folder of its own, so they run side by side at the end of this file.
const cases = [];
const test = (...one) => cases.push(one);
const lists = async (browser, vulkan = false, option = 'RAYSYNAPSE_VULKAN') => {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-staging-'));
  try {
    const made = await run('-S', project, '-B', folder, `-DBROWSER=${browser ? 'ON' : 'OFF'}`, `-D${option}=${vulkan ? 'ON' : 'OFF'}`);
    assert.equal(made.status, 0, made.stderr);
    return Object.fromEntries([...made.stdout.matchAll(/^-- (none|last|first|twice): (.*)$/gm)].map(([, name, files]) => [name, files.trim().split(' ')]));
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
};
const cameras = files => files.filter(f => /center-pages-ps/.test(f)).sort();

test('Only a game that stages ray shadows gets cameras that read rays', { skip: !cmake && 'needs CMake' }, async () => {
  const { none, last, first, twice } = await lists(false);
  assert(!none.some(f => f.includes('rays-')), 'a game without rays builds nothing more');
  const base = cameras(none);
  // Grid, baked light, the program for the sun alone and the plain one of a material.
  for (const name of ['physical', 'bare-physical', 'grid-physical', 'bare-grid-physical', 'baked-physical', 'lobes', 'grid-lobes', 'baked-lobes',
    'material-host', 'plain-material-host', 'grid-material-host', 'baked-material-host',
    // Those that keep the lobes of their material and those that look behind their surface.
    'material-kept-lobes', 'grid-material-kept-lobes', 'baked-material-kept-lobes', 'material-seeing', 'grid-material-seeing'])
    assert(base.includes(name + '-center-pages-ps.dxil'), name);
  const second = base.map(f => f.startsWith('bare-') ? f.replace('bare-', 'bare-rays-') : 'rays-' + f);
  const all = [...base, ...second].sort();
  for (const [name, files] of Object.entries({ last, first, twice })) {
    assert.deepEqual([...new Set(cameras(files))], all, name + ': one more for each camera with shadow pages, in any order of the calls');
    const made = files.filter(f => f.includes('rays-'));
    assert.equal(new Set(made).size, made.length, name + ' builds none twice');
    assert(files.includes('ray-first.dxil'), name);
  }
  assert(!last.some(f => /rays-.*scene-ps/.test(f)), 'rays need shadow pages');
  assert(last.includes('behind-depth-ps.dxil') && !last.includes('rays-behind-depth-ps.dxil'), 'a program that shades nothing has no second one');
});

test('Vulkan stages one ray mask reader per centre-page camera in every order', { skip: !cmake && 'needs CMake' }, async () => {
  for (const option of ['RAYSYNAPSE_VULKAN', 'RAYSYNAPSE_EXPERIMENTAL_VULKAN']) {
    const { none, last, first, twice } = await lists(false, true, option);
    assert(!none.some(f => f.includes('rays-')), option);
    const base = cameras(none);
    for (const name of ['physical', 'grid-physical', 'baked-physical', 'material-host', 'grid-material-host',
      'baked-material-host', 'lobes', 'material-kept-lobes-packed', 'material-seeing'])
      assert(base.includes(name + '-center-pages-ps.spv'), `${option} ${name}`);
    const readers = base.map(f => 'rays-' + f);
    for (const [name, files] of Object.entries({ last, first, twice })) {
      assert.deepEqual(files.filter(f => f.includes('rays-')).sort(), readers, `${option} ${name}`);
      assert(files.includes('ray-first.spv'), `${option} ${name}`);
    }
  }
});

test('A browser gets no such cameras', { skip: !cmake && 'needs CMake' }, async () => {
  const { none, last } = await lists(true);
  assert(none.length > 8);
  assert.deepEqual(last, none);
});

for (const ext of ['dxil', 'spv', 'wgsl']) {
  test(`A targeted ${ext} player rebuild retires obsolete material choices`, { skip: !cmake && 'needs CMake' }, async () => {
    const folder = mkdtempSync(join(tmpdir(), 'raysynapse-edit-'));
    const staged = ext === 'wgsl' ? join(folder, 'edit-shaders') : join(folder, 'player-Release/shaders');
    const source = join(folder, 'paint.slang'), header = join(folder, 'shared/color.slang');
    const step = async (...args) => {
      const made = await run(...args);
      assert.equal(made.status, 0, made.stdout + made.stderr);
    };
    const build = async (text, features) => {
      writeFileSync(header, text);
      if (features !== undefined) await step('-S', project, '-B', folder, '-DCMAKE_BUILD_TYPE=Release', `-DEDIT_MATERIAL=${ext}`,
        `-DFEATURES=${features}`, `-DBROWSER=${ext === 'wgsl'}`, `-DRAYSYNAPSE_VULKAN=${ext === 'spv'}`);
      await step('--build', folder, '--target', 'edit', '--config', 'Release');
      const files = readdirSync(staged).filter(name => name.includes('material-paint-')).sort();
      assert.deepEqual(files, readFileSync(join(folder, 'selected.txt'), 'utf8').split(/\r?\n/).sort());
      const has = suffix => files.includes('material-paint-' + suffix);
      const can = abilities(gather(source));
      assert.equal(has('scene-vs.' + ext), can.vertex);
      assert.equal(has('lobes-scene-ps.' + ext), can.lobes);
      assert.equal(has('behind.txt'), can.behind);
      assert.equal(has('pictures.txt'), Boolean(can.pictures));
      assert.equal(has(ext === 'dxil' ? 'cut-depth-ps.dxil' : 'solid.txt'), !can.discards && !can.behind);
      return files;
    };
    try {
      mkdirSync(join(folder, 'shared'));
      writeFileSync(source, '#include "shared/color.slang"\n');
      const vertex = '// raysynapse: lobes\nvoid materialVertex() {}';
      const moving = await build(vertex, 'VERTEX;LOBES');
      // Slang accepts repeated separators. Only the trailing // starts a comment.
      writeFileSync(source, '#include /* local */ "shared//color.slang" // discard; behind(); hostPicture0();\n');
      await build('behind(); hostPicture1();', '');
      // Only a nested include changes. The player build must discover it.
      await build('if (x < y /* behind(); */ && z > y) {}\n/* discard;\n hostPicture0(); */');
      assert.deepEqual(await build(vertex, 'VERTEX;LOBES'), moving);
    } finally {
      rmSync(folder, { recursive: true, force: true });
    }
  });
}

// A batch line can fail at 8192 characters even when CreateProcess accepts it.
test('The build copies very many programs in commands that Windows can run', { skip: !cmake && 'needs CMake' }, async () => {
  for (const browser of ['OFF', 'ON']) {
    const folder = mkdtempSync(join(tmpdir(), 'raysynapse-crowd-'));
    try {
      const made = await run('-S', project, '-B', folder, `-DBROWSER=${browser}`, '-DCOPY_CROWD=ON', '-DCMAKE_BUILD_TYPE=Release');
      assert.equal(made.status, 0, made.stderr);
      const build = await run('--build', folder, '--target', 'crowd', '--config', 'Release');
      assert.equal(build.status, 0, build.stdout + build.stderr);
      const staged = browser === 'ON' ? join(folder, 'crowd-shaders') : join(folder, 'crowd-Release', 'shaders');
      for (let n = 1; n <= 700; ++n)
        assert.equal(readFileSync(join(staged, `one-of-very-many-programs-of-a-game-${n}.dxil`), 'utf8'), String(n));
      // Of any generator: a Visual Studio project, build.ninja or a makefile.
      const lines = readdirSync(folder, { recursive: true, withFileTypes: true }).filter(f => f.isFile() && /\.(vcxproj|ninja|make|bat)$/.test(f.name))
        .flatMap(f => readFileSync(join(f.parentPath, f.name), 'utf8').split(/\r?\n| && /)).filter(line => line.includes('copy_if_different') && line.includes('very-many'));
      const copied = new Set(lines.flatMap(line => [...line.matchAll(/of-a-game-(\d+)\.dxil/g)].map(([, n]) => n)));
      assert.equal(copied.size, 700, `browser ${browser}: every program is copied`);
      // Multi-config generators can emit the same commands once per configuration.
      const count = n => lines.filter(line => line.includes(`of-a-game-${n}.dxil`)).length;
      assert.equal(count(1), count(3), 'overlapping groups copy the same source only once');
      assert.equal(count(2), 3 * count(3), 'preserve A, override B, then restore A');
      const longest = Math.max(...lines.map(line => line.length));
      assert(longest < 8192, `browser ${browser}: a batch command of ${longest} characters`);
    } finally {
      rmSync(folder, { recursive: true, force: true });
    }
  }
});

// CameraVariant of the engine writes the names that a pipeline loads. Its own line of parts is read here, so that their
// order has one place.
const header = readFileSync(new URL('../raysynapse/device/camera-names.hpp', import.meta.url), 'utf8');
const parts = /parts\{(.*)\};/.exec(header)[1].split(', ').map(part => /^(\w+)(?: \? "(.*)" : "")?$/.exec(part).slice(1));
const nameOf = values => parts.map(([part, text]) => {
  assert(part in values, `a new part of the name needs a place in this test: ${part}`);
  return text ? (values[part] ? text : '') : values[part];
}).join('');
const inAir = ['fog-inject', 'fog-pages-inject', 'fog-temporal', 'fog-integrate', 'fog-sky-ps', 'volume-light', 'volume-light-pages', 'volume-march',
  'volume-spark-ps', 'volume-spark-ps4', 'diffuse-seed', 'diffuse-wide', 'diffuse-field', 'diffuse-field-trace', 'diffuse-trace', 'ambient-occlusion-traced',
  'ambient-occlusion-traced4', 'ambient-occlusion-point-rays', 'ambient-occlusion-point-rays4',
  'ambient-occlusion-point-query', 'ambient-occlusion-point-query4'];
const configure = async (folder, ...options) => {
  const made = await run('-S', join(project, 'cameras'), '-B', folder, ...options);
  assert.equal(made.status, 0, made.stderr);
  return Object.fromEntries([...made.stdout.matchAll(/^-- (\w+): (\S+\.(?:dxil|wgsl) .*)$/gm)].map(([, name, files]) => [name, files.trim().split(' ')]));
};

// The files without which no hidden object is found, and those without which nothing draws from clusters: what the passes load,
// and the vertex programs, which raysynapse/device/tests/passes/scene-programs-tests.cpp compares with what a pipeline asks for.
// One that the build does not stage would switch Quality::occlusionCulling or Quality::virtualGeometry off in every game.
const passes = name => readFileSync(new URL(`../raysynapse/device/passes/${name}.hpp`, import.meta.url), 'utf8').replace(/\/\/.*/g, '');
const programs = (name, pattern) => [...passes(name).matchAll(pattern)].map(([, program]) => program);
const pyramid = programs('depth-pyramid', /"(depth-pyramid[\w-]*)"/g), hidden = [...pyramid, ...programs('hidden-objects', /"(hidden-[\w-]+)"/g)];
const picks = [...pyramid, ...programs('clusters', /\{"(cluster-[\w-]+)", "\w+", \w+\}/g)];
assert.deepEqual([pyramid.length, hidden.length, picks.length], [3, 6, 13], 'the farthest depth, the hidden objects and the clusters');
const clusterFiles = (backend, baked) => [...picks, 'cluster-page-vs', `${baked}cluster-scene-vs`, ...(backend === 'D3D12' ? [`${baked}cluster-layer-vs`] : [])];

// The SDK fixture touches the producer's selected files without compiling.
// Compare the actual final list, including the browser packer's inputs.
for (const [backend, ext, options] of [
  ['D3D12', 'dxil', ['-DRAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE=ON']],
  ['Vulkan', 'spv', ['-DRAYSYNAPSE_VULKAN=ON']],
  ['WebGPU', 'wgsl', ['-DBROWSER=ON']],
]) {
  test(`${backend} matches weather upscaling after SDK relocation and repair`, { skip: !cmake && 'needs CMake' }, async () => {
    const folder = mkdtempSync(join(tmpdir(), 'raysynapse-upscale-staging-'));
    const source = join(folder, 'source'), installed = join(folder, 'installed'), sdk = join(folder, 'moved');
    const web = backend === 'WebGPU';
    const generate = async (dir, missing) => {
      const made = await run('-S', join(project, 'cameras'), '-B', dir, '-DUPSCALE_PROBE=ON', ...options,
        ...(dir === installed ? [`-DPACKAGE=${sdk}`] : []));
      if (missing) {
        assert.notEqual(made.status, 0, 'a missing installed camera must fail during staging');
        assert.match(made.stderr, /Missing installed UPSCALE_BLEND shader/);
        assert.ok(made.stderr.includes(missing), made.stderr);
      } else assert.equal(made.status, 0, made.stderr);
    };
    const files = (dir, list) => readFileSync(join(dir, list), 'utf8').trim().split(/\r?\n/)
      .filter(path => path.endsWith('.' + ext));
    const cameras = dir => files(dir, web ? 'probe-upscaling/programs.txt' : 'selected.txt')
      .filter(path => basename(path).startsWith('upscale-camera-'));
    try {
      await generate(source);
      renameSync(join(source, 'package'), sdk);
      await generate(installed);
      const input = (web ? '' : 'weather-') + 'physical-center-pages-ps.' + ext;
      const plain = 'upscale-camera-' + input, blend = 'upscale-camera-blend-' + input;
      const expected = cameras(source).map(path => basename(path));
      for (const name of [plain, blend]) assert.equal(expected.filter(file => file === name).length, 1, name);
      const check = () => {
        for (const list of web ? ['selected.txt', 'probe-upscaling/programs.txt'] : ['selected.txt']) {
          const names = dir => files(dir, list).map(path => basename(path));
          assert.deepEqual(names(installed), names(source), list);
        }
        const selected = cameras(installed);
        for (const path of selected) {
          assert.ok(existsSync(path), path);
          assert.equal(relative(join(sdk, 'programs'), path), web ? join('air', basename(path)) : basename(path));
        }
      };
      check();
      for (const dir of [source, installed]) {
        const staged = list => files(dir, list).map(path => basename(path, '.' + ext)), alone = clusterFiles(backend, '');
        assert.deepEqual(staged('virtual_geometry.txt').sort(), alone.sort(), 'raysynapse_stage_virtual_geometry stages what clusters need, and no more');
        assert.deepEqual(staged('occlusion_culling.txt').sort(), hidden.toSorted(), 'raysynapse_stage_occlusion_culling stages what the hidden objects need, and no more');
        const baked = staged('baked_light.txt');
        assert.deepEqual([...alone, ...clusterFiles(backend, 'baked-')].filter(name => !baked.includes(name)), [], 'clusters with baked light');
      }
      if (backend === 'D3D12') {
        const front = 'points-grid-physical-occlusion-center-pages-ps.dxil';
        for (const dir of [source, installed]) assert.ok(files(dir, 'grid.txt').some(path => basename(path) === front), front);
      }
      const file = join(sdk, 'programs', web ? 'air' : '', blend);
      renameSync(file, file + '.held');
      try {
        await generate(installed, blend);
      } finally {
        renameSync(file + '.held', file);
      }
      await generate(installed);
      check();
    } finally {
      rmSync(folder, { recursive: true, force: true });
    }
  });
}

// The string literals that a backend can build a program name from. Upscaling packers list files and load none.
const literals = (backend, ext) => {
  const device = new URL('../raysynapse/device/', import.meta.url), found = new Set();
  for (const file of readdirSync(device, { recursive: true }).map(name => name.replaceAll('\\', '/'))) {
    const top = file.split('/')[0];
    if (!/\.(cpp|hpp|mjs)$/.test(file) || /tests?\b/.test(file) || top.startsWith('pack-') ||
      (['d3d12', 'vulkan', 'webgpu'].includes(top) && top !== backend)) continue;
    for (const [, , text] of readFileSync(new URL(file, device), 'utf8').replace(/^\s*\/\/.*$/gm, '').matchAll(/(["'`])((?:(?!\1)[^\\\n]|\\.)*)\1/g))
      if (/^[\w-]+$/.test(text) || (text.endsWith('.' + ext) && /^[\w-]*\.\w+$/.test(text))) found.add(text.replace('.' + ext, ''));
  }
  return found.add('1').add('4'); // Sample counts are written as numbers.
};
const spells = (parts, name) => {
  const reached = [true];
  for (let end = 1; end <= name.length; ++end)
    reached[end] = reached.some((ok, start) => ok && start < end && parts.has(name.slice(start, end)));
  return reached[name.length];
};

// A program that no loader can name still costs every build and every game its bytes.
for (const [backend, ext, options] of [
  ['d3d12', 'dxil', ['-DRAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE=ON', '-DRAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE=ON']],
  ['vulkan', 'spv', ['-DRAYSYNAPSE_VULKAN=ON']],
  ['webgpu', 'wgsl', ['-DBROWSER=ON']],
]) {
  test(`${backend} can load every stock program that the build makes, and the build makes every one it names`, { skip: !cmake && 'needs CMake' }, async () => {
    const folder = mkdtempSync(join(tmpdir(), `raysynapse-programs-${backend}-`));
    try {
      const listed = await run('-S', join(project, 'cameras'), '-B', folder, '-DUPSCALE_PROBE=ON', ...options);
      assert.equal(listed.status, 0, listed.stderr);
      const made = new Set(readdirSync(join(folder, 'package/programs'), { recursive: true })
        .filter(file => file.endsWith('.' + ext)).map(file => basename(file, '.' + ext)));
      assert(made.size > 400, `${made.size} programs`);
      const parts = literals(backend, ext);
      assert.deepEqual([...made].filter(name => !spells(parts, name)).sort(), [], 'built, staged and never loaded');
      // A game compiles its own resolve and field. Only Direct3D 12 copies the motion into an image of another size.
      const named = [...parts].filter(name => /^[a-z][\w-]*-(ps|vs)$/.test(name) && !/^(custom-resolve|field-resolve)4?-ps$/.test(name) &&
        (backend === 'd3d12' || !/^lobes-motion(-ms)?-ps$/.test(name)));
      assert(named.length > 20, `${named.length} names`);
      assert.deepEqual(named.filter(name => ![...made].some(program => program.endsWith(name))).sort(), [], 'loaded and never built');
      if (backend === 'webgpu') { // The packer and the player each name the programs that every upscaling group holds.
        const recipes = [...made].filter(name => /^(fsr31|upscale)-(?!camera-)/.test(name)).map(name => name + '.wgsl').sort();
        const player = readFileSync(new URL('../raysynapse/device/webgpu/upscale-load.cpp', import.meta.url), 'utf8');
        const [list] = /const passes = [^]*?const core = new Set[^]*?\]\);/.exec(player);
        assert.deepEqual([...core].sort(), recipes, 'the packer asks for what the build makes');
        assert.deepEqual([...runInNewContext(`${list} [...core]`)].sort(), recipes, 'the player asks for what the build makes');
      }
    } finally {
      rmSync(folder, { recursive: true, force: true });
    }
  });
}

test('Atmosphere linear output resolves stage only when both output and atmosphere are staged, in any order', { skip: !cmake && 'needs CMake' }, async () => {
  const physical = ['output-meter', 'output-adapt', 'output-vs', 'output-ps',
    'physical-linear-resolve-ps', 'physical-linear-resolve4-ps', 'physical-temporal-linear-resolve-ps', 'physical-temporal-linear-resolve4-ps'];
  const atmosphere = ['atmosphere-linear-resolve-ps', 'atmosphere-linear-resolve4-ps',
    'atmosphere-temporal-linear-resolve-ps', 'atmosphere-temporal-linear-resolve4-ps'];
  const check = async (label, ext, extra) => {
    const folder = mkdtempSync(join(tmpdir(), `raysynapse-output-${label}-`));
    try {
      const source = await configure(join(folder, 'source'), ...extra);
      const installed = await configure(join(folder, 'installed'), ...extra, `-DPACKAGE=${join(folder, 'source', 'package')}`);
      const wantPhysical = physical.map(name => name + ext);
      const wantAtmosphere = atmosphere.map(name => name + ext);
      for (const [where, lists] of Object.entries({ source, installed })) {
        const countOf = (list, file) => list.filter(item => item === file).length;
        for (const file of wantPhysical) {
          assert.equal(countOf(lists.output_only, file), 1, `${label}/${where} output_only missing ${file}`);
          assert.equal(countOf(lists.atmo_only, file), 0, `${label}/${where} atmo_only unexpected ${file}`);
        }
        for (const file of wantAtmosphere) {
          assert.equal(countOf(lists.output_only, file), 0, `${label}/${where} output_only must not stage ${file}`);
          assert.equal(countOf(lists.atmo_only, file), 0, `${label}/${where} atmo_only must not stage ${file}`);
        }
        for (const name of ['output_atmo', 'atmo_output', 'output_later_atmo', 'atmo_later_output', 'output_repeated']) {
          for (const file of [...wantPhysical, ...wantAtmosphere])
            assert.equal(countOf(lists[name], file), 1, `${label}/${where} ${name}: expected one ${file}`);
        }
      }
    } finally {
      rmSync(folder, { recursive: true, force: true });
    }
  };
  await Promise.all([check('windows', '.dxil', []), check('browser', '.wgsl', ['-DBROWSER=ON'])]);
});

test('On Windows the build makes each camera that a pipeline can ask for, and no other', { skip: !cmake && 'needs CMake' }, async () => {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-cameras-'));
  try {
    const source = await configure(join(folder, 'source'));
    const installed = await configure(join(folder, 'installed'), `-DPACKAGE=${join(folder, 'source', 'package')}`);
    // The producer records companions. A damaged installed package cannot
    // silently turn a frame with only sun shadows into a missing program.
    const sdk = join(folder, 'source', 'package');
    const bare = join(sdk, 'programs', 'bare-grid-physical-center-pages-ps.dxil');
    renameSync(bare, bare + '.held');
    try {
      const damaged = await run('-S', join(project, 'cameras'), '-B', join(folder, 'installed'), `-DPACKAGE=${sdk}`);
      assert.notEqual(damaged.status, 0);
      assert.match(damaged.stderr, /Missing installed GRID shader/);
      assert.match(damaged.stderr, /bare-grid-physical-center-pages-ps\.dxil/);
    } finally {
      renameSync(bare + '.held', bare);
    }
    assert.deepEqual(await configure(join(folder, 'installed'), `-DPACKAGE=${sdk}`), installed);
    // Programs that light a surface or record one, not those of shadows and depth.
    const shown = files => files.filter(f => /(scene|pages|joint|surface)-ps\.dxil$/.test(f)).sort();
    const camera = /^((?:bare-)?)((?:grid-|baked-|plain-)?)((?:physical|atmosphere|lobes|material|surface)-.*ps)\.dxil$/;
    for (const [where, lists] of Object.entries({ source, installed })) {
      const base = shown(lists.plain).map(file => {
        const [, bare, light, pass] = camera.exec(file) ?? assert.fail(`${file}: a game without a sky and without rays has none of theirs`);
        assert.equal(nameOf({ air: '', bare: !!bare, rays: false, light, pass }), file.slice(0, -5), 'the build and the engine order the parts alike');
        return { bare: !!bare, light, pass };
      });
      assert(base.length > 80, `${where}: ${base.length} cameras`);
      base.others = new Set(lists.plain.filter(f => !f.startsWith('reflect-'))); // The weather brings a trace of its own for wet ground.
      const wanted = (airs, rays) => airs.flatMap(air => (rays ? [false, true] : [false]).flatMap(traced => base
        // An open sky refuses the older atmosphere. Rays need shadow pages as the camera sees them, and shade no record.
        .filter(({ pass }) => !(air && pass.startsWith('atmosphere-')) && (!traced || /(center|compact|hard)-pages-ps$/.test(pass)))
        .map(one => nameOf({ ...one, air, rays: traced }) + '.dxil'))).sort();
      const every = ['', 'sky-', 'weather-'];
      for (const [name, list] of Object.entries({
        plain: wanted([''], false), rays: wanted([''], true), sky: wanted(['', 'sky-'], false), weather: wanted(['', 'weather-'], false),
        both: wanted(every, false), rays_last: wanted(every, true), rays_first: wanted(every, true), between: wanted(every, true), repeated: wanted(every, true), later: wanted(every, true),
      })) {
        const made = shown(lists[name]);
        assert.deepEqual([...new Set(made)], list, `${where}, ${name}`);
        const own = made.filter(f => /^(sky|weather)-|rays-/.test(f));
        assert.equal(new Set(own).size, own.length, `${where}, ${name}: none twice`);
        // Fog, fire and the light that bounces stand in the same air. The engine loads these names with the prefix of a camera.
        for (const air of ['sky-', 'weather-']) {
          const others = [...new Set(lists[name].filter(f => f.startsWith(air) && f.endsWith('.dxil') && !made.includes(f) && base.others.has(f.slice(air.length))))].sort();
          assert.deepEqual(others, list.some(f => f.startsWith(air)) ? inAir.map(f => `${air}${f}.dxil`).sort() : [], `${where}, ${name}: what stands in the air`);
        }
      }
    }
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

// A browser downloads one text for each program. A game with a sky or with weather gets the one that knows both, under the same name.
test('In a browser the build replaces a program by the one that knows the sky, and only for a game that has one', { skip: !cmake && 'needs CMake' }, async () => {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-browser-'));
  try {
    const source = await configure(join(folder, 'source'), '-DBROWSER=ON');
    const installed = await configure(join(folder, 'installed'), '-DBROWSER=ON', `-DPACKAGE=${join(folder, 'source', 'package')}`);
    for (const [where, lists] of Object.entries({ source, installed })) {
      // Files are copied in this order into one folder, so the last one of a name stays.
      const kept = files => Object.fromEntries(files.map(file => [file.replace('air/', ''), file]));
      const plain = kept(lists.plain), names = Object.keys(plain).sort();
      assert.deepEqual(names.filter(f => /ambient-occlusion-point-query/.test(f)), [], `${where}: WebGPU stages software contact only`);
      assert.deepEqual(Object.values(plain).filter(f => f.startsWith('air/')), [], `${where}: a game without a sky gets no text of one`);
      assert.deepEqual(kept(lists.rays), plain, `${where}: rays bring nothing`);
      // Cameras that light a surface, light that bounces there, and the fog, fire and smoke that stand in the same air.
      const lit = names.filter(f => (/(scene|pages|joint)-ps\.wgsl$/.test(f) && !/atmosphere-/.test(f)) ||
        /^(ambient-occlusion-(point-rays|traced)4?|diffuse-(field|seed|wide)|fog-(inject|integrate|pages-inject|sky-ps|temporal)|volume-(light|light-pages|march|spark-ps4?))\.wgsl$/.test(f));
      assert(lit.length > 50, `${where}: ${lit.length} programs`);
      for (const name of ['sky', 'weather', 'both', 'first', 'between', 'later']) {
        const files = kept(lists[name]), missing = names.filter(f => !(f in files)), air = Object.keys(files).filter(f => files[f].startsWith('air/')).sort();
        assert.deepEqual(missing, [], `${where}, ${name}: nothing is lost`);
        assert.deepEqual(air.filter(f => !(f in plain)), [], `${where}, ${name}: each replaces a plain one`);
        assert.deepEqual(air, lit, `${where}, ${name}`);
      }
    }
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

// The npm package has its programs in groups, and a page loads those that src/shaders.ts names for its settings. One that is
// built and not named is a missing program in some game.
test('TypeScript names every group of programs that the npm package builds', { skip: !cmake && 'needs CMake' }, async () => {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-npm-'));
  try {
    const made = await run('-S', join(project, 'cameras'), '-B', folder, '-DBROWSER=ON', '-DNPM=ON');
    assert.equal(made.status, 0, made.stderr);
    const built = [.../^-- npm: (.*)$/m.exec(made.stdout)[1].split(' '), ...Object.keys(ofBase)].sort(); // The packer cuts the last ones out of base.
    const named = [...readFileSync(new URL('../packages/raysynapse/src/shaders.ts', import.meta.url), 'utf8').matchAll(/'\.\/shaders\/([\w-]+)\.json'/g)].map(([, name]) => name).sort();
    assert(built.includes('air-grid-base') && built.length > 40, `it lists ${built.length} groups`);
    assert.deepEqual(named, built);
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

test('The check of the installed package asks for every stock effect', () => {
  const read = file => readFileSync(new URL('../raysynapse/device/' + file, import.meta.url), 'utf8');
  const asked = read('tests/installed/CMakeLists.txt');
  // Of these the game writes the shader itself, so the package has no program.
  const own = ['shaders', 'resolve', 'field', 'field_graph', 'field_program'];
  const effects = [...read('stage.cmake').matchAll(/^function\(raysynapse_stage_(\w+)/gm)].map(([, name]) => name);
  assert(effects.length > 30);
  assert.deepEqual(effects.filter(name => !own.includes(name) && !new RegExp(`^[ \\t]*raysynapse_stage_${name}\\(`, 'm').test(asked)), []);
});

test('The check of the installed package finds a wrong program in a browser, plain or for the weather', { skip: !cmake && 'needs CMake' }, async () => {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-installed-')).replaceAll('\\', '/');
  const consumer = fileURLToPath(new URL('../raysynapse/device/tests/installed', import.meta.url));
  const list = file => readFileSync(join(folder, file), 'utf8').split(/\r?\n/).filter(Boolean);
  try {
    // A package whose programs hold their own path, and the staging calls of the consumer. Nothing is compiled.
    await configure(join(folder, 'source'), '-DBROWSER=ON');
    const sdk = folder + '/sdk/raysynapse/device', stock = sdk + '/programs', staged = folder + '/staged';
    mkdirSync(folder + '/sdk/raysynapse', { recursive: true });
    renameSync(join(folder, 'source', 'package'), sdk);
    cpSync(new URL('../raysynapse/device/shaders', import.meta.url), sdk + '/shaders', { recursive: true });
    const inside = readdirSync(stock, { recursive: true }).map(name => name.replaceAll('\\', '/')).filter(name => name.endsWith('.wgsl'));
    for (const name of inside) writeFileSync(join(stock, name), name);
    writeFileSync(folder + '/sdk/RaySynapseConfig.cmake', `set(RaySynapse_DATA_DIR "${folder}/sdk")\nset(EMSCRIPTEN 1)\nunset(WIN32)
add_library(RaySynapse::device INTERFACE IMPORTED)\ninclude("${sdk}/stock.cmake")\n`);
    const set = await run('-S', consumer, '-B', join(folder, 'consumer'), `-DRaySynapse_DIR=${folder}/sdk`,
      `-DSLANGC=${process.execPath}`, `-DRAYSYNAPSE_NODE=${process.execPath}`);
    assert.equal(set.status, 0, set.stderr);
    // As the build copies them: the plain programs first, then the variants under the same names.
    const variants = list('consumer/variants.txt'), script = readFileSync(join(consumer, 'check.cmake'), 'utf8');
    mkdirSync(staged);
    for (const [, names] of script.matchAll(/foreach\(name IN ITEMS ([^)]*)\)/g))
      for (const name of names.split(/\s+/).filter(name => /^(grid-)?(material|physical|atmosphere|diffuse)-/.test(name))) writeFileSync(join(staged, name + '.wgsl'), name);
    const plain = inside.filter(name => !name.includes('/') && !/^(fsr31|upscale)-/.test(name));
    for (const name of plain) writeFileSync(join(staged, name), name);
    const taken = variants.filter(path => path.startsWith(stock + '/')).map(path => basename(path));
    for (const name of taken) writeFileSync(join(staged, name), 'air/' + name);
    assert(taken.length > 60 && plain.length > taken.length + 200, `${taken.length} variants and ${plain.length} programs`);
    const cameras = /set\(cameras ([^)]*)\)/.exec(script)[1].split(/\s+/).map(name => name + '.wgsl');
    const packed = [...inside.filter(name => /^(fsr31|upscale)-/.test(name)), ...cameras];
    writeFileSync(join(folder, 'shaders.json'), JSON.stringify(Object.fromEntries(packed.map(name => [name, '']))));
    const check = async (chosen = 'consumer/variants.txt') => {
      const made = await run(`-Dstock=${stock}`, `-Dstaged=${staged}`, `-Dvariants=${folder}/${chosen}`,
        `-Dupscaling=${folder}/shaders.json`, '-Dformat=wgsl', '-P', join(consumer, 'check.cmake'));
      return made.status === 0 ? 'passed' : made.stderr.replace(/\s+/g, ' ');
    };
    assert.equal(await check(), 'passed');
    const kept = plain.find(name => !taken.includes(name));
    for (const [name, wrong, source] of [[kept, 'another byte', kept], [taken[0], 'another byte', 'air/' + taken[0]], [taken[0], taken[0], 'air/' + taken[0]]]) {
      const right = readFileSync(join(staged, name));
      writeFileSync(join(staged, name), wrong);
      const said = await check();
      assert(said.includes(`Staged program differs from package: ${stock}/${source}`), `${name}: ${said}`);
      writeFileSync(join(staged, name), right);
    }
    writeFileSync(join(folder, 'fewer.txt'), variants.filter(path => basename(path) !== taken[0]).join('\n'));
    assert((await check('fewer.txt')).includes('The staging chose no variant for sky and weather: ' + taken[0]));
    assert.equal(await check(), 'passed');
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

describe('The files that a build stages', { concurrency: Math.min(8, availableParallelism()) }, () => {
  for (const one of cases) it(...one);
});
