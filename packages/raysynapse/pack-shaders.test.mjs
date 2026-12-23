// Shader programs get short private names before they are packed. They must stay the same programs.
import assert from 'node:assert/strict';
import test from 'node:test';
import { packGroup, sameProgram, tidy, unpackGroup } from './pack-shaders.mjs';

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
  assert.ok(!/\n\n/.test(text) && sameProgram(program(3), text));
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

test('programs come out of a pack as they went in, and equal parts are stored once', () => {
  const base = packGroup([['a', tidy(program(3))], ['b', tidy(program(40))]]), more = packGroup([['c', tidy(program(7)) + 'fn other_0() {}\n']], base.blocks);
  assert.deepEqual(base.files.a, base.files.b);
  assert.equal(more.blocks.length, 1);
  assert.equal(unpackGroup(more, base.blocks)[0][1], tidy(program(7)) + 'fn other_0() {}\n');
});
