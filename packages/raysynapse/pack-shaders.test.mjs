// Shader programs get short private names before they are packed. They must stay the same programs.
import assert from 'node:assert/strict';
import test from 'node:test';
import { cutProgram, declarations, linesOf, packGroup, packPrograms, parts, rename, sameAfterPacking, sameProgram, shortNames, squeeze, tidy, unpackGroup } from './pack-shaders.mjs';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';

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

test('the library knows every part of the base programs and asks for it when a setting needs it', async () => {
  const { groupsFor, spare, addresses } = await library(), usual = { shadowPages: 4, temporalScale: 'native', sceneSamples: 1, pageFilter: 'soft', virtualGeometry: 0, occlusionCulling: false };
  assert.deepEqual([...spare].sort(), Object.keys(parts).sort());
  for (const part of spare) assert.ok(part in addresses, part);
  assert.deepEqual(groupsFor(usual, false), ['base']);
  assert.deepEqual(groupsFor(usual, true), ['base', 'sky']);
  assert.deepEqual(groupsFor({ ...usual, shadowPages: 0 }, false), ['base', 'plain']);
  assert.deepEqual(groupsFor({ ...usual, temporalScale: 'off' }, false), ['base', 'direct']);
  for (const virtualGeometry of [undefined, 256]) assert.deepEqual(groupsFor({ ...usual, virtualGeometry }, false), ['base', 'hidden', 'clusters'], 'on unless a game turns it off');
  for (const occlusionCulling of [undefined, true]) assert.deepEqual(groupsFor({ ...usual, occlusionCulling }, false), ['base', 'hidden'], 'so is this');
  assert.deepEqual(groupsFor({ ...usual, virtualGeometry: 256, occlusionCulling: true, shadowPages: 0 }, false), ['base', 'plain'], 'both need shadow pages');
  for (const temporalScale of ['off', 'native']) assert.deepEqual(groupsFor({ ...usual, temporalScale, sceneSamples: 4 }, false), ['base', 'samples']);
  assert.deepEqual(groupsFor({ ...usual, lobes: true, diffuseGrid: true, pageFilter: 'hard' }, false), ['base', 'lobes', 'filters', 'probes', 'grid-base', 'grid-lobes', 'grid-filters']);
  // Every setting at once asks for every kind of group. Each needs a file.
  const all = { ...usual, lobes: true, scatterBlur: true, ambientOcclusion: true, contactShadows: true, pageFilter: 'hard', directionalRefinement: true, sampleCutouts: true, differentialMotion: true, jointFiltering: true, screenReflections: true, fogTile: 8, outlineSamples: 1, debugDraw: true, volumes: 1, occlusionCulling: true, virtualGeometry: 256, indirectSurfaces: 1, diffuseGrid: true };
  assert.deepEqual(groupsFor(all, true, true).filter((group) => !addresses[group]), [], 'groups without a file');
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
