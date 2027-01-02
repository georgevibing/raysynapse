// Shader programs get short private names before they are packed. They must stay the same programs.
import assert from 'node:assert/strict';
import test from 'node:test';
import { spawnSync } from 'node:child_process';
import { cutProgram, declarations, linesOf, packGroup, packPrograms, parts, rename, sameAfterPacking, sameProgram, shortNames, squeeze, tidy, unpackGroup } from './pack-shaders.mjs';
import { copyFileSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { stripTypeScriptTypes } from 'node:module';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { gzipSync } from 'node:zlib';

async function shaderFixture(t) {
  const project = mkdtempSync(join(tmpdir(), 'shader cache '));
  t.after(() => rmSync(project, { recursive: true, force: true }));
  const cli = join(project, 'cli'), kit = join(cli, 'slang'), cache = join(project, 'node_modules/.cache/raysynapse/shaders');
  const file = join(project, 'tint.slang'), header = join(project, 'color.slang');
  for (const dir of [kit, cache, join(project, 'dist/shaders')]) mkdirSync(dir, { recursive: true });
  for (const name of ['shaders.mjs', 'browser.mjs']) copyFileSync(join(import.meta.dirname, 'cli', name), join(cli, name));
  copyFileSync(join(import.meta.dirname, 'pack-shaders.mjs'), join(kit, 'pack-shaders.mjs'));
  copyFileSync(join(import.meta.dirname, '../../raysynapse/device/plain-loops.mjs'), join(kit, 'plain-loops.mjs'));
  writeFileSync(join(project, 'dist/shaders/base.json'), '{}');
  writeFileSync(join(kit, 'names.json'), '{}');
  writeFileSync(join(kit, 'about.json'), '{"version":"1","id":"fixture"}');
  const recipe = stage => writeFileSync(join(kit, 'recipes.txt'), `|material-own-scene-ps.wgsl|driver.mjs|psScene|${stage}|-target wgsl -I <own>\n`);
  recipe('fragment');
  // Follow the same host-material wrapper and literal includes as Slang.
  // Simulate an editor changing the original, never the compiler's input path.
  writeFileSync(join(kit, 'toolchain.mjs'), 'export const fetchSlang = () => process.execPath;');
  writeFileSync(join(kit, 'driver.mjs'), String.raw`
    import { appendFileSync, existsSync, readFileSync, writeFileSync } from 'node:fs';
    import { dirname, join, resolve } from 'node:path';
    const read = file => readFileSync(file, 'utf8');
    function source(file) {
      const text = read(file);
      const include = text.match(/^#include ["<]([^">]+)[">]/m);
      return include ? source(resolve(dirname(file), include[1])) : { text, file };
    }
    const edit = existsSync('edit') && read('edit');
    if (edit !== false) writeFileSync('../../color.slang', '0.5');
    const { text, file } = source(join(process.argv.at(-3), 'host-material.slang'));
    if (edit === 'restore') writeFileSync('../../color.slang', '0.25');
    appendFileSync('calls', text === 'broken' ? '!' : 'x');
    if (text === 'broken') {
      console.error('error: missing colour\n --> ' + file + ':7:3\n');
      process.exit(1);
    }
    if (process.argv.includes('vertex')) throw Error('wrong stage');
    writeFileSync(process.argv.at(-1), '@fragment fn psScene() -> @location(0) vec4<f32> { return vec4<f32>(' +
      text + '); }');
  `);
  const { compile, refresh } = await import(pathToFileURL(join(cli, 'shaders.mjs')).href);
  const build = (...more) => compile([{ file, name: 'tint' }, ...more], { project });
  const calls = () => readFileSync(join(kit, 'calls'), 'utf8');
  writeFileSync(file, '#include "color.slang"\n');
  writeFileSync(header, '0.25');
  return { build, refresh: () => refresh(project), calls, recipe, kit, cache, file, header, project };
}

test('one broken shader preserves successful programs for retries and reports the original path', async t => {
  const { build, calls, cache, project } = await shaderFixture(t);
  const file = join(project, 'other.slang'), other = { file, name: 'other' };
  writeFileSync(file, 'broken');
  for (let i = 0; i < 2; ++i) await assert.rejects(build(other), /other\.slang:7:3: missing colour/);
  assert.equal([...calls()].sort().join(''), '!!x');
  assert.equal(readdirSync(cache).length, 1);
  writeFileSync(file, '0.75');
  const restored = await build(other);
  assert.equal(restored.shaders.length, 2);
  assert.deepEqual(await build(other), restored);
  assert.equal(calls().length, 4);
});

test('a double slash inside a shader include is part of the path', async t => {
  const { gather } = await import('./cli/shaders.mjs');
  const { project, file, header } = await shaderFixture(t);
  const local = join(project, 'sub', 'entry.slang');
  mkdirSync(join(project, 'sub'));
  writeFileSync(local, '#include <..//color.slang>\n');
  for (const prefix of ['', project.replaceAll('\\', '/') + '/']) {
    writeFileSync(file, '/* #include "skip" */\n#include /* comment */ "' + prefix + 'sub//entry.slang" // ignore\n');
    const result = gather(file);
    assert.deepEqual(result.files, [file, local, header]);
    assert.equal(result.strange, false);
  }
});

test('capture local modules, their implementations and named include paths once', async t => {
  const { gather } = await import('./cli/shaders.mjs');
  const { project, file, header } = await shaderFixture(t);
  const nested = join(project, 'nested'), palette = join(nested, 'palette.slang'), tone = join(nested, 'tone.slang');
  mkdirSync(nested);
  writeFileSync(palette, 'module palette;\n__include tone;');
  writeFileSync(tone, 'implementing palette;');
  for (const module of ['nested.palette', '"nested/palette.slang"']) {
    writeFileSync(file, '// import skipped;\nimport ' + module + ';\n#define EXTRA "color.slang"\n#include EXTRA\n#include EXTRA');
    const source = gather(file);
    assert.deepEqual(source.files, [file, palette, header, tone]);
    assert.equal(source.dynamic, false);
  }
  writeFileSync(file, '#define EXTRA "first"\n#undef EXTRA\n#define EXTRA "color.slang"\n#include EXTRA');
  assert.equal(gather(file).dynamic, true);
  const config = join(project, 'config.slang');
  writeFileSync(file, '#include "config.slang"\n#ifndef EXTRA\n#define EXTRA "color.slang"\n#endif\n#include EXTRA');
  writeFileSync(config, '#define SOMETHING_ELSE 1');
  assert.equal(gather(file).dynamic, false);
  for (const directive of ['#define EXTRA "warm.slang"', '#undef EXTRA']) {
    writeFileSync(config, directive);
    assert.equal(gather(file).dynamic, true);
  }
});

test('Slang resolves snapshot imports and named includes, and computed paths never reuse old output', async t => {
  const compiler = process.env.SLANGC || 'slangc';
  if (!process.env.SLANGC && spawnSync(compiler, ['-version']).error?.code === 'ENOENT')
    return t.skip('Set SLANGC to run the real package compiler');
  const { project, kit, file, header, cache, build, refresh } = await shaderFixture(t);
  writeFileSync(join(kit, 'toolchain.mjs'), 'export const fetchSlang = () => ' + JSON.stringify(compiler) + ';');
  writeFileSync(join(kit, 'recipes.txt'), 'discards|material-own-scene-ps.wgsl|test.slang|psScene|fragment|-target wgsl -I <own>\n');
  writeFileSync(join(kit, 'test.slang'), '#include "host-material.slang"\nfloat4 psScene(): SV_Target { return float4(materialColor(), 1); }\n');
  writeFileSync(join(project, 'palette.slang'), 'module palette;\n__include tone;\n');
  const tone = join(project, 'tone.slang');
  writeFileSync(tone, 'implementing palette;\npublic float tint() { return 0.25; }');
  writeFileSync(header, 'float extra() { return 0.5; }');
  const surface = 'void materialSurface() {}\nfloat3 materialColor() { return float3(tint(), extra(), 1); }';
  const layer = 'import palette;\n#define EXTRA "color.slang"\n';
  writeFileSync(file, layer + '#include /* via a macro */ EXTRA\n' + surface);
  const first = await build();
  assert.deepEqual(await build(), first);
  writeFileSync(tone, 'implementing palette;\npublic float tint() { return 0.75; }');
  const next = await build();
  assert.notEqual(next.text, first.text);
  writeFileSync(header, 'float extra() { return missingName; }');
  await assert.rejects(build(), /color\.slang:1:\d+/);
  assert.equal(readdirSync(cache).length, 2);
  writeFileSync(header, 'float extra() { return 0.5; }');
  assert.deepEqual(await build(), next);

  writeFileSync(file, layer + '#define PICK EXTRA\n#include PICK\n' + surface);
  const current = await build(), pack = join(project, 'public', 'shaders.json');
  mkdirSync(join(project, 'public'));
  writeFileSync(pack, JSON.stringify({ ...current, from: ['tint.slang'] }));
  writeFileSync(header, 'float extra() { return 0.125; }');
  assert.match(await refresh(), /1 surface shader/);
  assert.notEqual(JSON.parse(readFileSync(pack)).text, current.text);
  assert.equal(readdirSync(cache).length, 2);

  writeFileSync(join(project, 'config.slang'), '#define EXTRA "warm.slang"\n');
  writeFileSync(file, 'import palette;\n#include "config.slang"\n#ifndef EXTRA\n#define EXTRA "color.slang"\n#endif\n#include EXTRA\n' + surface);
  const warm = join(project, 'warm.slang');
  writeFileSync(warm, 'float extra() { return 0.25; }');
  const configured = await build();
  writeFileSync(warm, 'float extra() { return 0.75; }');
  assert.notEqual((await build()).text, configured.text);
  assert.equal(readdirSync(cache).length, 2);
});

test('an include edited and restored during compilation cannot poison the original cache key', async t => {
  const { build, calls, cache, kit, file, project } = await shaderFixture(t);
  const nested = join(project, 'nested', 'entry.slang');
  mkdirSync(join(project, 'nested'));
  writeFileSync(file, '#include "' + nested.replaceAll('\\', '/') + '"\n');
  writeFileSync(nested, '#include "../color.slang"\n');
  writeFileSync(join(kit, 'edit'), 'restore');
  const first = await build();
  const [entry] = readdirSync(cache);
  assert.match(readFileSync(join(cache, entry), 'utf8'), /0\.25/);
  rmSync(join(kit, 'edit'));
  assert.deepEqual(await build(), first);
  assert.equal(calls(), 'x');
});

test('refresh skips an unchanged pack and keeps the previous pack after a rejected edit', async t => {
  const { build, refresh, calls, project, file, header } = await shaderFixture(t);
  mkdirSync(join(project, 'public'));
  const pack = join(project, 'public', 'shaders.json');
  writeFileSync(file, '#include "color.slang"\nvoid materialSurface() {}\nfloat3 materialColor() {}');
  const good = JSON.stringify({ ...await build(), from: ['tint.slang'] });
  writeFileSync(pack, good);
  assert.equal(await refresh(), null);
  writeFileSync(header, 'broken');
  await assert.rejects(refresh(), /color\.slang:7:3: missing colour/);
  assert.equal(readFileSync(pack, 'utf8'), good);
  writeFileSync(header, '0.75');
  assert.match(await refresh(), /1 surface shader/);
  assert.notEqual(readFileSync(pack, 'utf8'), good);
  assert.equal(await refresh(), null);
  assert.equal(calls(), 'x!x');
});

test('a lasting edit prevents publication but only the changed shader needs a retry', async t => {
  const { build, calls, cache, kit, project } = await shaderFixture(t);
  const other = { file: join(project, 'other.slang'), name: 'other' };
  writeFileSync(other.file, '0.75');
  writeFileSync(join(kit, 'edit'), '');
  await assert.rejects(build(other), /changed during compilation/);
  const entries = readdirSync(cache);
  assert.equal(entries.length, 1);
  assert.match(readFileSync(join(cache, entries[0]), 'utf8'), /0\.75/);
  rmSync(join(kit, 'edit'));
  const next = await build(other);
  assert.deepEqual(await build(other), next);
  assert.equal(calls().length, 3);
});

test('the shader cache refuses a moving include and recovers from interrupted cache writes', async t => {
  const { build, calls: count, cache, kit, header, recipe } = await shaderFixture(t);
  const calls = () => count().length;
  writeFileSync(join(kit, 'edit'), '');
  await assert.rejects(build(), /changed during compilation/);
  assert.deepEqual(readdirSync(cache), []);
  rmSync(join(kit, 'edit'));
  writeFileSync(header, '0.25');
  const good = await build();
  assert.equal(calls(), 2);
  assert.deepEqual(await build(), good);
  assert.equal(calls(), 2);
  const [entry] = readdirSync(cache);
  for (const invalid of ['[', '[]', '[3]']) {
    writeFileSync(join(cache, entry), invalid);
    assert.deepEqual(await build(), good);
  }
  assert.equal(calls(), 5);
  recipe('vertex');
  await assert.rejects(build(), /wrong stage/);
  recipe('fragment');
  assert.deepEqual(await build(), good);
  assert.equal(calls(), 6);
});

const program = (n) => `struct Light_0
{
    @align(16) colour_0 : vec4<f32>,
};
@binding(0) @group(0) var<uniform> light_0 : Light_0;

fn shade_0( colour_${n} : vec3<f32>,  s_${n + 1} : ptr<function, vec3<f32>>) -> vec3<f32>
{
    var _S${n + 2} : vec3<f32> = colour_${n} * light_0.colour_0.xyz;
    for(var i_${n} : i32 = i32(0);; )
    {
        if(i_${n} >= i32(3)) { break; }
        (*s_${n + 1}).x = _S${n + 2}.x + 1.5e-3f;
        i_${n} = i_${n} + i32(1);
    }

    return _S${n + 2};
}
@fragment
fn main(@location(0) uv_${n} : vec2<f32>) -> @location(0) vec4<f32>
{
    let _S${n + 9} = vec3<f32>(uv_${n}, 1.0f);
    return vec4<f32>(_S${n + 9}, 1.0f);
}
`;

test('private names no longer depend on the program around a function', () => {
  assert.notEqual(program(3), program(40));
  assert.equal(tidy(program(3)), tidy(program(40)));
  assert.equal(tidy(tidy(program(3))), tidy(tidy(program(40))));
  const text = tidy(program(3));
  assert.match(text, /light_0\.colour_0\.xyz/, 'members and shared names stay');
  assert.match(text, /fn main\(@location\(0\) uvq0 : vec2<f32>\)/);
  assert.ok(sameProgram(program(3), text));
});

test('a program that means something else is noticed', () => {
  const text = tidy(program(3));
  for (const [from, to] of [['1.5e-3f', '1.5e-4f'], ['return _Sq0', 'return colourq0'], ['.xyz', '.zyx'], ['light_0.colour_0', 'light_1.colour_0'], ['iq0 = iq0 +', 'iq0 = iq1 +'], ['{ break; }', '{ }']]) {
    assert.ok(text.includes(from), from);
    assert.equal(sameProgram(program(3), text.replace(from, to)), false, `${from} became ${to}`);
  }
});

test('a new name never meets one that is there already', () => {
  const source = 'var<private> aq0 : i32;\nfn f_0(a_1 : i32) -> i32\n{\n    var a_2 : i32 = a_1 + aq0;\n    return a_2;\n}\n', text = tidy(source);
  assert.ok(sameProgram(source, text));
  assert.match(text, /fn f_0\(aq1 : i32\)[^]*var aq2 : i32 = aq1 \+ aq0;/);
});

const cut = (text) => declarations(tidy(text));
const library = () => import('data:text/javascript,' + encodeURIComponent(stripTypeScriptTypes(readFileSync(new URL('src/shaders.ts', import.meta.url), 'utf8'))
  .replace("import { fail } from './errors.js';", 'const fail = (code, message) => { throw Error(message); };')));

test('the built starter downloads at most 150,000 gzip bytes to prepare upscaling', { skip: !process.env.RAYSYNAPSE_PACKAGE && 'Set RAYSYNAPSE_PACKAGE to the built package' }, async (t) => {
  const dist = resolve(process.env.RAYSYNAPSE_PACKAGE, 'dist');
  const { groupsFor } = await import(pathToFileURL(join(dist, 'shaders.js')));
  const { reserved, levels } = await import(pathToFileURL(join(dist, 'presets.js')));
  // The starter look asks for ambient occlusion and fog. Quality auto can choose either level.
  for (const level of ['medium', 'high']) {
    const quality = { ...reserved, diffuseGrid: levels[level].bounceLight, sceneSamples: 1,
      ambientOcclusion: true, fogTile: level === 'high' ? 8 : 16, screenReflections: level === 'high' };
    const baseline = groupsFor(quality, true);
    const prepared = groupsFor({ ...quality, upscale: { mode: 'off' } }, true);
    assert.ok(baseline.every(group => prepared.includes(group)), 'ordinary camera groups stay available for fallback');
    const extra = prepared.filter(group => !baseline.includes(group));
    const bytes = extra.reduce((total, group) => total + gzipSync(readFileSync(join(dist, 'shaders', `${group}.json`)), { level: 9 }).length, 0);
    assert.ok(extra.includes('upscaling') && extra.includes('upscale-grid-base'), 'measure real optional files');
    assert.ok(bytes <= 150_000, `${level}: ${bytes} gzip bytes exceeds the starter allowance`);
    t.diagnostic(`${level}: ${bytes} additional gzip bytes (${extra.join(', ')})`);
  }
});

test('the library knows every part of the base programs and asks for it when a setting needs it', async () => {
  const { groupsFor, spare, addresses } = await library(), usual = { shadowPages: 4, temporalScale: 'native', sceneSamples: 1, pageFilter: 'soft', virtualGeometry: 0, occlusionCulling: false };
  assert.deepEqual([...spare].sort(), Object.keys(parts).sort());
  for (const part of spare) assert.ok(part in addresses, part);
  assert.deepEqual(groupsFor(usual, false), ['base']);
  assert.deepEqual(groupsFor({ ...usual, upscale: null }, false), ['base']);
  for (const upscale of [{}, { mode: 'off' }, { mode: 'quality', technique: 'fsr' }])
    assert.deepEqual(groupsFor({ ...usual, upscale }, false), ['base', 'upscaling', 'upscale-base'], 'presence prepares the optional group, even when off');
  assert.ok(!spare.includes('upscaling'), 'a missing ordinary program must not fetch optional upscaling');
  assert.deepEqual(groupsFor(usual, true), ['base', 'sky']);
  assert.deepEqual(groupsFor({ ...usual, shadowPages: 0 }, false), ['base', 'plain']);
  assert.deepEqual(groupsFor({ ...usual, temporalScale: 'off' }, false), ['base', 'direct']);
  for (const virtualGeometry of [undefined, 256]) assert.deepEqual(groupsFor({ ...usual, virtualGeometry }, false), ['base', 'hidden', 'clusters'], 'on unless a game turns it off');
  for (const occlusionCulling of [undefined, true]) assert.deepEqual(groupsFor({ ...usual, occlusionCulling }, false), ['base', 'hidden'], 'so is this');
  assert.deepEqual(groupsFor({ ...usual, virtualGeometry: 256, occlusionCulling: true, shadowPages: 0 }, false), ['base', 'plain'], 'both need shadow pages');
  for (const temporalScale of ['off', 'native']) assert.deepEqual(groupsFor({ ...usual, temporalScale, sceneSamples: 4 }, false), ['base', 'samples']);
  assert.deepEqual(groupsFor({ ...usual, lobes: true, diffuseGrid: true, pageFilter: 'hard' }, false), ['base', 'lobes', 'filters', 'probes', 'grid-base', 'grid-lobes', 'grid-filters']);
  // A sky or weather puts other texts of the same programs over the plain ones, so those come last.
  for (const air of [{ openSky: true }, { weather: true }]) {
    const groups = groupsFor({ ...usual, ...air, lobes: true, fogTile: 8, volumes: 1, diffuseGrid: true, outlineSamples: 1 }, true);
    assert.deepEqual(groups.filter((group) => group.startsWith('air-')), ['air-base', 'air-lobes', 'air-fog', 'air-fire', 'air-probes', 'air-grid-base', 'air-grid-lobes']);
    assert.ok(groups.slice(-7).every((group) => group.startsWith('air-')));
  }
  // Every setting at once asks for every kind of group. Each needs a file.
  const all = { ...usual, lobes: true, scatterBlur: true, ambientOcclusion: true, contactShadows: true, pageFilter: 'hard', directionalRefinement: true, sampleCutouts: true, differentialMotion: true, jointFiltering: true, screenReflections: true, fogTile: 8, outlineSamples: 1, debugDraw: true, volumes: 1, occlusionCulling: true, virtualGeometry: 256, indirectSurfaces: 1, diffuseGrid: true, openSky: true, weather: true };
  assert.deepEqual(groupsFor(all, true, true).filter((group) => !addresses[group]), [], 'groups without a file');
});

test('the engine looks into a program only for words that packing keeps', () => {
  const engine = (name) => readFileSync(new URL(`../../raysynapse/device/webgpu/${name}`, import.meta.url), 'utf8');
  const asked = ['transport.cpp', 'scene-pass.cpp', 'open-sky.hpp', 'weather.cpp'].flatMap((name) => [...engine(name).matchAll(/\bnames\(\w+, "[\w-]+", "([^"]+)"\)/g)]).map(([, word]) => word);
  assert.ok(asked.length, 'It finds such a place');
  assert.deepEqual(asked.filter((word) => !/^@\w+(\(\w+\))?$/.test(word)), [], 'a name is another one in the npm package');
});

test('a declaration ends where WGSL ends it', () => {
  const found = declarations(program(3));
  assert.deepEqual(found.map((one) => one.split(/[\n(]/)[0]), ['struct Light_0', '@binding', 'fn shade_0', '@fragment']);
  assert.ok(found[0].endsWith('};') && found[1].endsWith('light_0 : Light_0;') && found[3].endsWith('}'));
  assert.throws(() => declarations('enable f16;\nfn a() {}\n'), /first line/);
  assert.throws(() => declarations('fn a() {}\nvar<private> b : i32'), /after the last/);
});

test('only spaces that mean nothing go', () => {
  assert.equal(squeeze('var a : vec3<f32> = b - -c;\n    // note\n  return  x ;'), 'var a:vec3<f32> =b- -c;return x;');
  for (const [from, to] of [['a - -b;', 'a--b;'], ['a & &b;', 'a&&b;']]) assert.equal(sameProgram(from, to), false);
  assert.ok(sameProgram(program(3), squeeze(program(3))));
});

test('short names are one for one and leave the words of WGSL alone', () => {
  const text = tidy(program(3)), names = shortNames([text]), short = rename(text, names);
  assert.equal(new Set(names.values()).size, names.size);
  for (const word of ['xyz', 'vec3<f32>', '@location(0)', 'fn main(', 'ptr<function']) assert.ok(short.includes(word), word);
  assert.ok(!/_\d/.test(short) && short.length < text.length);
  const many = shortNames([Array.from({ length: 3000 }, (_, i) => `n_${i}`).join(' ') + ' a b x']);
  for (const word of ['a', 'b', 'x', 'if', 'do', 'fn', 'let', 'var']) assert.ok(![...many.values()].includes(word), word);
  assert.ok(sameAfterPacking(program(3), short, names) && sameAfterPacking(program(40), declarations(short).reverse().join('\n'), names));
  assert.equal(sameAfterPacking(program(3), short.replace('1.5e-3f', '1.5e-4f'), names), false);
  assert.equal(sameAfterPacking(program(3), declarations(short).slice(1).join('\n'), names), false);
});

test('programs come out of a pack as they went in, equal parts are stored once, and the library reads the same', async () => {
  const extra = cut('fn other_0() {}\n' + program(7)), flat = (text) => squeeze(text);
  const small = packGroup([['a', cut(program(3))], ['b', cut(program(40) + 'fn only_0() {}\n')]], [], flat), more = packGroup([['c', extra]], linesOf(small), flat);
  assert.deepEqual([linesOf(small).length, linesOf(more).length], [5, 1]);
  const text = unpackGroup(more, linesOf(small))[0][1];
  assert.deepEqual(text.split('\n').sort(), extra.map(flat).sort());
  const { unpack } = await library();
  assert.deepEqual(unpack(more, small), unpackGroup(more, linesOf(small)));
  assert.deepEqual(unpack(small, small), unpackGroup(small));
  assert.throws(() => unpack({ ...more, format: 1 }, small), /different versions/);
});

test('a shader that is compiled later shares lines and names with the base group, and its notes stay as they are', () => {
  const files = (seed) => [cutProgram('a.wgsl', program(seed)), cutProgram('a.txt', 'This or that may be called so.')], first = files(3), later = [...files(40), cutProgram('b.wgsl', program(40) + 'fn only_0() {}\n')];
  const text = (some) => [some.flatMap(([, lines]) => lines).join('\n')], names = shortNames(text(first)), base = packPrograms(first, [], names), all = shortNames(text(later), names);
  for (const [long, short] of names) assert.equal(all.get(long), short);
  const more = packPrograms(later, linesOf(base), all), out = unpackGroup(more, linesOf(base));
  assert.ok(more.shared.length, 'It names lines of the base group');
  assert.ok(sameAfterPacking(program(40), out[0][1], all));
  assert.equal(out[1][1], 'This or that may be called so.');
  const [, wrong] = [...all.values()], [some] = all.keys();
  assert.throws(() => packPrograms(later, [], new Map([...all, [some, wrong]])), /same short one/);
});


test('biased cameras follow only the ordinary groups selected by the game', async () => {
  const { groupsFor, addresses } = await library();
  for (const settings of [
    {}, { diffuseGrid: true }, { ambientOcclusion: true, pageFilter: 'hard', differentialMotion: true },
    { diffuseGrid: true, openSky: true, lobes: true, jointFiltering: true, fogTile: 8 },
  ]) {
    const ordinary = groupsFor(settings, true, true);
    const prepared = groupsFor({ ...settings, upscale: { mode: 'off' } }, true, true);
    assert.deepEqual(prepared.filter((name) => name !== 'upscaling' && !name.startsWith('upscale-')), ordinary);
    assert.deepEqual(prepared.filter((name) => name.startsWith('upscale-')),
      ordinary.map((name) => `upscale-${name}`).filter((name) => name in addresses));
    assert.ok(!ordinary.some((name) => name === 'upscaling' || name.startsWith('upscale-')));
  }
});

test('a biased camera shares declarations with base and its ordinary camera without changing its program', async () => {
  const baseSource = 'struct Light_0 { colour_0: vec4<f32>, };';
  const ordinarySource = program(3), biasedSource = program(40).replace('1.5e-3f', '2.5e-3f');
  const sources = [baseSource, ordinarySource, biasedSource], names = shortNames(sources.map(tidy));
  const base = packPrograms([cutProgram('base.wgsl', baseSource)], [], names);
  const camera = packPrograms([cutProgram('camera.wgsl', ordinarySource)], linesOf(base), names);
  const shared = [...linesOf(base), ...linesOf(camera)];
  const biased = { ...packPrograms([cutProgram('upscale-camera.wgsl', biasedSource)], shared, names), parent: 'plain' };
  assert.ok(biased.shared.some(([, first]) => first >= linesOf(base).length), 'ordinary camera declarations are referenced');
  assert.ok(linesOf(biased).length < declarations(tidy(biasedSource)).length);
  const { unpack } = await library();
  const restored = unpack(biased, base, camera);
  assert.deepEqual(restored, unpackGroup(biased, shared));
  assert.ok(sameAfterPacking(biasedSource, restored[0][1], names));
  assert.throws(() => unpack(biased, base), /different versions/);
  assert.throws(() => unpack({ ...biased, shared: [[0, shared.length, 1]] }, base, camera), /different versions/);
});
