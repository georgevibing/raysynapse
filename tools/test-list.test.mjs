// A source test that no regular run names can go stale without a sign. Every test file of the repository must match
// a pattern in the Makefile, the list of text tests, a package script or a workflow.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFileSync, readdirSync} from 'node:fs';
import {matchesGlob, resolve} from 'node:path';
import test from 'node:test';
import {apart, shaderTests, textTests} from './run-tests.mjs';

const root = resolve(import.meta.dirname, '..');
const text = file => readFileSync(resolve(root, file), 'utf8');
const named = source => new Set(source.match(/[\w.*/-]+\.test\.mjs/g) ?? []);
const missing = (files, patterns) => files.filter(file => !patterns.some(pattern => matchesGlob(file, pattern)));

test('every test file belongs to a regular run', t => {
  let files;
  try {
    files = execFileSync('git', ['ls-files', '*.test.mjs'], {cwd: root, encoding: 'utf8'}).trim().split(/\r?\n/).filter(Boolean);
  } catch {
    return t.skip('This copy of the source has no Git history');
  }
  assert.ok(files.length > 100);
  const workflows = readdirSync(resolve(root, '.github/workflows')).map(name => '.github/workflows/' + name);
  const jobs = workflows.map(text).join('\n');
  assert.match(jobs, /"--test", \.\.\.shaderTests\]/, 'a job runs the whole list');
  const lint = textTests(), steps = [...named(jobs), ...shaderTests];
  const patterns = [...steps, ...named(['Makefile', 'package.json'].map(text).join('\n'))];
  assert.deepEqual(missing(files, [...patterns, ...lint]), []);
  assert.deepEqual(missing(['raysynapse/device/new.test.mjs'], patterns), ['raysynapse/device/new.test.mjs']);
  // The Makefile runs only on a manual start. So a CI job runs the test too, or the list states why none does.
  const local = names => missing(names, [...lint, ...steps]);
  assert.deepEqual(local(files).filter(file => !apart[file]?.trim()), []);
  assert.deepEqual(Object.keys(apart).filter(file => !files.includes(file)), [], 'remove the stale name');
  for (const [file, reason] of Object.entries(apart)) assert.equal(/step of its own/.test(reason), !local([file]).length, file);
  assert.ok(lint.includes('tools/scene-table.test.mjs'));
  // A test that compiles shaders skips where Slang is missing. Only the job that demands it shows that the test still passes.
  const compiles = files.filter(file => /shader-tools\.mjs|process\.env\.(?:RAYSYNAPSE_REQUIRE_SLANG|SLANGC)/.test(text(file)));
  // This one has Slang on the path in the job of the TypeScript package.
  assert.deepEqual(compiles.filter(file => file !== 'packages/raysynapse/pack-shaders.test.mjs').sort(), shaderTests.toSorted());
});

test('every shared test of the device belongs to a target', t => {
  let files;
  try {
    files = execFileSync('git', ['ls-files', 'raysynapse/device/tests/*-tests.cpp'], {cwd: root, encoding: 'utf8'}).trim().split(/\r?\n/).filter(Boolean);
  } catch {
    return t.skip('This copy of the source has no Git history');
  }
  assert.ok(files.length > 30);
  const list = text('raysynapse/CMakeLists.txt');
  const families = new Set([...list.matchAll(/foreach\(family IN ITEMS ([^)]+)\)/g)].flatMap(([, names]) => names.split(/\s+/)));
  const pictures = text('raysynapse/device/CMakeLists.txt');
  const unlisted = names => names.filter(file => {
    const [, picture] = file.match(/pictures\/([\w-]+)-tests\.cpp$/) ?? [];
    if (picture) return !new RegExp(`_raysynapse_compare_pipeline\\([\\w-]+ ${picture}\\)|tests/pictures/${picture}-tests\\.cpp`).test(pictures);
    const [, family] = file.match(/passes\/([\w-]+)-tests\.cpp$/) ?? [];
    return family && families.has(family) ? !list.includes(`raysynapse-${family}-schedule-tests`) : !list.includes(file.replace('raysynapse/', ''));
  });
  assert.deepEqual(unlisted(files), []);
  for (const file of ['raysynapse/device/tests/passes/new-tests.cpp', 'raysynapse/device/tests/pictures/new-tests.cpp', 'raysynapse/device/tests/pictures/ray-tests.cpp'])
    assert.deepEqual(unlisted([file]), [file]);
});

test('every test program of the engine that a build makes also runs with the others', () => {
  const unregistered = list => {
    const names = [...list.matchAll(/foreach\((\w+) IN ITEMS ([^)]+)\)([\s\S]*?)endforeach\(\)/g)]
      .map(([, name, items, body]) => ({name, items: items.trim().split(/\s+/), body}));
    const filled = pattern => [
      ...[...list.matchAll(pattern)].map(([, name]) => name).filter(name => !name.includes('$')),
      ...names.flatMap(({name, items, body}) => [...body.matchAll(pattern)].map(([, target]) => target)
        .filter(target => target.includes('${' + name + '}'))
        .flatMap(target => items.map(item => target.replace('${' + name + '}', item)))),
    ];
    const run = filled(/add_test\(NAME ([^\s)]+)/g), registered = new Set(run);
    assert.deepEqual(run.filter((name, at) => run.indexOf(name) !== at), [], 'CMake refuses a second test of the same name');
    return filled(/add_executable\(([^\s)]+)/g).filter(name => name.endsWith('-tests') && !registered.has(name));
  };
  const list = text('raysynapse/CMakeLists.txt');
  assert.deepEqual(unregistered(list), []);
  const without = list.replace(/(foreach\(test IN ITEMS[^)]*) raysynapse-fsr31-schedule-tests/, '$1');
  assert.notEqual(without, list);
  assert.deepEqual(unregistered(without), ['raysynapse-fsr31-schedule-tests']);
  assert.throws(() => unregistered(list.replace(/(foreach\(test IN ITEMS)/, '$1 raysynapse-fsr31-schedule-tests')), /second test/);
});
