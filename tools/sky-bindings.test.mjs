import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

// A browser counts every texture that a pipeline's layouts name, used or not, and gives a stage 16. open-sky-tests.cpp counts the
// passes that make the clouds. These draw them into the scene, with the scene's own group beside theirs.
const read = (name, folder = 'webgpu') => readFileSync(new URL(`../raysynapse/device/${folder}/${name}`, import.meta.url), 'utf8').replaceAll('\r\n', '\n').replace(/\/\/.*/g, '');
const count = (code) => (code.match(/\bsampled\(|\bpicture\(|\bexact\(|\.texture = \{/g) ?? []).length;
const list = (code, name) => {
  const found = code.match(new RegExp(String.raw`std::array ${name}\{([\s\S]*?)\};\n`))?.[1];
  assert.ok(found, `The list ${name} is there`);
  return (found.match(/\breads\(|\bpacked\(|\.access = sample,/g) ?? []).length;
};

// The textures that the scene binds in group 0, at most. An atmosphere has one in place of the reflections and the scene behind.
function ofScene() {
  const needs = [...read('scene-table.hpp', 'passes').matchAll(/\bRow\{Reads::\w+, "\w+", ([^{]*?),\s*\{[^}]*BindingAccess::sample\b/g)].map(([, given]) => given);
  const hazy = needs.filter((given) => given.includes('atmosphere')).length, clear = needs.filter((given) => given.includes('air')).length;
  assert.ok(hazy && clear > hazy, 'It finds both kinds');
  const scene = needs.length - hazy;
  assert.ok(scene >= 7, `It sees the textures of the scene: ${scene}`);
  return scene;
}

test('what draws the sky, clouds and lightning binds at most 16 textures with the scene', () => {
  const scene = ofScene();
  const sky = read('open-sky.hpp', 'passes'), parts = Object.fromEntries(['picture', 'laid', 'ray', 'bolt'].map((name) => [name, list(sky, `${name}Slots`)]));
  assert.deepEqual(parts, { picture: 6, laid: 2, ray: 5, bolt: 2 }, 'It sees the textures of each');
  for (const [, slots] of sky.matchAll(/gpu\.cover\([^;]*?\.slots = (\w+)/g)) assert.ok(['pictureSlots', 'boltSlots', 'slots'].includes(slots), `${slots} is counted`);
  for (const [name, each] of Object.entries(parts)) assert.ok(scene + each <= 16, `${name}: ${each} beside the ${scene} of the scene`);
});

test('a surface with lobes binds 16 textures, so a camera program has room for no other', () => {
  const layouts = (file, name) => [...read(file).matchAll(new RegExp(String.raw`\b${name} = layout\(\{(.*?)\}\);`, 'gs'))].map(([, entries]) => count(entries));
  const material = layouts('scene-pass.cpp', 'materialLayout'), lobes = ['lobeLayout', 'independentLayout'].flatMap((name) => layouts('transport.cpp', name));
  assert.ok(material.length && lobes.length === 2, 'It finds the layouts');
  assert.equal(ofScene() + Math.max(...material) + Math.max(...lobes), 16, 'Take one of these away before you add another, or put it into a buffer or an atlas that is there');
});
