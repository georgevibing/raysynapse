import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

// passes/scene-table.hpp says where the programs of the scene find what they read. The compiler of the shaders and that of the
// engine do not see each other, and a table with a wrong image of the right kind draws without a complaint. So the names of the
// list are compared with the shaders here.
const read = path => readFileSync(new URL(`../engine/device/${path}`, import.meta.url), 'utf8').replaceAll('\r', '');
const code = path => read(path).replace(/\/\/.*/g, '');

function rowsOf(text) {
  const rows = [...text.matchAll(/Row\{Reads::(\w+), "(\w+)", ([^{]*?),\s*\{([^}]*)\}/g)].map(([, reads, name, needs, slot]) => {
    const field = (key, none) => slot.match(new RegExp(String.raw`\.${key} = (?:rhi::)?(?:\w+::)?(\w+)`))?.[1] ?? none;
    return { reads, name, needs, number: +field('number'), access: field('access'), place: +field('place'), space: +field('space', 0),
      depth: field('texel') === 'depth', layers: field('shape') === 'layers', compare: field('compare') === 'true' };
  });
  assert.ok(rows.length >= 17, `It reads the list: ${rows.length}`);
  for (const row of rows) assert.equal(row.reads, row.name);
  return rows;
}

// The first set of a scene program, by the shaders that declare it. Another program can have a set of its own in the same file.
const shaders = ['constants', 'mesh', 'forward', 'transport', 'transport-air', 'transport-occlusion', 'transport-visibility', 'lights', 'bounce', 'behind', 'fog', 'sky',
  'shadow-pages', 'lobes'];
const others = { pageVP: 'frame', sceneDistance: 'reflectedMotion' }; // The matrix of a page, and the distance behind a surface.
function declared(sources) {
  const found = [];
  for (const [file, text] of Object.entries(sources))
    for (const [, number, type, name, letter, place, space] of text.matchAll(
      /\[\[vk::binding\((\d+), ?0\)\]\] (\w+(?:<[^>]*>)?) (\w+) : register\(([a-z])(\d+)(?:, ?space(\d+))?\)/g))
      found.push({ file, name: others[name] ?? name, number: +number, type, letter, place: +place, space: +(space ?? 0) });
  return found;
}
const kinds = {
  uniform: [/^ConstantBuffer/, 'b'], storageRead: [/^StructuredBuffer/, 't'], sampler: [/^Sampler(Comparison)?State$/, 's'],
  sample: [/^(Depth)?Texture2D(Array)?(<|$)/, 't'],
};
function misplaced(rows, found) {
  const problems = [];
  for (const at of found) {
    const row = rows.find(row => row.name === at.name);
    if (!row) { problems.push(`${at.file}: ${at.name} is not in the list`); continue; }
    const [type, letter] = kinds[row.access];
    if (row.number !== at.number || row.place !== at.place || row.space !== at.space || letter !== at.letter || !type.test(at.type) ||
        row.compare !== at.type.includes('Comparison') || row.layers !== at.type.includes('Array') || row.depth !== at.type.startsWith('Depth'))
      problems.push(`${at.file}: ${at.name} is at ${at.number}, ${at.letter}${at.place} in space ${at.space}, and the list says ${row.number}, ${letter}${row.place} in space ${row.space}`);
  }
  for (const row of rows) if (!found.some(at => at.name === row.name)) problems.push(`No shader declares ${row.name}`);
  return problems;
}
// The same list with the places of two resources exchanged.
const swapped = (rows, a, b) => {
  const of = name => rows.find(row => row.name === name), at = ({ number, place, space }) => ({ number, place, space });
  return rows.map(row => ({ ...row, ...(row.name === a ? at(of(b)) : row.name === b ? at(of(a)) : {}) }));
};

test('the shaders of the scene and the list name the same places', () => {
  const rows = rowsOf(code('passes/scene-table.hpp')), found = declared(Object.fromEntries(shaders.map(name => [name, code(`shaders/${name}.slang`)])));
  assert.deepEqual(misplaced(rows, found), []);
  // Two resources of one kind, which no compiler tells apart.
  for (const [a, b] of [['normalDepth', 'radianceMap'], ['lightSet', 'fogVolume'], ['irradianceAtlas', 'sceneColour'], ['shadowTable', 'occlusionField'],
    ['reflectionImage', 'reflectedMotion']])
    assert.ok(misplaced(swapped(rows, a, b), found).length >= 2, `${a} and ${b} cannot change places`);
});
