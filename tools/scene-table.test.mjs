import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

// passes/scene-table.hpp says where the programs of the scene find what they read. The compiler of the shaders and that of the
// engine do not see each other, and a table with a wrong image of the right kind draws without a complaint. So the names are
// compared here: those of the list with the shaders, and what each adapter binds with the names of the list.
const read = path => readFileSync(new URL(`../raysynapse/device/${path}`, import.meta.url), 'utf8').replaceAll('\r', '');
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
// Number and register stand in one declaration, or in two with the same name: one for a browser and one for the others.
const register = String.raw` : register\(([a-z])(\d+)(?:, ?space(\d+))?\)`, kind = String.raw`(\w+(?:<[^>]*>)?)`;
function declared(sources) {
  const found = [], unread = [];
  for (const [file, text] of Object.entries(sources)) {
    const firstSet = [...text.matchAll(/\bvk::binding\(([^)]*)\)/g)].map(([, at]) => at).filter(at => !/^\d+, ?[1-9]\d*$/.test(at));
    let read = 0;
    for (const [, number, type, name, letter, place, space] of text.matchAll(new RegExp(String.raw`\[\[vk::binding\((\d+), ?0\)\]\] ${kind} (\w+)(?:${register})?;`, 'g'))) {
      const halves = letter ? [[type, letter, place, space]]
        : [...text.matchAll(new RegExp(String.raw`^${kind} ${name}${register};`, 'gm'))].map(([, ...half]) => half);
      if (halves.length) ++read;
      for (const [other, letter, place, space] of halves)
        for (const each of new Set([type, other]))
          found.push({ file, name: others[name] ?? name, number: +number, type: each, letter, place: +place, space: +(space ?? 0) });
    }
    if (read !== firstSet.length) unread.push(`${file}: ${firstSet.length} bindings of the first set (${firstSet.join('; ')}), and this test understands ${read}`);
  }
  assert.deepEqual(unread, []);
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
  const rows = rowsOf(code('passes/scene-table.hpp')), sources = Object.fromEntries(shaders.map(name => [name, code(`shaders/${name}.slang`)]));
  const found = declared(sources);
  assert.deepEqual(misplaced(rows, found), []);
  assert.deepEqual(shaders.filter(name => !found.some(at => at.file === name)), [], 'Each file of the list declares something of it');
  // Both halves of a declaration in two parts, and forms that this test cannot read.
  const sky = (from, to) => {
    assert.equal(sources.sky.split(from).length, 2, from);
    return declared({ ...sources, sky: sources.sky.replace(from, to) });
  };
  for (const [from, to] of [['binding(2,0)', 'binding(3,0)'], ['binding(11,0)', 'binding(12,0)'], ['register(t4,space1)', 'register(t5,space1)'], ['register(s0)', 'register(s1)']]) {
    const problems = misplaced(rows, sky(from, to));
    assert.ok(problems.length === 1 && problems[0].startsWith('sky: '), `${from} cannot become ${to}`);
  }
  for (const [from, to] of [['binding(2,0)', 'binding(WRAP,0)'], ['binding(2,0)', 'binding(2)'], ['SamplerState wrap : register(s0);', '']])
    assert.throws(() => sky(from, to), /this test understands 1/);
  // Two resources of one kind, which no compiler tells apart.
  for (const [a, b] of [['normalDepth', 'radianceMap'], ['lightSet', 'fogVolume'], ['irradianceAtlas', 'sceneColour'], ['shadowTable', 'occlusionField'],
    ['reflectionImage', 'reflectedMotion']])
    assert.ok(misplaced(swapped(rows, a, b), found).length >= 2, `${a} and ${b} cannot change places`);
});

// What the adapters give under each name. An expression that is new here has to be looked at: does the name still say what it is?
const given = {
  vulkan: {
    frame: /^(constants\[k\]|constants|frame|page)$/, instances: /^(geometry\.instances|p\.extraInstances|instances)$/, wrap: /^wrap$/,
    normalDepth: /^sun->a\.view$/, radianceMap: /^sun->b\.view$/, lightSet: /^p\.lightBuffer\.buffer\(\)$/,
    irradianceAtlas: /^(environment\.view|opened \? opened->atlas\(\)\.view : p\.environment\.view)$/,
    shadowTable: /^p\.tables\[flight\]$/, shadowAtlas: /^p\.array$/, shadowCompare: /^p\.compare$/, shadowNearest: /^p\.nearest$/,
    atmosphereAtlas: /^atmosphere\.view$/, fogVolume: /^(p\.)?air\.buffer\(\)$/, occlusionField: /^(noOcclusion|field \? \*field : p\.noOcclusion)$/,
    reflectionImage: /^((p\.)?emptyReflection\.view|blank|attempt\.active \? view\.result\.view : pass\.blank|travel\.at\(write\))$/,
    sceneColour: /^(emptyReflection\.view|picture\.colour\.view)$/,
    reflectedMotion: /^((p\.)?emptyReflection\.view|blank|carry \? drawn->b\.view : pass\.blank|picture\.distance\.view)$/,
  },
  webgpu: {
    frame: /^(constants \? constants : frame|frame|matrices)$/, instances: /^instances$/, wrap: /^wrap$/, normalDepth: /^map\.normals\.view$/,
    radianceMap: /^map\.flux\.view$/, lightSet: /^localData\(\)$/, irradianceAtlas: /^skyLit \? openSky->atlas\(\) : environment\.view$/,
    shadowTable: /^pageTable$/, shadowAtlas: /^pageImages\.all$/, shadowCompare: /^pageCompare$/, shadowNearest: /^pageNearest$/,
    atmosphereAtlas: /^atmosphere\.view$/, fogVolume: /^air\.buffer\(\)\.buffer$/, occlusionField: /^field$/,
    reflectionImage: /^reflected \? reflected : noReflection\.view$/, sceneColour: /^copy \? copy : noColourImage\.view$/,
    reflectedMotion: /^velocity \? velocity : noReflection\.view$/,
  },
};
const files = {
  vulkan: ['transport-passes', 'pages', 'page-marks', 'lobes', 'reflection', 'thin'].map(name => `vulkan/${name}.cpp`), webgpu: ['webgpu/transport.cpp'],
};
// Every bindTo<Reads::name>(…) with its last argument.
function bound(text) {
  return [...text.matchAll(/\bbindTo<Reads::(\w+)>\(/g)].map(({ 1: name, 0: start, index }) => {
    let depth = 1, from = index + start.length, at = from;
    for (; depth; ++at) {
      if ('([{'.includes(text[at])) ++depth;
      else if (')]}'.includes(text[at])) --depth;
      else if (text[at] === ',' && depth === 1) from = at + 1;
    }
    return { name, value: text.slice(from, at - 1).replace(/\s+/g, ' ').trim() };
  });
}
const wrong = (api, text) => bound(text).filter(({ name, value }) => !given[api][name].test(value)).map(({ name, value }) => `${name} takes ${value}`);

test('each adapter binds under a name what the shaders call so', () => {
  for (const [api, list] of Object.entries(files)) {
    const text = list.map(code).join('\n'), names = new Set(bound(text).map(({ name }) => name));
    assert.deepEqual(wrong(api, text), [], api);
    assert.deepEqual(Object.keys(given[api]).filter(name => !names.has(name)), [], `${api} binds all of them`);
    // By name alone. A number beside the list would be a second list.
    assert.doesNotMatch(text, /\bbind(?:Buffer|Texture|Sampler)\([^;]*?(?:[sS]ets?(?:\[\w+\])?|group), \d+,/, api);
    for (const [a, b] of [['normalDepth', 'radianceMap'], ['reflectionImage', 'reflectedMotion'], ['fogVolume', 'occlusionField'], ['shadowCompare', 'shadowNearest']]) {
      const changed = text.replace(new RegExp(`bindTo<Reads::(${a}|${b})>`, 'g'), (_, name) => `bindTo<Reads::${name === a ? b : a}>`);
      assert.ok(wrong(api, changed).length >= 2, `${api}: ${a} and ${b} cannot change places`);
    }
  }
});

// Direct3D 12 has numbers of its own for its arguments. The one of a resource stands beside its name.
const root = {
  FRAME: 'frame', INSTANCES: 'instances', SUN: 'normalDepth', LOCALS: 'lightSet', ATLAS: 'irradianceAtlas', PAGE_TABLE: 'shadowTable',
  DEPTH_PAGES: 'shadowAtlas', ATMOSPHERE: 'atmosphereAtlas', fogVolume: 'fogVolume', reflectTable: 'reflectionImage', occlusionField: 'occlusionField',
};
const local = 'localData()->GetGPUVirtualAddress()';
const fills = {
  INSTANCES: ['instances'], SUN: ['raster->srv + NORMALS'], LOCALS: [local], ATLAS: ['around'], PAGE_TABLE: [`${local} + render::lights::MAX_BYTES`],
  DEPTH_PAGES: ['RESERVED + 1'], ATMOSPHERE: ['firstMaterial - 1'], fogVolume: ['airAddress()'],
  occlusionField: ['(shown ? shown->resource : localData())->GetGPUVirtualAddress()', 'occlusion.field(outputSlot)->resource->GetGPUVirtualAddress()'],
  reflectTable: ['RESERVED', 'reflectBase', 'behind.glass ? raster->srv + POST_INPUTS + 3 * (1 - historyWrite) + 2 : reflectBase'], 'reflectTable + 1': ['RESERVED', 'secondTable()'],
};
function arguments_(text) {
  return [...text.matchAll(/\bbindings\.(?:view|table)\((?:states\.)?(\w+(?: \+ 1)?), ([^;]*)\);/g)]
    .filter(([, name]) => name in fills).map(([, name, value]) => ({ name, value: value.replace(/\s+/g, ' ') }));
}
test('Direct3D 12 gives each argument the resource that its register reads', () => {
  const text = code('d3d12/transport.cpp'), made = text.slice(text.indexOf('struct SceneRoot {'), text.indexOf('struct TransportStates'));
  const named = source => Object.fromEntries([...source.matchAll(/(?:made\[(\w+)\]|\b(\w+)) = (?:add\()?(?:descriptor\(slot\(|image\()Reads::(\w+)/g)].map(([, a, b, reads]) => [a ?? b, reads]));
  assert.deepEqual(named(made), root);
  assert.notDeepEqual(named(made.replace('slot(Reads::lightSet)', 'slot(Reads::shadowTable)')), root);
  assert.match(made, /reflectTable = add\(image\(Reads::reflectionImage\)\), add\(image\(Reads::reflectedMotion\)\);/);
  assert.match(text, /DrawSources drawSources\{\.constants = FRAME,/);
  const set = arguments_(text), bad = list => list.filter(({ name, value }) => !fills[name].includes(value));
  assert.deepEqual(bad(set), []);
  assert.deepEqual(Object.keys(fills).filter(name => !set.some(entry => entry.name === name)), []);
  const other = { SUN: 'ATLAS', ATLAS: 'SUN', LOCALS: 'PAGE_TABLE', PAGE_TABLE: 'LOCALS' };
  assert.equal(bad(set.map(({ name, value }) => ({ name: other[name] ?? name, value }))).length, 4, 'Two arguments of one kind cannot change places');
});
