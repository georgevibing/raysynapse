// SPDX-License-Identifier: MIT
// The package is tested the way a developer receives it: packed by npm, unpacked, then run.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { test } from 'node:test';
import { gunzipSync } from 'node:zlib';
import { assemble, pack } from './build.mjs';

const revision = 'e'.repeat(40);

// Write the files of a .tgz below a folder.
function unpack(archive, folder) {
  const bytes = gunzipSync(readFileSync(archive)), names = [];
  for (let at = 0; at + 512 <= bytes.length && bytes[at];) {
    const text = (start, length) => bytes.toString('utf8', at + start, at + start + length).replace(/\0.*$/s, '');
    const name = text(345, 155) ? `${text(345, 155)}/${text(0, 100)}` : text(0, 100), size = parseInt(text(124, 12).trim(), 8);
    if (bytes[at + 156] === 0x30 || bytes[at + 156] === 0) {
      mkdirSync(dirname(join(folder, name)), { recursive: true });
      writeFileSync(join(folder, name), bytes.subarray(at + 512, at + 512 + size));
      names.push(name);
    }
    at += 512 + Math.ceil(size / 512) * 512;
  }
  return names;
}

test('the packed package creates a pinned project with no checkout nearby', (t) => {
  const work = mkdtempSync(join(tmpdir(), 'create-'));
  t.after(() => rmSync(work, { recursive: true, force: true, maxRetries: 5 }));
  const made = assemble(join(work, 'staging'), { revision });
  assert.match(made.version, /^\d+\.\d+\.\d+/);
  const names = unpack(pack(made.folder), join(work, 'installed'));
  for (const name of ['package/index.mjs', 'package/create.mjs', 'package/pin.json', 'package/LICENSE', 'package/template/dev.mjs', 'package/template/gitignore',
    'package/template/models/robot.glb', 'package/template/host/web/support.js'])
    assert(names.includes(name), name);
  assert(!names.some((name) => /node_modules|\.test\.|build\.mjs/.test(name)), 'only what a new project needs is shipped');

  const run = (...args) => spawnSync(process.execPath, [join(work, 'installed/package/index.mjs'), ...args], { cwd: work, encoding: 'utf8' });
  let result = run('my-game');
  assert.equal(result.status, 0, result.stderr);
  assert.match(result.stdout, /Created My game[^]*eeeeeeeeeeee[^]*dev(\.cmd)? package/);
  const game = join(work, 'my-game');
  const settings = JSON.parse(readFileSync(join(game, 'raysynapse.json'), 'utf8'));
  assert.deepEqual(settings, { title: 'My game', renderer: { repository: 'https://github.com/georgevibing/raysynapse.git', revision } });
  assert(!existsSync(join(game, 'raysynapse.local.json')));
  for (const file of ['dev', 'dev.cmd', 'dev.mjs', '.gitignore', 'main.cpp', 'CMakeLists.txt', 'models/robot.glb']) assert(existsSync(join(game, file)), file);
  // The same bytes as the template in this checkout.
  assert.deepEqual(readFileSync(join(game, 'main.cpp')), readFileSync(join(import.meta.dirname, '../../examples/starter/template/main.cpp')));

  result = run('my-game');
  assert.equal(result.status, 1);
  assert.match(result.stderr, /not empty/);
  result = run('other', '--repository', '../renderer', '--revision', 'f'.repeat(40));
  assert.equal(result.status, 0, result.stderr);
  assert.deepEqual(JSON.parse(readFileSync(join(work, 'other/raysynapse.json'), 'utf8')).renderer, { repository: '../renderer', revision: 'f'.repeat(40) });
  assert.equal(run().status, 1);
  assert.match(run('--help').stdout, /npm create raysynapse/);
});
