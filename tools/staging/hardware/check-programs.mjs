// SPDX-License-Identifier: MIT
// Creates a pipeline from every staged program on the real adapter and refuses missing, damaged and extra ones by name.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { copyFileSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { crc32 } from 'node:zlib';
import { digest, fresh, json, model, save } from './check-native.mjs';
import { open, pageOf, visit } from './check-web.mjs';

const extensions = { d3d12: 'dxil', vulkan: 'spv', webgpu: 'wgsl' };
const sum = bytes => crc32(bytes).toString(16);

// ---- What a WGSL program declares. The other two backends read this from the compiled form in C++.
const entries = /@(vertex|fragment|compute)\b[^{;]*?\bfn\s+(\w+)\s*\(((?:[^()]|\([^()]*\))*)\)\s*(?:->\s*([^{]+))?\{/g;
function links(text, code) {
  const fields = [...text.matchAll(/((?:@\w+(?:\([^)]*\))?\s*)*)(?:(\w+)\s*:\s*)?([\w<>]+)/g)];
  const result = [];
  let depth = false;
  for (const [, attributes, , type] of fields) {
    if (/frag_depth/.test(attributes)) depth = true;
    const place = /@location\((\d+)\)/.exec(attributes);
    if (place) {
      const flat = /@interpolate\(([^)]*)\)/.exec(attributes)?.[1].replace(/\s/g, '') ?? '';
      result.push({ location: Number(place[1]), type, way: flat.replace(/^perspective(,center)?$/, '') });
      continue;
    }
    const body = new RegExp('\\bstruct\\s+' + type + '\\s*\\{([^}]*)\\}').exec(code);
    if (body && !/@builtin/.test(attributes)) {
      const inner = links(body[1].replace(/,\s*$/, ''), code);
      result.push(...inner.list);
      depth ||= inner.depth;
    }
  }
  return { list: result, depth };
}
function layout(space, type, plain) {
  if (space) {
    const [kind, access] = space.replace(/\s/g, '').split(',');
    return { buffer: { type: kind === 'uniform' ? 'uniform' : access === 'read_write' ? 'storage' : 'read-only-storage' } };
  }
  if (type === 'sampler') return { sampler: { type: plain ? 'non-filtering' : 'filtering' } };
  if (type === 'sampler_comparison') return { sampler: { type: 'comparison' } };
  const [, shape, inner = ''] = /^(texture\w+?)(?:<(.+)>)?$/.exec(type) ?? assert.fail('Unknown binding type ' + type);
  const size = /[123]d/.exec(shape)?.[0] ?? 'cube', viewDimension = (/cube/.test(shape) ? 'cube' : size) + (/array/.test(shape) ? '-array' : '');
  if (shape.startsWith('texture_storage')) {
    const [format, access] = inner.split(',');
    return { storageTexture: { format, viewDimension, access: { write: 'write-only', read: 'read-only', read_write: 'read-write' }[access] } };
  }
  const multisampled = shape.includes('multisampled');
  const sampleType = shape.includes('depth') ? 'depth' : { f32: multisampled ? 'unfilterable-float' : 'float', u32: 'uint', i32: 'sint' }[inner];
  return { texture: { sampleType, viewDimension, multisampled } };
}
export function readWgsl(name, code) {
  code = code.replace(/\/\/.*$/gm, '').replace(/\/\*[^]*?\*\//g, '');
  const found = [...code.matchAll(entries)];
  assert.equal(found.length, 1, 'Damaged program ' + name + ': expected one entry point, found ' + found.length);
  const [, stage, , inputs, outputs = ''] = found[0];
  const into = links(inputs, code), out = links(outputs, code);
  const globals = [...code.matchAll(/((?:@(?:binding|group)\(\d+\)\s*){2})var\s*(?:<([^>]+)>)?\s*(\w+)\s*:\s*([^;=]+);/g)];
  // Depth cannot be filtered, so a sampler that reads it has another type.
  const depths = new Set(globals.filter(([, , , , type]) => type.startsWith('texture_depth')).map(([, , , id]) => id));
  const plain = new Set([...code.matchAll(/\btexture(?:Sample|Gather)\w*\(\(*(\w+)\)*\s*,\s*\(*(\w+)/g)].filter(([, texture]) => depths.has(texture)).map(([, , sampler]) => sampler));
  const slots = globals.map(([, where, space, id, type]) => ({
    group: Number(/group\((\d+)/.exec(where)[1]), binding: Number(/binding\((\d+)/.exec(where)[1]), ...layout(space, type.replace(/\s/g, ''), plain.has(id)) }));
  return { name, code, stage, inputs: into.list, outputs: out.list, depth: out.depth, slots };
}
const feeds = (vertex, fragment) => fragment.inputs.every(a =>
  vertex.outputs.some(b => a.location === b.location && a.type === b.type && a.way === b.way));
export function pair(program, programs) {
  if (program.stage !== 'fragment') return undefined;
  const vertex = programs.filter(other => other.stage === 'vertex' && feeds(other, program)).sort((a, b) => a.outputs.length - b.outputs.length)[0];
  assert(vertex, 'No listed vertex program feeds ' + program.name);
  return vertex.name;
}

// This runs in Chromium. The layouts are explicit, so that the device compares them with the program.
async function createAll(adapter, { programs, narrow }) {
  const device = await adapter.requestDevice({ requiredFeatures: [...adapter.features],
    requiredLimits: Object.fromEntries(Object.keys(Object.getPrototypeOf(adapter.limits)).filter(key => typeof adapter.limits[key] === 'number')
      .map(key => [key, adapter.limits[key]])) });
  const errors = [], refused = [], made = [];
  device.addEventListener('uncapturederror', event => errors.push(event.error.message));
  device.lost.then(info => { if (info.reason !== 'destroyed') errors.push('Device lost ' + info.message); });
  const modules = new Map();
  const moduleOf = async program => {
    if (!modules.has(program.name)) modules.set(program.name, (async () => {
      device.pushErrorScope('validation');
      const module = device.createShaderModule({ label: program.name, code: program.code });
      const error = await device.popErrorScope();
      if (error) throw new Error(error.message);
      return module;
    })());
    return modules.get(program.name);
  };
  const byName = new Map(programs.map(program => [program.name, program]));
  const create = async program => {
    const first = program.vertex ? byName.get(program.vertex) : program, stages = first === program ? [program] : [first, program];
    const groups = [];
    for (const stage of stages) for (const slot of stage === byName.get(narrow) ? stage.slots.slice(0, -1) : stage.slots) {
      const { group, ...entry } = slot, list = groups[group] ??= [], bit = GPUShaderStage[stage.stage.toUpperCase()];
      const same = list.find(other => other.binding === entry.binding);
      if (same) same.visibility |= bit;
      else list.push({ ...entry, visibility: bit });
    }
    device.pushErrorScope('validation');
    const layout = device.createPipelineLayout({ bindGroupLayouts: Array.from(groups, entries => device.createBindGroupLayout({ entries: entries ?? [] })) });
    const error = await device.popErrorScope();
    if (error) throw new Error(error.message);
    const [module, second] = await Promise.all(stages.map(moduleOf));
    if (program.stage === 'compute') return await device.createComputePipelineAsync({ layout, compute: { module } });
    const formats = { f32: 'float32', u32: 'uint32', i32: 'sint32' };
    const wide = type => { const [, size, kind] = /^(?:vec(\d)<)?(\w+?)>?$/.exec(type); return formats[kind] + (size ? 'x' + size : ''); };
    const attributes = first.inputs.map((link, i) => ({ shaderLocation: link.location, offset: 16 * i, format: wide(link.type) }));
    const targets = [];
    // A target may not have more components than the program writes.
    const target = type => ({ 1: 'r', 2: 'rg', 3: 'rg', 4: 'rgba' })[/^vec(\d)/.exec(type)?.[1] ?? 1] + (/u32/.test(type) ? '32uint' : /i32/.test(type) ? '32sint' : '16float');
    if (second) for (const link of program.outputs) targets[link.location] = { format: target(link.type) };
    return await device.createRenderPipelineAsync({ layout,
      vertex: { module, buffers: attributes.length ? [{ arrayStride: 16 * attributes.length, attributes }] : [] },
      fragment: second && { module: second, targets: Array.from(targets, target => target ?? null) },
      depthStencil: !second || program.depth || !targets.length ? { format: 'depth32float', depthWriteEnabled: true, depthCompare: 'always' } : undefined });
  };
  let next = 0;
  await Promise.all(Array.from({ length: 4 }, async () => {
    for (let i; (i = next++) < programs.length;) try {
      await create(programs[i]);
      made.push(programs[i].name);
    } catch (error) {
      refused.push([programs[i].name, error.message]);
    }
  }));
  await device.queue.onSubmittedWorkDone();
  device.destroy();
  return { made, refused, errors };
}

// ---- Three devices behind one call. Returns the exit state and what was said.
function native(program, folder, list, out, narrow) {
  const file = join(out, 'list.txt');
  writeFileSync(file, list.join('\n') + '\n');
  // Only a program that hangs should meet this limit. Without the driver's cache all programs take about 100 s.
  const run = spawnSync(program, ['programs', folder, file, ...narrow ? [narrow] : []],
    { cwd: out, timeout: 300_000, killSignal: 'SIGKILL', encoding: 'utf8', windowsHide: true, maxBuffer: 1 << 26 });
  if (run.error) throw run.error;
  return { status: run.status, log: run.stdout, errors: run.stderr };
}
async function browser(page, port, folder, list, texts, narrow) {
  const programs = [];
  try {
    for (const name of list) {
      let code = texts?.get(name);
      if (!code) try { code = readFileSync(join(folder, name), 'utf8'); } catch { throw new Error('Missing program ' + name); }
      programs.push(readWgsl(name, code));
    }
    for (const program of programs) program.vertex = pair(program, programs);
  } catch (error) {
    return { status: 1, log: '', errors: error.message };
  }
  const { adapter } = await open(page, port);
  const { made, refused, errors } = await adapter.evaluate(createAll, { programs, narrow });
  const log = ['Hardware adapter ' + model];
  for (const { name, code, stage, slots, vertex } of programs.filter(program => made.includes(program.name))) {
    log.push(`Program ${name} ${sum(Buffer.from(texts?.get(name) ?? readFileSync(join(folder, name))))} ${stage} ${slots.length} bindings${vertex ? ' with ' + vertex : ''}`);
    for (const { group, binding, ...kind } of slots) log.push(`Binding ${name} ${group} ${binding} ${Object.entries(kind).map(([a, b]) => a + ':' + Object.values(b).join(',')).join()} 1`);
  }
  log.push(`Created ${made.length} programs`);
  return { status: errors.length || refused.length ? 1 : 0, log: log.join('\n') + '\n',
    errors: [...errors, ...refused.map(([name, why]) => 'Refused program ' + name + ': ' + why)].join('\n') };
}

export function checkLog(log, list, read) {
  const lines = log.trim().split(/\r?\n/), rows = new Map();
  assert.deepEqual(lines.filter(line => line.startsWith('Hardware adapter ')), ['Hardware adapter ' + model], 'Wrong or missing adapter');
  for (const line of lines) {
    const made = /^Program (\S+) ([0-9a-f]+) (compute|vertex|fragment) (\d+) bindings/.exec(line);
    if (made) rows.set(made[1], { sum: made[2], stage: made[3], count: Number(made[4]), bindings: [] });
    const bound = /^Binding (\S+) (.*)$/.exec(line);
    if (bound) rows.get(bound[1]).bindings.push(bound[2]);
  }
  assert.deepEqual([...rows.keys()].sort(), [...list].sort(), 'Not every staged program was created');
  for (const [name, row] of rows) {
    assert.equal(row.sum, sum(read(name)), 'The device received other bytes of ' + name);
    assert.equal(new Set(row.bindings).size, row.count, 'Missing or repeated binding of ' + name);
  }
  return rows;
}
// The build writes one rule for each program of the recipe.
export function readRecipe(text, extension) {
  return new Set([...text.matchAll(new RegExp('[\\\\/]([\\w.-]+\\.' + extension + ')\\b', 'g'))].map(([, name]) => name));
}
export function checkRecipe(staged, recipe) {
  const extra = staged.filter(name => !recipe.has(name));
  assert.deepEqual(extra, [], 'Staged without a recipe: ' + extra.join(', '));
}
// Few programs that are quick to create. A player stages what its host asks for, so it can lack the first group.
export function groupOf(list, extension) {
  const groups = [['focus-half', 'hud-ps', 'hud-vs'], ['resolve-ps', 'resolve-vs']].map(group => group.map(name => name + '.' + extension));
  return groups.find(group => group.every(name => list.includes(name))) ?? assert.fail('No small group of programs in the folder');
}
const refusal = (result, text) => {
  assert.notEqual(result.status, 0, 'Accepted ' + text);
  const line = result.errors.split(/\r?\n/).find(line => line.startsWith(text));
  assert(line, 'Expected "' + text + '" and got ' + result.errors);
  return line.replace(/\s+/g, ' ').slice(0, 160);
};

async function check({ api, program, staged, recipe, out }) {
  const extension = extensions[api], folder = resolve(staged), root = fresh(out);
  const list = readdirSync(folder).filter(name => name.endsWith('.' + extension)).sort();
  assert(list.length, 'No staged programs in ' + folder);
  const recipes = readRecipe(readFileSync(recipe, 'utf8'), extension);
  checkRecipe(list, recipes);
  assert.throws(() => checkRecipe([...list, 'nobody.' + extension], recipes), /nobody/);
  const use = async (create, texts = new Map()) => {
    const all = [...list, ...texts.keys()];
    const result = await create(folder, all);
    save(root, 'programs.log', result.log);
    save(root, 'errors.log', result.errors);
    assert.equal(result.status, 0, 'Refused programs\n' + result.errors.slice(0, 4000));
    const read = name => texts.has(name) ? Buffer.from(texts.get(name)) : readFileSync(join(folder, name));
    const rows = checkLog(result.log, all, read);
    console.log('Hardware adapter ' + model);
    for (const [name, row] of rows) console.log(`Created ${name} ${digest(read(name))} ${row.stage} ${row.bindings.length} bindings on ${api}`);
    console.log(`Created all ${rows.size} programs on ${api}. ${recipes.size} programs have a recipe.`);
    // The same small family again, once whole and then with one mistake at a time.
    const small = groupOf(list, extension), target = small[0];
    const broken = join(root, 'broken');
    const restore = () => { mkdirSync(broken, { recursive: true }); for (const name of small) copyFileSync(join(folder, name), join(broken, name)); };
    restore();
    checkLog((await create(broken, small)).log, small, read);
    rmSync(join(broken, target));
    console.log(`Refused a missing file on ${api}: ` + refusal(await create(broken, small), 'Missing program ' + target));
    const bytes = readFileSync(join(folder, target));
    writeFileSync(join(broken, target), bytes.subarray(0, bytes.length >> 1 & ~3));
    console.log(`Refused a cut file on ${api}: ` + refusal(await create(broken, small), 'Damaged program ' + target));
    const other = Buffer.from(bytes);
    if (api === 'webgpu') other.write('?', other.lastIndexOf('return'));
    else if (api === 'vulkan') other.writeUInt32LE(0, 20 + 4 * (other.readUInt32LE(20) >>> 16));
    else other[other.length >> 1] ^= 1;
    writeFileSync(join(broken, target), other);
    console.log(`Refused a changed file on ${api}: ` + refusal(await create(broken, small), (api === 'vulkan' ? 'Damaged' : 'Refused') + ' program ' + target));
    restore();
    if (api !== 'vulkan') // A driver of Vulkan does not compare. The validation layer does.
      console.log(`Refused a missing binding on ${api}: ` + refusal(await create(broken, small, target), 'Refused program ' + target));
    checkLog((await create(broken, small)).log, small, read);
    console.log(`Created the restored files on ${api}`);
    rmSync(broken, { recursive: true });
    json(root, 'programs.json', { api, adapter: model, recipe: recipes.size, programs: Object.fromEntries([...rows].map(([name, row]) =>
      [name, { sha256: digest(read(name)), stage: row.stage, bindings: row.bindings }])) });
  };
  if (api !== 'webgpu') return await use((where, names, narrow) => native(resolve(program), where, names, root, narrow));
  await visit(pageOf(program), async (chromium, port) => {
    const page = await chromium.newPage(), { adapter } = await open(page, port);
    const texts = new Map(await adapter.evaluate(async () => {
      const factory = (await import(location.origin + '/indexed.js')).default, module = await factory({ preinitializedWebGPUDevice: null }), texts = [];
      for (let i = 0, at; (at = module._hardware_text(i)); ++i) texts.push([`text-${i}`, module.UTF8ToString(at)]);
      return texts;
    }));
    assert.equal(texts.size, 3, 'Missing programs that the library holds as text');
    await use((where, names, narrow) => browser(page, port, where, names, texts, narrow), texts);
  });
}

function selfTest() {
  const code = `struct A_0 { @location(0) a:vec2<f32>, @interpolate(flat) @location(2) b:u32, };
struct B_0 { @builtin(position) p:vec4<f32>, @location(0) a:vec2<f32>, @interpolate(flat) @location(2) b:u32, @location(1) c:f32, };
@binding(1) @group(2) var<storage,read> list_0:array<vec4<u32>>;
@binding(3) @group(0) var picture_0:texture_storage_2d<rgba16float,write>;
@binding(4) @group(0) var depth_0:texture_depth_2d_array;
@binding(5) @group(0) var nearest_0:sampler;
`;
  const vertex = readWgsl('v', code + '@vertex\nfn vs(@location(4) x:vec3<f32>, @builtin(vertex_index) i:u32) -> B_0\n{\n}');
  const fragment = readWgsl('f', code + '@fragment\nfn ps(x:A_0, @builtin(position) p:vec4<f32>) -> @location(1) vec4<f32>\n{\n}');
  const compute = readWgsl('c', code + '@compute\n@workgroup_size(8, 8, 1)\nfn cs(@builtin(global_invocation_id) id:vec3<u32>)\n{\n _ = (textureGather((depth_0),(nearest_0),(uv).xy,0u));\n}');
  assert.deepEqual(vertex.inputs, [{ location: 4, type: 'vec3<f32>', way: '' }]);
  assert.deepEqual(fragment.inputs.map(link => link.location), [0, 2]);
  assert.deepEqual(fragment.outputs.map(link => link.location), [1]);
  assert.deepEqual([compute.inputs, compute.outputs], [[], []]);
  assert.deepEqual(compute.slots, [{ group: 2, binding: 1, buffer: { type: 'read-only-storage' } },
    { group: 0, binding: 3, storageTexture: { format: 'rgba16float', viewDimension: '2d', access: 'write-only' } },
    { group: 0, binding: 4, texture: { sampleType: 'depth', viewDimension: '2d-array', multisampled: false } },
    { group: 0, binding: 5, sampler: { type: 'non-filtering' } }]);
  assert.equal(pair(fragment, [vertex, fragment, compute]), 'v');
  assert.throws(() => pair({ ...fragment, inputs: [{ location: 7, type: 'f32', way: '' }] }, [vertex]), /feeds f/);
  assert.throws(() => readWgsl('cut', code), /Damaged program cut/);
  const bytes = Buffer.from('abc'), log = `Hardware adapter ${model}\nProgram a.spv ${sum(bytes)} compute 1 bindings\nBinding a.spv 0 1 7 1\n`;
  checkLog(log, ['a.spv'], () => bytes);
  for (const [wrong, list, read, why] of [[log.replace(model, 'WARP'), ['a.spv'], bytes, /adapter/], [log, ['a.spv', 'b.spv'], bytes, /Not every/],
    [log, ['a.spv'], Buffer.from('abd'), /other bytes/], [log.replace(/Binding.*\n/, ''), ['a.spv'], bytes, /binding of/]])
    assert.throws(() => checkLog(wrong, list, () => read), why);
  const recipe = readRecipe('build device\\shaders\\a.spv | b', 'spv');
  checkRecipe(['a.spv'], recipe);
  assert.throws(() => checkRecipe(['a.spv', 'b.spv'], recipe), /b\.spv/);
  assert.equal(groupOf(['a.spv', 'hud-ps.spv', 'resolve-ps.spv', 'resolve-vs.spv'], 'spv')[0], 'resolve-ps.spv');
  assert.throws(() => groupOf(['a.spv'], 'spv'), /No small group/);
  assert.throws(() => refusal({ status: 0, errors: '' }, 'Missing'), /Accepted/);
  assert.throws(() => refusal({ status: 1, errors: 'Missing program b' }, 'Missing program a'), /Expected/);
  console.log('Passed synthetic hardware program, layout, recipe and refusal checks.');
}

const usage = 'node check-programs.mjs --api <d3d12|vulkan|webgpu> --program <indexed.exe or web build> --staged <shader directory> ' +
  '--recipe <build.ninja> --out <new-directory>\nnode check-programs.mjs --self-test';
if (import.meta.main) {
  try {
    const { values } = parseArgs({ options: { api: { type: 'string' }, program: { type: 'string' }, staged: { type: 'string' },
      recipe: { type: 'string' }, out: { type: 'string' }, help: { type: 'boolean' }, 'self-test': { type: 'boolean' } } });
    if (values.help) console.log(usage);
    else if (values['self-test']) selfTest();
    else {
      assert(extensions[values.api] && values.program && values.staged && values.recipe && values.out, usage);
      await check(values);
    }
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}
