import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, relative } from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import { plainLoops, withoutIndents } from '../engine/device/plain-loops.mjs';

// Run a program written in the part of WGSL that is nearly JavaScript, and keep what it shows with see().
const evaluate = (code, ...values) => {
  const seen = [];
  const script = code.replace(/^fn (\w+)\(([^)]*)\)[^{]*\{/gm, (_, name, args) => `function ${name}(${args.replace(/ : \w+/g, '')}) {`)
    .replace(/\bvar (\w+) : \w+;/g, 'var $1 = 0;').replace(/\bvar (\w+) : \w+/g, 'var $1').replace(/\bloop\s*\{/g, 'while(true) {');
  const result = new Function('u32', 'i32', 'see', 'values', `${script}\nreturn main(...values);`)((x) => x >>> 0, (x) => x | 0, (x) => void seen.push(x), values);
  return { result, seen };
};
const loops = (code) => (code.match(/\bloop\b/g) ?? []).length;
const exit = (cond) => `if((${cond}))\n{\n}\nelse\n{\nbreak;\n}`;
const same = (code, left) => {
  const plain = plainLoops(code);
  assert.equal(loops(plain), left, plain);
  for (const n of [0, 1, 2, 5]) assert.deepEqual(evaluate(plain, n), evaluate(code, n));
  assert.equal(plainLoops(plain), plain, 'A second pass changes nothing');
  return plain;
};

test('nested loops with a step in the middle, a step through a copy and a reused counter become for loops', () => {
  // The shape Slang gives two nested 3 x 3 loops. The second pair uses i_0 as an ordinary value.
  same(`fn main(n_0 : u32) -> u32
{
    var i_0 : u32;
    var j_0 : u32 = u32(0);
    var sum_0 : u32 = u32(0);
    loop
    {
        ${exit('j_0 < u32(3)')}
        i_0 = u32(0);
        loop
        {
            ${exit('i_0 < n_0')}
            var next_0 : u32 = sum_0 + i_0 * u32(10) + j_0;
            see(next_0);
            i_0 = i_0 + u32(1);
            sum_0 = next_0;
        }
        var j_1 : u32 = j_0 + u32(1);
        see(sum_0);
        j_0 = j_1;
    }
    j_0 = u32(0);
    loop
    {
        ${exit('j_0 < u32(4)')}
        if((j_0 < n_0))
        {
            i_0 = j_0 * u32(7);
        }
        else
        {
            i_0 = u32(5);
        }
        sum_0 = sum_0 + i_0;
        j_0 = j_0 + u32(1);
    }
    return sum_0;
}
`, 0);
});

test('a loop may leave early', () => {
  same(`fn main(n_0 : i32) -> i32
{
    var k_0 : i32 = i32(0);
    var hit_0 : i32 = i32(9);
    loop
    {
        ${exit('k_0 < i32(4)')}
        if((k_0 == n_0))
        {
            hit_0 = k_0 * i32(2);
            break;
        }
        see(k_0);
        k_0 = k_0 + i32(1);
    }
    return hit_0;
}
`, 0);
});

test('a loop that continues takes its step in every round', () => {
  // Slang repeats the step before each `continue`, among the other values of the round.
  same(`fn main(n_0 : u32) -> u32
{
    var i_0 : u32 = u32(0);
    var sum_0 : u32 = u32(0);
    loop
    {
        ${exit('i_0 < u32(7)')}
        var sum_1 : u32 = sum_0 + i_0;
        if((i_0 == n_0))
        {
            var i_1 : u32 = i_0 + u32(1);
            see(sum_1);
            i_0 = i_1;
            sum_0 = sum_1 * u32(3);
            continue;
        }
        if((sum_1 > u32(4)))
        {
            if((i_0 > n_0))
            {
                i_0 = i_0 + u32(1);
                continue;
            }
            see(i_0);
        }
        var j_0 : u32 = u32(0);
        loop
        {
            ${exit('j_0 < n_0')}
            if((j_0 == i_0))
            {
                j_0 = j_0 + u32(1);
                continue;
            }
            see(j_0 * u32(100));
            j_0 = j_0 + u32(1);
        }
        var i_2 : u32 = i_0 + u32(1);
        sum_0 = sum_1;
        i_0 = i_2;
    }
    return sum_0;
}
`, 0);
});

test('a loop stays when its last count is read or when it is not a simple count', () => {
  const body = (inside, after, before = '') => `fn main(n_0 : u32) -> u32
{
    var i_0 : u32 = u32(0);
    var sum_0 : u32 = u32(0);
    ${before}
    loop
    {
        ${exit('i_0 < u32(4)')}
        ${inside}
    }
    ${after}
}
`;
  const step = 'i_0 = i_0 + u32(1);';
  same(body(`sum_0 = sum_0 + i_0;\n${step}`, 'return sum_0;'), 0);
  for (const [name, code] of Object.entries({
    'read after': body(`sum_0 = sum_0 + n_0;\n${step}`, 'return sum_0 + i_0;'),
    'read after on one path': body(`sum_0 = sum_0 + n_0;\n${step}`, 'if((n_0 > u32(1)))\n{\ni_0 = u32(3);\n}\nreturn i_0;'),
    'read after an early exit': body(`if((i_0 == n_0))\n{\nbreak;\n}\n${step}`, 'return i_0;'),
    'read after its step': body(`${step}\nsum_0 = sum_0 + i_0;`, 'return sum_0;'),
    'written twice': body(`if((i_0 == n_0))\n{\ni_0 = u32(2);\n}\n${step}`, 'return sum_0;'),
    'a longer step before a continue': body(`if((i_0 == n_0))\n{\ni_0 = i_0 + u32(2);\ncontinue;\n}\nsum_0 = sum_0 + i_0;\n${step}`, 'return sum_0;'),
    'read between its step and a continue': body(`if((i_0 == n_0))\n{\n${step}\nsum_0 = sum_0 + i_0;\ncontinue;\n}\n${step}`, 'return sum_0;'),
    'the next count is used too': body(`if((i_0 == n_0))\n{\nvar i_1 : u32 = i_0 + u32(1);\ni_0 = i_1;\nsum_0 = sum_0 + i_1;\ncontinue;\n}\n${step}`, 'return sum_0;'),
    'a step on one path': body(`sum_0 = sum_0 + u32(1);\nif((sum_0 > n_0))\n{\n${step}\n}`, 'return sum_0;'),
  })) assert.equal(loops(plainLoops(code)), 1, name), same(code, 1);
  for (const [name, code] of Object.entries({
    'its address leaves': body(`bump_0(&(i_0));\n${step}`, 'return sum_0;'),
    'its address leaves without brackets': body(`bump_0(&i_0);\n${step}`, 'return sum_0;'),
    'a compound write': body(`i_0 += n_0;\n${step}`, 'return sum_0;'),
    'continue would skip the step': body(`if((n_0 > u32(1)))\n{\ncontinue;\n}\n${step}`, 'return sum_0;'),
    'read after a discard': body(step, 'if((n_0 > u32(1)))\n{\ndiscard;\n}\nreturn i_0;'),
    'a switch that continues a loop': body(`switch(n_0)\n{\ncase u32(1):\n{\nsum_0 = u32(1);\n}\ndefault:\n{\n}\n}\n${step}`,
      `loop\n{\nif((sum_0 > u32(3)))\n{\nbreak;\n}\nswitch(n_0)\n{\ndefault:\n{\ncontinue;\n}\n}\n}\nreturn sum_0;`),
    'a statement it does not know': body(step, 'while (n_0 > u32(9)) { }\nreturn sum_0;'),
  })) assert.equal(plainLoops(code), code, name);
});

test('the value of an earlier round counts as read', () => {
  // The outer loop comes round again and reads what the inner one left.
  same(`fn main(n_0 : u32) -> u32
{
    var i_0 : u32 = u32(0);
    var j_0 : u32 = u32(0);
    loop
    {
        ${exit('j_0 < u32(3)')}
        see(i_0);
        i_0 = u32(0);
        loop
        {
            ${exit('i_0 < n_0')}
            i_0 = i_0 + u32(1);
        }
        j_0 = j_0 + u32(1);
    }
    return n_0;
}
`, 1);
});

test('dropping indents keeps every word and its order', () => {
  const code = 'fn a()\r\n{\r\n\t \r\n    return 1 -\r\n    -b;   \r\n}\r\n\r\n\r\nfn b() {}\n';
  const short = withoutIndents(code);
  assert.deepEqual(short.split(/\s+/), code.split(/\s+/));
  assert.equal(withoutIndents(short), short);
  assert(short.length < code.length);
});

test('the build step rewrites a file in place', () => {
  const folder = mkdtempSync(join(tmpdir(), 'plain-loops-')), file = join(folder, 'a.wgsl');
  try {
    const code = `@compute @workgroup_size(1, 1, 1)\nfn main()\n{\n    var i_0 : u32 = u32(0);\n    loop\n    {\n${exit('i_0 < u32(2)')}\n        i_0 = i_0 + u32(1);\n    }\n    return;\n}\n`;
    writeFileSync(file, code);
    const step = spawnSync(process.execPath, [fileURLToPath(new URL('../engine/device/plain-loops.mjs', import.meta.url)), file], { encoding: 'utf8' });
    assert.equal(step.status, 0, step.stderr);
    assert.equal(loops(readFileSync(file, 'utf8')), 0);
    assert.match(readFileSync(file, 'utf8'), /^@compute/);
    assert.doesNotMatch(readFileSync(file, 'utf8'), /^\s|[ \t]$|\n\n/m, 'No indents, no empty lines');
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

// Windows compiles for shader model 6.5. Slang writes these for it all the same, and only the last compiler there refuses them.
test('no shader calls what needs a later shader model of Direct3D 12', () => {
  const root = fileURLToPath(new URL('..', import.meta.url)), later = new RegExp(String.raw`\b(` + [
    '(un)?pack(Unorm|Snorm|Uint|Int|UintClamp|IntClamp)4x8\\w*', '(un)?pack_(clamp_)?[us]8\\w*', '(Resource|Sampler)DescriptorHeap', 'IsHelperLane', 'SampleCmp(Level|Grad|Bias)', 'GatherRaw',
    'Quad(Any|All)', 'Interlocked\\w+(64|FloatBitwise)'].join('|') + String.raw`)\s*[(<\[]`);
  for (const folder of ['engine', 'examples']) for (const file of readdirSync(join(root, folder), { recursive: true }).filter((name) => name.endsWith('.slang')))
    readFileSync(join(root, folder, file), 'utf8').split('\n').forEach((line, at) => assert.doesNotMatch(line.replace(/\/\/.*/, ''), later, `${folder}/${file}:${at + 1}`));
});

// Windows defines these words as nothing, or as a type, before the headers that the Direct3D 12 side includes.
test('no header that Direct3D 12 includes has a name that Windows takes away', () => {
  const root = fileURLToPath(new URL('..', import.meta.url)), seen = new Set(), found = [];
  const visit = (file) => {
    if (seen.has(file)) return;
    seen.add(file);
    const text = readFileSync(file, 'utf8');
    for (const [, name] of text.matchAll(/^#include "([^"]+)"/gm))
      for (const path of [join(dirname(file), name), join(root, name), join(root, 'engine', name)]) if (existsSync(path)) { visit(path); break; }
    text.split('\n').forEach((line, at) => {
      if (/\b(near|far|small|interface)\b/.test(line.replace(/\/\/.*|"(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'/g, ''))) found.push(`${relative(root, file)}:${at + 1} ${line.trim()}`);
    });
  };
  visit(join(root, 'engine/device/d3d12/transport.cpp'));
  assert.ok([...seen].some((file) => file.endsWith('lightning.hpp')), 'It follows includes');
  assert.deepEqual(found, []);
});

// Direct3D 12 gets such a block by its address alone and does not know where it ends. A read outside takes the device away.
test('the sky and the weather stay inside their blocks of constants', () => {
  const shaders = fileURLToPath(new URL('../engine/device/shaders', import.meta.url)), files = readdirSync(shaders).filter((name) => /^(open-sky|weather).*\.slang$/.test(name));
  const text = new Map(files.map((name) => [name, readFileSync(join(shaders, name), 'utf8').replace(/\/\/.*/g, '')]));
  const all = [...text.values()].join('\n'), arrays = new Set(), kept = new Set();
  for (const [, block] of all.matchAll(/ConstantBuffer<(\w+)>/g)) {
    const body = all.match(new RegExp(String.raw`struct ${block}\s*\{([^}]*)\}`))?.[1] ?? '';
    for (const [, name] of body.matchAll(/\bu?(?:float|int)[1-4]? (\w+)\[/g)) arrays.add(name);
    for (const [, name] of body.matchAll(/\bRows<[^>]+> (\w+)/g)) kept.add(name);
  }
  assert.ok(arrays.size > 3 && kept.size > 5, 'It finds the arrays');
  const found = [];
  for (const [file, code] of text) code.split('\n').forEach((line, at) => {
    for (const [, name, index] of line.matchAll(/\w\.(\w+)\[([^\]]*)\]/g)) if (arrays.has(name) && !kept.has(name) && !/^\d+u?$/.test(index)) found.push(`${file}:${at + 1} ${name}[${index}]`);
  });
  assert.deepEqual(found, [], 'Declare the array as Rows<N>, see rows.slang');

  const device = fileURLToPath(new URL('../engine/device/d3d12', import.meta.url)); let buffers = 0;
  for (const file of ['open-sky.hpp', 'sky-graph.hpp', 'weather.hpp']) for (const [made] of readFileSync(join(device, file), 'utf8').matchAll(/context\.buffer\([^;]*[Cc]onstants[^;]*;/g))
    assert.match(made, /CONSTANT_REACH/, file), ++buffers;
  assert.equal(buffers, 5);
});
