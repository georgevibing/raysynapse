// The TypeScript package keeps up with the C++ headers, or one of these tests says what is missing.
//   node --test packages/raysynapse/bindings.test.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import test from 'node:test';
import { parseHeader } from '../../tools/digest.mjs';
import { modules } from './bindings.mjs';
import { generate, outputs, readModel, root } from './generate.mjs';

const source = (file) => readFileSync(join(root, file), 'utf8').replaceAll('\r\n', '\n');
const again = 'Run node packages/raysynapse/generate.mjs and commit the two files';
/** The headers, with one of them changed. */
const changed = (file, from, to) => (path) => {
  const text = source(path);
  if (path !== file) return text;
  assert.ok(text.includes(from), `${file} no longer has "${from}". Choose another line for this test`);
  return text.replace(from, () => to);
};

test('every public option and method is generated, bound or skipped with a reason', () => {
  for (const module of Object.values(modules)) assert.deepEqual(readModel(undefined, module).problems, []);
});

test('the field header stays in the public binding inventory', () => {
  const update = changed('raysynapse/device/field.hpp', 'struct FieldFrame {', 'struct NewField {};\nstruct FieldFrame {');
  assert.ok(readModel(update, modules.options).problems.some((why) => why.includes('NewField is new')));
});

test('the generated files are current', () => {
  const made = generate();
  for (const [file, text] of Object.entries(made)) assert.ok(text === source(file), `${file} is old. ${again}`);
});

const fog = 'raysynapse/device/fog.hpp', line = 'struct Fog {';
test('a new option reaches C++ and TypeScript with no other edit', () => {
  const made = generate(changed(fog, line, `${line}\n    // How brightly the test glows.\n    float testGlow = .25f;`));
  assert.match(made[outputs.options.cpp], /testGlow/);
  assert.match(made[outputs.options.ts], /How brightly the test glows\.\s+\* @defaultValue 0\.25\s+\*\/\s+testGlow: number;/);
});

test('an option of an unknown type, a new struct and a new method are named', () => {
  const problems = (from, to, file = fog) => readModel(changed(file, from, to)).problems.join('\n');
  assert.match(problems(line, `${line}\n    std::vector<int> testList;`), /Fog::testList has the type std::vector<int>/);
  const pipeline = 'raysynapse/device/pipeline.hpp', stage = 'raysynapse/stage/stage.hpp', quality = 'struct Quality {';
  assert.match(problems(quality, `struct TestExtra {\n    int a = 0;\n};\n${quality}`, pipeline), /TestExtra is new/);
  const method = '[[nodiscard]] bool animated(Model model) const {';
  assert.match(problems(method, `void testMethod(int a) {}\n    ${method}`, stage), /Stage::testMethod is new\. Bind it in packages\/raysynapse\/src/);
});

test('every skipped name has a reason', () => {
  const reason = (text, what) => assert.ok(typeof text === 'string' && text.length > 8, `${what} needs a reason in bindings.mjs`);
  const all = (what) => Object.values(modules).flatMap((module) => Object.values(module[what]));
  for (const { cpp, skip = {} } of all('structs')) for (const [name, why] of Object.entries(skip)) reason(why, `${cpp}::${name}`);
  for (const names of all('otherStructs')) for (const [name, why] of Object.entries(names)) reason(why, name);
  for (const { cpp, methods } of all('classes')) for (const [name, entry] of Object.entries(methods)) reason(entry.skip ?? entry.to ?? entry, `${cpp}::${name}`);
});

test('TypeScript calls the methods that the bridges have', () => {
  for (const [cpp, ts, type, part = 0, least = 40] of [['bridge.cpp', 'native.ts', 'NativeRenderer'], ['sound.cpp', 'sound.ts', 'NativeSounds'], ['input.cpp', 'input.ts', 'NativeDevices', 0, 20], ['input.cpp', 'input.ts', 'NativeActions', 1], ['save.cpp', 'save.ts', 'NativeSaves', 0, 13], ['save.cpp', 'save.ts', 'NativeSettings', 1, 9], ['navigation.cpp', 'navigation.ts', 'NativeWays', 0, 20], ['navigation.cpp', 'navigation.ts', 'NativeCrowd', 1, 15], ['navigation.cpp', 'volume.ts', 'NativeVolume', 2, 10], ['navigation.cpp', 'volume.ts', 'NativeFlock', 3, 10],
    ...['Form', 'Space', 'Walker', 'Car', 'Crack', 'Fragile', 'Pool', 'Bones', 'Doll'].map((type, part) => ['physics.cpp', 'physics.ts', `Native${type}`, part, 2]), ['animation.cpp', 'animation.ts', 'NativeMoves', 0, 3], ['animation.cpp', 'animation.ts', 'NativeActor', 1, 8],
    ...['Field', 'Plume', 'Effect', 'Trail'].map((type, part) => ['particles.cpp', 'particles.ts', `Native${type}`, part, 2])]) {
    const bridge = source(`packages/raysynapse/native/${cpp}`), script = source(`packages/raysynapse/src/${ts}`);
    const listed = bridge.split('#define METHOD(name)')[part + 1].split('\n').slice(1).join('\n');
    const inCpp = [...listed.matchAll(/METHOD\((\w+)\)/g)].map((m) => m[1]).sort();
    const block = script.slice(script.search(new RegExp(`export interface ${type} (?:extends Owned )?{`))).split('\n}')[0];
    const inTs = [...block.matchAll(/^ {2}(\w+)(?:\(|: Ask<)/gm)].map((m) => m[1]).sort();
    assert.ok(inCpp.length > least, `${type} has ${inCpp.length}`);
    assert.deepEqual(inTs, inCpp, type);
  }
});

test('what a sound call leaves out is the same in C++ and TypeScript', () => {
  const { members } = parseHeader(source('raysynapse/sound/sound.hpp'), 'sound.hpp').find((item) => item.name === 'Mixer'), script = source('packages/raysynapse/src/sound.ts');
  let compared = 0;
  for (const { name, signature } of members) {
    const { to } = { to: modules.sound.classes[0].methods[name], ...modules.sound.classes[0].methods[name] };
    if (typeof to !== 'string' || !to.startsWith('Sounds.')) continue;
    // The one that has the code. The others only show their types.
    const lines = [...script.matchAll(new RegExp(`^ {2}${name}\\(.*\\{.*$`, 'gm'))].map((m) => m[0]).join('\n');
    for (const [, parameter, value] of signature.matchAll(/float (\w+) = ([\d.]+)f?(?=[,)])/g)) {
      const own = lines.match(new RegExp(`\\b${parameter} = ([\\d.]+)`))?.[1] ?? script.match(/more as number \?\? ([\d.]+)/)[1]; // The second one is drive().
      assert.equal(Number(own), Number(value), `${name}: ${parameter}`);
      ++compared;
    }
  }
  assert.ok(compared > 8, `only ${compared} were compared`);
});

test('what an input call leaves out is the same in C++ and TypeScript', () => {
  const header = parseHeader(source('raysynapse/input/input.hpp'), 'input.hpp'), script = source('packages/raysynapse/src/input.ts');
  let compared = 0;
  for (const type of ['State', 'Actions'])
    for (const { name, signature } of header.find((item) => item.name === type).members)
      for (const [, parameter, value] of signature.matchAll(/(?:float|unsigned|bool) (\w+) = ([\w.]+?)f?(?=[,)])/g)) {
        const own = [...script.matchAll(new RegExp(`^ {2}${name}\\(.*\\{.*$`, 'gm'))].map((m) => m[0]).join('\n').match(new RegExp(`\\b${parameter} = ([\\w.]+)`))?.[1];
        if (name === 'bind') continue; // It takes a change or a list there.
        assert.equal(JSON.parse(own ?? 'null'), JSON.parse(value.replace(/^\./, '0.')), `${name}: ${parameter}`);
        ++compared;
      }
  assert.ok(compared > 5, `only ${compared} were compared`);
});
