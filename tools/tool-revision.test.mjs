// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import test from 'node:test';
import { TOOL_REVISION as NODE_REVISION } from '../raysynapse/assets/tool-revision.mjs';
import { TOOL_REVISION as PACK_REVISION } from '../raysynapse/assets/pack.mjs';
import { TOOL_REVISION as BROWSER_REVISION } from '../examples/model-viewer/web/tool-revision.mjs';
import { checkToolRevision, parseCppRevision, REVISION_TARGETS } from './tool-revision.mjs';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { pathToFileURL } from 'node:url';

test('C++, Node and browser tool-revision constants agree and match package.json version', () => {
  const verified = checkToolRevision();
  const cpp = parseCppRevision(readFileSync(REVISION_TARGETS.cpp, 'utf8'));
  assert.equal(cpp, verified);
  assert.equal(NODE_REVISION, verified);
  assert.equal(PACK_REVISION, verified);
  assert.equal(BROWSER_REVISION, verified);
  assert.match(verified, /^raysynapse \d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?$/);
});

test('packs can be written and levels read without installed packages', () => {
  const folder = mkdtempSync(join(tmpdir(), 'pack-writers-'));
  try {
    const writers = ['raysynapse/assets/pack.mjs', 'raysynapse/animation/pack.mjs', 'raysynapse/animation/level.mjs'], seen = new Set();
    const copy = (file) => {
      if (seen.has(file)) return;
      seen.add(file);
      const source = readFileSync(new URL('../' + file, import.meta.url), 'utf8');
      mkdirSync(join(folder, dirname(file)), { recursive: true });
      writeFileSync(join(folder, file), source);
      for (const [, name] of source.matchAll(/^(?:import|export)[^;]*? from '([^']+)'/gm))
        if (name.startsWith('.')) copy(join(dirname(file), name).replaceAll('\\', '/'));
        else assert(name.startsWith('node:'), `${file} needs the package ${name}`);
    };
    writers.forEach(copy);
    assert(seen.has('raysynapse/assets/levels.mjs'));
    const code = writers.map((file) => `await import(${JSON.stringify(pathToFileURL(join(folder, file)).href)});`).join('');
    const run = spawnSync(process.execPath, ['--input-type=module', '-e', code], { cwd: folder, encoding: 'utf8' });
    assert.equal(run.status, 0, run.stderr);
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});
