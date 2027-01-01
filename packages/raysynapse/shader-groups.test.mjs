// The npm shader manifest and loader must agree before a native build spends time compiling programs.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { tmpdir } from 'node:os';
import { basename, join, resolve } from 'node:path';
import { after, before, test } from 'node:test';
import { parts } from './pack-shaders.mjs';

const cmake = spawnSync('cmake', ['--version']).status === 0;
const onlyConfigure = { skip: !cmake && 'needs CMake, but no shader or native compiler build' };
let folder, groups;
const source = readFileSync(new URL('src/shaders.ts', import.meta.url), 'utf8');
const library = () => import('data:text/javascript,' + encodeURIComponent(stripTypeScriptTypes(source)
  .replace("import { fail } from './errors.js';", 'const fail = (code, message) => { throw Error(message); };')));

before(() => {
  if (!cmake) return;
  folder = mkdtempSync(join(tmpdir(), 'raysynapse-npm-groups-'));
  // Reconfiguring an older checkout must not leave the old oversized groups in the next package.
  mkdirSync(join(folder, 'shader-lists'));
  writeFileSync(join(folder, 'shader-lists', 'grid-upscaling.txt'), 'obsolete-program.wgsl\n');
  const run = spawnSync('cmake', ['-S', resolve(import.meta.dirname, '../../tools/staging/cameras'), '-B', folder,
    '-DBROWSER=ON', '-DNPM=ON'], { encoding: 'utf8', timeout: 180000 });
  assert.equal(run.status, 0, run.stderr || run.error?.message);
  groups = Object.fromEntries(readdirSync(join(folder, 'shader-lists')).filter(name => name.endsWith('.txt')).map(name =>
    [name.slice(0, -4), readFileSync(join(folder, 'shader-lists', name), 'utf8').trim().split(/\r?\n/).filter(Boolean).map(file => basename(file))]));
});
after(() => { if (folder) rmSync(folder, { recursive: true, force: true }); });

test('native package delegates its shader group list to the same configure-only manifest', () => {
  const native = readFileSync(new URL('native/CMakeLists.txt', import.meta.url), 'utf8');
  assert.match(native, /include\("\$\{here\}\/shader-groups\.cmake"\)/);
  assert.doesNotMatch(native, /^shader_group\(/m, 'new groups belong in the shared manifest so this check sees them');
});

test('CMake and the packer produce exactly the shader groups that TypeScript can fetch', onlyConfigure, async () => {
  const { addresses } = await library();
  const built = [...Object.keys(groups), ...Object.keys(parts)];
  assert.equal(new Set(built).size, built.length, 'no group may be generated twice');
  const named = [...source.matchAll(/'\.\/shaders\/([\w-]+)\.json'/g)].map(([, group]) => group);
  assert.deepEqual(named.sort(), built.sort(), 'addresses and native output differ');
  assert.deepEqual(Object.keys(addresses).sort(), built.sort(), 'each address key must also name its file');
  for (const obsolete of ['grid-upscaling', 'air-upscaling', 'air-grid-upscaling'])
    assert(!built.includes(obsolete), `${obsolete} must not survive an incremental reconfigure`);
});

test('FSR has its own group and each biased camera stays with its ordinary group', onlyConfigure, () => {
  assert(groups.upscaling.some(file => file.startsWith('fsr31-')), 'FSR programs are in the optional group');
  assert(!groups.upscaling.some(file => file.startsWith('upscale-camera-')), 'FSR must not bring every camera');
  const paired = Object.entries(groups).filter(([group]) => group.startsWith('upscale-'));
  assert(paired.length > 5, 'ordinary cameras, grid cameras and terrain materials each have their own variants');
  for (const [group, programs] of paired) {
    const parent = group.slice('upscale-'.length);
    const ordinary = groups[parent] ?? (parts[parent] && groups.base.filter(file => parts[parent].some(name => file === `${name}.wgsl`)));
    assert(ordinary, `${group} has no ordinary group`);
    assert(programs.length > 0, `${group} is empty`);
    for (const file of programs) {
      assert(file.startsWith('upscale-camera-'), `${group} includes a program unrelated to camera bias: ${file}`);
      const camera = file.slice('upscale-camera-'.length);
      assert(ordinary.includes(camera) || ordinary.includes(camera.replace(/^blend-/, '')), `${file} belongs to another ordinary group`);
    }
  }
  assert.deepEqual(groups['upscale-plain'], ['upscale-camera-physical-scene-ps.wgsl', 'upscale-camera-blend-physical-scene-ps.wgsl']);
  for (const name of ['base', 'lobes', 'air-base'])
    assert(groups[`upscale-${name}`].some(file => file.startsWith('upscale-camera-blend-')), `glass and smoke need their cameras beside ${name}`);
  assert(!groups['upscale-base'].includes('upscale-camera-physical-scene-ps.wgsl'));
  for (const name of ['upscale-base', 'upscale-plain', 'upscale-grid-base', 'upscale-ground', 'upscale-grid-ground', 'upscale-indirect'])
    assert(groups[name], `missing ${name}`);
});

test('upscaling downloads only partners of requested ordinary groups, after those groups', onlyConfigure, async () => {
  const { addresses, groupsFor } = await library();
  const usual = { shadowPages: 4, temporalScale: 'native', sceneSamples: 1, pageFilter: 'soft', virtualGeometry: 0, occlusionCulling: false };
  const styles = [{}, { lobes: true }, { scatterBlur: true, ambientOcclusion: true }, { pageFilter: 'hard', directionalRefinement: true },
    { sampleCutouts: true, jointFiltering: true, differentialMotion: true, indirectSurfaces: 1 }];
  for (const style of styles) for (const shadowPages of [0, 4]) for (const diffuseGrid of [false, true])
    for (const openSky of [false, true]) for (const ground of [false, true]) {
      const quality = { ...usual, ...style, shadowPages, diffuseGrid, openSky };
      const ordinary = groupsFor(quality, true, ground);
      assert(!ordinary.some(group => group === 'upscaling' || group.startsWith('upscale-')), 'absent option downloads no upscaling');
      for (const upscale of [{ mode: 'off' }, { mode: 'quality' }]) {
        const selected = groupsFor({ ...quality, upscale }, true, ground);
        assert.equal(new Set(selected).size, selected.length, 'each group loads once');
        assert(selected.includes('upscaling'), 'a present option prepares FSR even when Off');
        const expected = ordinary.map(group => `upscale-${group}`).filter(group => group in addresses);
        assert.deepEqual(selected.filter(group => group.startsWith('upscale-')).sort(), expected.sort(), JSON.stringify(quality));
        for (const group of expected) assert(selected.indexOf(group.slice('upscale-'.length)) < selected.indexOf(group), `${group} needs its ordinary text first`);
        assert.deepEqual(selected.filter(group => !(group in addresses)), []);
      }
    }
});
