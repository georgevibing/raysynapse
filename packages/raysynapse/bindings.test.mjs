// The TypeScript package keeps up with the C++ headers, or one of these tests says what is missing.
//   node --test packages/raysynapse/bindings.test.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import test from 'node:test';
import { classes, otherStructs, structs } from './bindings.mjs';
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
  assert.deepEqual(readModel().problems, []);
});

test('the generated files are current', () => {
  const made = generate();
  for (const [file, text] of Object.entries(made)) assert.ok(text === source(file), `${file} is old. ${again}`);
});

const fog = 'engine/device/fog.hpp', line = 'struct Fog {';
test('a new option reaches C++ and TypeScript with no other edit', () => {
  const made = generate(changed(fog, line, `${line}\n    // How brightly the test glows.\n    float testGlow = .25f;`));
  assert.match(made[outputs.cpp], /testGlow/);
  assert.match(made[outputs.ts], /How brightly the test glows\.\s+\* @defaultValue 0\.25\s+\*\/\s+testGlow: number;/);
});

test('an option of an unknown type, a new struct and a new method are named', () => {
  const problems = (from, to, file = fog) => readModel(changed(file, from, to)).problems.join('\n');
  assert.match(problems(line, `${line}\n    std::vector<int> testList;`), /Fog::testList has the type std::vector<int>/);
  const pipeline = 'engine/device/pipeline.hpp', stage = 'engine/stage/stage.hpp', quality = 'struct Quality {';
  assert.match(problems(quality, `struct TestExtra {\n    int a = 0;\n};\n${quality}`, pipeline), /TestExtra is new/);
  const method = '[[nodiscard]] bool animated(Model model) const {';
  assert.match(problems(method, `void testMethod(int a) {}\n    ${method}`, stage), /Stage::testMethod is new\. Bind it in packages\/raysynapse\/src/);
});

test('every skipped name has a reason', () => {
  const reason = (text, what) => assert.ok(typeof text === 'string' && text.length > 8, `${what} needs a reason in bindings.mjs`);
  for (const { cpp, skip = {} } of structs) for (const [name, why] of Object.entries(skip)) reason(why, `${cpp}::${name}`);
  for (const names of Object.values(otherStructs)) for (const [name, why] of Object.entries(names)) reason(why, name);
  for (const { cpp, methods } of classes) for (const [name, entry] of Object.entries(methods)) reason(entry.skip ?? entry.to ?? entry, `${cpp}::${name}`);
});

test('TypeScript calls the methods that the bridge has', () => {
  const bridge = source('packages/raysynapse/native/bridge.cpp'), native = source('packages/raysynapse/src/native.ts');
  const listed = bridge.slice(bridge.indexOf('#define METHOD(name)')).split('\n').slice(1).join('\n');
  const inCpp = [...listed.matchAll(/METHOD\((\w+)\)/g)].map((m) => m[1]).sort();
  const block = native.slice(native.indexOf('export interface NativeRenderer {')).split('\n}')[0];
  const inTs = [...block.matchAll(/^ {2}(\w+)\(/gm)].map((m) => m[1]).sort();
  assert.ok(inCpp.length > 50);
  assert.deepEqual(inTs, inCpp);
});
