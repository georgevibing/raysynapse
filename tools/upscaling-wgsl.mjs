// SPDX-License-Identifier: MIT
// Read the emitted program, not just its Slang declarations. No WebGPU device is used.
import assert from 'node:assert/strict';

const formats = { r8Unorm: 'r8unorm', rg8Unorm: 'rg8unorm', rgba8Unorm: 'rgba8unorm', r16Float: 'r16float', rg16Float: 'rg16float', rgba16Float: 'rgba16float', r32Float: 'r32float' };
const aliases = { newAccumulation: 'previousAccumulation', currentLuma: 'previousLuma', newColorHistory: 'previousColorHistory', newLumaHistory: 'previousLumaHistory', instability: 'farthestDepth', shadingPyramid: 'shadingMip0' };
const clean = (text) => text.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');

export function contracts(header) {
  const resources = new Map([...header.matchAll(/\{Resource::(\w+),\s*"[^"]+",\s*Format::(\w+),\s*Format::(\w+),/g)].map(([, resource, narrow, wide]) => [resource, { narrow, wide }]));
  const tables = new Map([...header.matchAll(/Binding\s+(\w+)\[\]\s*\{([^]*?)\};/g)].map(([, name, body]) => [name, [...body.matchAll(/([tub])\((\w+),\s*(\d+)(?:,\s*(\w+))?\)/g)].map(([, kind, resource, binding, access]) => ({ kind, resource, binding: Number(binding), access }))]));
  const passes = [...header.matchAll(/\{Pass::(\w+),\s*"([^"]+)",\s*(\w+),\s*\{(\d+),(\d+),(\d+)\},\s*(true|false),\s*(true|false)\}/g)].map(([, pass, stem, table, x, y, z, sampler, reduction]) => ({
    pass, stem, workgroup: [x, y, z].map(Number), sampler: sampler === 'true', reduction: reduction === 'true', bindings: tables.get(table),
  }));
  assert.equal(passes.length, 9, 'the C++ contract contains all nine passes');
  for (const pass of passes) assert.ok(pass.bindings, `${pass.stem}: missing C++ binding table`);
  return { passes, resources };
}

function close(text, at, left = '{', right = '}') {
  assert.equal(text[at], left);
  let depth = 1;
  for (let i = at + 1; i < text.length; ++i) {
    if (text[i] === left) ++depth;
    if (text[i] === right && --depth === 0) return i;
  }
  assert.fail('unclosed WGSL block');
}
const bare = (s) => s.replace(/\b(?:i32|u32)\b/g, '').replace(/[()\s]/g, '');
function number(s) {
  const word = bare(s);
  assert.match(word, /^-?\d+$/, `fixed integer required, got ${s}`);
  return Number(word);
}
function initial(code, at, expression) {
  if (/^-?\d+$/.test(bare(expression))) return number(expression);
  const name = expression.trim();
  assert.match(name, /^\w+$/, 'counter initialization must be literal or a local constant value');
  const start = code.lastIndexOf('\nfn ', at) + 1, scope = code.slice(start, at);
  const writes = [...scope.matchAll(new RegExp(`\\b${name}(?:\\s*:\\s*[iu]32)?\\s*=\\s*([^;]+);`, 'g'))];
  assert.ok(writes.length, `no initialization found for ${name}`);
  const write = writes.at(-1);
  const path = (end) => {
    const stack = [];
    for (let i = start; i < end; ++i) {
      if (code[i] === '{') stack.push(i);
      else if (code[i] === '}') stack.pop();
    }
    return stack;
  };
  const assignmentPath = path(start + write.index), loopPath = path(at);
  assert.ok(assignmentPath.every((block, i) => loopPath[i] === block), 'counter initialization must dominate the loop');
  noCounterWrites(scope.slice(write.index + write[0].length), name);
  assert.doesNotMatch(scope, new RegExp(`&\\s*\\(*\\s*${name}\\b`), 'initial value cannot have a mutable alias');
  return number(write[1]);
}
function extent(counter, condition, start, step, scalar) {
  const m = bare(condition).match(new RegExp(`^${counter}(<|<=)(-?\\d+)$`));
  assert.ok(m, `loop bound must be a fixed integer: ${condition}`);
  const bound = Number(m[2]);
  const min = scalar === 'u32' ? 0 : -2147483648, max = scalar === 'u32' ? 4294967295 : 2147483647;
  assert.ok(Number.isSafeInteger(start) && start >= min && start <= max && bound >= min && bound <= max && step > 0 && step <= 64, 'counter cannot wrap before exit');
  const rounds = Math.max(0, Math.ceil((bound - start + (m[1] === '<=' ? 1 : 0)) / step));
  assert.ok(start + rounds * step <= max, 'final increment cannot wrap before exit');
  assert.ok(rounds <= 65536, 'loop exceeds the explicit finite iteration ceiling');
  return rounds;
}
function noCounterWrites(body, name) {
  assert.doesNotMatch(body, new RegExp(`\\b${name}\\s*(?:[-+*/%|&^]|<<|>>)?=(?!=)|&\\s*\\(*\\s*${name}\\b`), `body changes or borrows counter ${name}`);
  assert.doesNotMatch(body, new RegExp(`\\b${name}\\s*(?:\\+\\+|--)|(?:\\+\\+|--)\\s*${name}\\b`), `body increments or decrements counter ${name}`);
}

// Accept counted for loops and Slang's two bounded loop forms which plain-loops
// deliberately leaves alone. Fail closed on a new shape, mutation, or continue.
export function checkLoops(input) {
  const code = clean(input), counts = [];
  assert.doesNotMatch(code, /\bwhile\b/, 'unproved while loop');
  for (const m of code.matchAll(/\b(for\s*\(|loop\s*\{)/g)) {
    if (m[1].startsWith('for')) {
      const open = code.indexOf('(', m.index), end = close(code, open, '(', ')');
      const [init, cond, step] = code.slice(open + 1, end).split(';');
      const declared = init.match(/^\s*var\s+(\w+)\s*:\s*([iu]32)\s*=\s*(.+)$/);
      assert.ok(declared, `unknown counted loop: ${init}`);
      const [, name, scalar, value] = declared;
      const advance = bare(step).match(new RegExp(`^${name}=${name}\\+(\\d+)$`));
      assert.ok(advance, 'for loop needs a positive constant increment');
      const bodyStart = code.indexOf('{', end), bodyEnd = close(code, bodyStart);
      noCounterWrites(code.slice(bodyStart + 1, bodyEnd), name);
      counts.push(extent(name, cond, initial(code, m.index, value), Number(advance[1]), scalar));
    } else {
      const open = code.indexOf('{', m.index), end = close(code, open), body = code.slice(open + 1, end);
      const direct = body.match(/^\s*if\(([^{};]+)\)\s*\{\s*\}\s*else\s*\{\s*break;\s*\}/);
      const conditional = body.match(/^\s*var (\w+) : bool;\s*if\(([^{};]+)\)\s*\{\s*\1 = ([^;{}]+);\s*\}\s*else\s*\{\s*\1 = false;\s*\}\s*if\(\1\)\s*\{\s*\}\s*else\s*\{\s*break;\s*\}/);
      assert.ok(direct || conditional, 'loop lacks a fixed entry guard');
      const condition = direct?.[1] ?? conditional[2], counter = bare(condition).match(/^(\w+)<=?-?\d+$/)?.[1];
      assert.ok(counter, `unknown loop condition: ${condition}`);
      const tail = body.slice((direct ?? conditional)[0].length);
      assert.doesNotMatch(tail, /\bcontinue\b/, 'continue can bypass the loop increment');
      const assignment = [...tail.matchAll(new RegExp(`\\b${counter}\\s*=\\s*([^;]+);`, 'g'))];
      assert.equal(assignment.length, 1, 'one counter increment per round');
      const write = assignment[0];
      assert.equal((tail.slice(0, write.index).match(/\{/g) ?? []).length, (tail.slice(0, write.index).match(/\}/g) ?? []).length, 'increment is unconditional');
      let rhs = bare(write[1]), rest = tail.slice(0, write.index) + tail.slice(write.index + write[0].length);
      if (!rhs.includes('+')) {
        assert.match(rhs, /^\w+$/);
        const copy = [...tail.matchAll(new RegExp(`var ${rhs} : [iu]32 = ([^;]+);`, 'g'))];
        assert.equal(copy.length, 1, 'counter increment has one temporary');
        assert.ok(copy[0].index < write.index, 'increment temporary is assigned first');
        assert.equal((tail.slice(0, copy[0].index).match(/\{/g) ?? []).length, (tail.slice(0, copy[0].index).match(/\}/g) ?? []).length, 'temporary increment is unconditional');
        const uses = tail.match(new RegExp(`\\b${rhs}\\b`, 'g')) ?? [];
        assert.equal(uses.length, 2, 'counter temporary cannot be changed elsewhere');
        rhs = bare(copy[0][1]);
      }
      const step = rhs.match(new RegExp(`^${counter}\\+(\\d+)$`));
      assert.ok(step, 'loop needs a positive constant increment');
      noCounterWrites(rest, counter);
      const scalar = code.slice(0, m.index).match(new RegExp(`var ${counter} : ([iu]32)`))?.[1];
      assert.ok(scalar, 'counter has an explicit integer type');
      counts.push(extent(counter, condition, initial(code, m.index, counter), Number(step[1]), scalar));
    }
  }
  return counts;
}

function bindingType(declaration) {
  if (declaration.space === 'uniform') return 'uniform';
  if (declaration.type === 'sampler') return 'sampler';
  if (declaration.type === 'texture_2d<f32>') return 'sampled';
  const image = declaration.type.match(/^texture_storage_2d<(\w+),\s*(\w+)>$/);
  if (image) { assert.equal(image[2], 'write', 'storage images are write-only'); return `image:${image[1]}`; }
  if (declaration.space?.startsWith('storage,')) {
    const element = declaration.type.match(/^array<(atomic<u32>|u32|vec4<f32>)>$/)?.[1];
    assert.ok(element, 'storage buffer has the exact supported element layout');
    const format = element === 'vec4<f32>' ? 'float4' : 'u32';
    if (declaration.space === 'storage,read') {
      assert.notEqual(element, 'atomic<u32>', 'atomics require read_write access');
      return `readBuffer:${format}`;
    }
    if (declaration.space === 'storage,read_write') return `${element === 'atomic<u32>' ? 'atomicBuffer' : 'writeBuffer'}:${format}`;
  }
  assert.fail(`unknown binding ${JSON.stringify(declaration)}`);
}
function uniformSize(code, name) {
  const body = code.match(new RegExp(`struct ${name}\\s*\\{([^]*?)\\};`))?.[1];
  assert.ok(body, `missing uniform structure ${name}`);
  let offset = 0, alignment = 1;
  const offsets = {};
  const fieldPattern = /(?:@align\((\d+)\)\s*)?(\w+)\s*:\s*(?:vec(\d)<[iuf]32>|[iuf]32)\s*,/g;
  assert.equal(body.replace(fieldPattern, '').trim(), '', 'unparsed uniform field or layout attribute');
  for (const [, explicit, field, vector] of body.matchAll(fieldPattern)) {
    const natural = vector ? (Number(vector) === 2 ? 8 : 16) : 4, align = Number(explicit ?? natural);
    assert.ok(align >= natural);
    offset = Math.ceil(offset / align) * align;
    offsets[field.replace(/_\d+$/, '')] = offset;
    offset += (Number(vector) || 1) * 4;
    alignment = Math.max(alignment, align);
  }
  return { size: Math.ceil(offset / alignment) * alignment, offsets };
}

export function checkProgram(code, pass, tier, resources) {
  const actual = [];
  for (const [, attributes, space, , type] of code.matchAll(/((?:@(?:binding|group)\(\s*\d+\s*\)\s*){2})var(?:<([^>]+)>)?\s+(\w+)\s*:\s*([^;]+);/g)) {
    const group = Number(attributes.match(/@group\(\s*(\d+)\s*\)/)?.[1]), binding = Number(attributes.match(/@binding\(\s*(\d+)\s*\)/)?.[1]);
    const kind = bindingType({ space: space?.replaceAll(' ', ''), type: type.trim() });
    actual.push(`${group}:${binding}:${kind}`);
    if (kind === 'uniform') {
      const { size, offsets } = uniformSize(code, type.trim());
      assert.equal(size, binding === 0 ? 192 : 32, `${pass.stem}: uniform byte size`);
      if (binding === 0) assert.equal(offsets.sceneAttachmentSize, 160, 'scene extent CPU/shader offset');
    }
  }
  const expected = ['0:0:uniform'];
  if (pass.sampler) expected.push('0:1:sampler');
  if (pass.reduction) expected.push('0:2:uniform');
  for (const b of pass.bindings) {
    if (b.kind === 't') expected.push(`0:${3 + b.binding}:sampled`);
    else if (b.kind === 'b') expected.push(`0:${12 + b.binding}:${b.access}:${resources.get(b.resource)?.[tier]}`);
    else {
      const f = resources.get(aliases[b.resource] ?? b.resource)?.[tier];
      assert.ok(formats[f], `missing ${tier} resource format: ${b.resource}`);
      expected.push(`0:${12 + b.binding}:image:${formats[f]}`);
    }
  }
  assert.equal(new Set(actual.map((b) => b.split(':').slice(0, 2).join(':'))).size, actual.length, 'duplicate resource binding');
  assert.deepEqual(actual.sort(), expected.sort(), `${pass.stem}/${tier}: emitted bindings/formats must equal fsr31.hpp`);
  const workgroup = code.match(/@workgroup_size\(\s*(\d+),\s*(\d+),\s*(\d+)\)/);
  assert.ok(workgroup, 'compute workgroup is present');
  assert.deepEqual(workgroup.slice(1).map(Number), pass.workgroup, 'workgroup size equals CPU table');
  return { bindings: actual.length, loopBounds: checkLoops(code) };
}
