// SPDX-License-Identifier: MIT
// The package is tested the way a developer receives it: packed by npm, unpacked, then run.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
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
  for (const name of ['package/index.mjs', 'package/create.mjs', 'package/pin.json', 'package/LICENSE', 'package/NOTICES.md', 'package/template/dev.mjs', 'package/template/gitignore',
    'package/template/models/robot.glb', 'package/template/host/web/support.js', 'package/api/index.md', 'package/api/stage.md', 'package/recipes/index.md', 'package/recipes/animation-graph.md'])
    assert(names.includes(name), name);
  assert(!names.some((name) => /node_modules|\.test\.|build\.mjs|\.raysynapse-assembly/.test(name)), 'only what a new project needs is shipped');

  const run = (...args) => spawnSync(process.execPath, [join(work, 'installed/package/index.mjs'), ...args], { cwd: work, encoding: 'utf8' });
  let result = run('my-game');
  assert.equal(result.status, 0, result.stderr);
  assert.match(result.stdout, /Created My game[^]*eeeeeeeeeeee[^]*dev(\.cmd)? package/);
  const game = join(work, 'my-game');
  const settings = JSON.parse(readFileSync(join(game, 'raysynapse.json'), 'utf8'));
  assert.deepEqual(settings, { title: 'My game', renderer: { repository: 'https://github.com/georgevibing/raysynapse.git', revision } });
  assert(!existsSync(join(game, 'raysynapse.local.json')));
  const credits = readFileSync(join(game, 'RAYSYNAPSE.md'), 'utf8');
  assert.match(credits, /MIT License/);
  assert.match(credits, /\]\(fonts\/OFL\.txt\)/);
  for (const file of ['dev', 'dev.cmd', 'dev.mjs', '.gitignore', 'main.cpp', 'CMakeLists.txt', 'models/robot.glb', '.raysynapse/api/index.md', '.raysynapse/recipes/index.md'])
    assert(existsSync(join(game, file)), file);
  // Offline ./dev docs works immediately in a packed standalone game without fetching the pinned revision.
  const docsRun = (...args) => spawnSync(process.execPath, [join(game, 'dev.mjs'), 'docs', ...args], { cwd: game, encoding: 'utf8' });
  const dIdx = docsRun('--json');
  assert.equal(dIdx.status, 0, dIdx.stderr);
  const dIdxJson = JSON.parse(dIdx.stdout);
  assert.equal(dIdxJson.ok, true);
  assert.equal(dIdxJson.kind, 'index');
  assert(dIdxJson.modules.includes('stage') && dIdxJson.recipes.includes('animation-graph'));
  const dMod = docsRun('stage', '--json');
  assert.equal(dMod.status, 0, dMod.stderr);
  assert.equal(JSON.parse(dMod.stdout).kind, 'module');
  const dSym = docsRun('setSunCascades', '--json');
  assert.equal(dSym.status, 0, dSym.stderr);
  const dSymJson = JSON.parse(dSym.stdout);
  assert.equal(dSymJson.kind, 'symbol');
  assert(dSymJson.content.includes('setSunCascades'));
  const dMiss = docsRun('totallyFakeSymbolName', '--json');
  assert.equal(dMiss.status, 1);
  assert.equal(JSON.parse(dMiss.stdout).problems[0].code, 'RS-DOCS-NOT-FOUND');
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

const checkoutRoot = resolve(import.meta.dirname, '../..');

test('assembling never removes a folder it did not write', (t) => {
  const work = mkdtempSync(join(tmpdir(), 'create-'));
  t.after(() => rmSync(work, { recursive: true, force: true, maxRetries: 5 }));
  const refused = (output, reason) => assert.throws(() => assemble(output, { revision }), reason, output);
  // Somebody's folder, with or without files that look like a package.
  const mine = join(work, 'mine');
  mkdirSync(join(mine, 'deep'), { recursive: true });
  writeFileSync(join(mine, 'deep/save.txt'), 'mine');
  refused(mine, /already holds deep, which this tool did not write or cannot verify\. Nothing was changed/);
  writeFileSync(join(mine, 'package.json'), JSON.stringify({ name: 'create-raysynapse' }));
  writeFileSync(join(mine, 'pin.json'), '{}');
  refused(mine, /already holds deep/);
  writeFileSync(join(mine, 'package.json'), JSON.stringify({ name: 'something-else' }));
  rmSync(join(mine, 'deep'), { recursive: true });
  refused(mine, /did not write/);
  assert.deepEqual(readdirSync(mine).sort(), ['package.json', 'pin.json']);
  writeFileSync(join(work, 'file'), 'a file');
  refused(join(work, 'file'), /is a file or a link/);
  assert.equal(readFileSync(join(work, 'file'), 'utf8'), 'a file');

  // The checkout, what holds it, and its source folders, by any spelling or link.
  const before = readdirSync(checkoutRoot).sort();
  for (const output of [checkoutRoot, join(checkoutRoot, '..'), join(checkoutRoot, 'packages/create-raysynapse/..', '..'), resolve(checkoutRoot, '/')])
    refused(output, /holds this checkout and is never replaced/);
  for (const output of ['packages/create-raysynapse', 'packages', 'examples/starter/template', 'raysynapse', 'never-created', 'out'])
    refused(join(checkoutRoot, output), /part of the source of this checkout[^]*below out/);
  const link = join(work, 'link');
  symlinkSync(checkoutRoot, link, 'junction');
  refused(link, /holds this checkout/);
  refused(join(link, 'packages'), /part of the source/);
  assert.deepEqual(readdirSync(checkoutRoot).sort(), before);
  assert(!existsSync(join(checkoutRoot, 'never-created')));
  assert(existsSync(join(import.meta.dirname, 'index.mjs')));
  assert.deepEqual(readdirSync(work).sort(), ['file', 'link', 'mine'], 'nothing is left beside a refused folder');
});

test('a second assembly replaces the first whole, and a failed one keeps it', (t) => {
  const work = mkdtempSync(join(tmpdir(), 'create-'));
  t.after(() => rmSync(work, { recursive: true, force: true, maxRetries: 5 }));
  const folder = join(work, 'nested/package'), pinned = () => JSON.parse(readFileSync(join(folder, 'pin.json'), 'utf8')).revision;
  mkdirSync(folder, { recursive: true }); // An empty folder is as good as none.
  assemble(folder, { revision });
  assert.equal(pinned(), revision);
  // The licence and the notices for the fonts travel with the package.
  assert.match(readFileSync(join(folder, 'LICENSE'), 'utf8'), /^MIT License/);
  const notices = readFileSync(join(folder, 'NOTICES.md'), 'utf8');
  assert.match(notices, /Noto Sans[^]*SIL Open Font License 1\.1\]\(template\/fonts\/OFL\.txt\)/);
  assert.doesNotMatch(notices, /examples\/starter\/template|\n## Optional CMake/);
  assert(existsSync(join(folder, 'template/fonts/OFL.txt')));
  assert(JSON.parse(readFileSync(join(folder, 'package.json'), 'utf8')).files.includes('NOTICES.md'));

  // npm must finish before the last good tarball or pin is replaced.
  const first = assemble(folder, { revision, version: '0.0.1', pack: true });
  const prior = readFileSync(first.archive);
  assert.throws(() => assemble(folder, { revision }), /Use --pack/);
  assert.throws(() => assemble(folder, { revision: 'c'.repeat(40), pack: true, beforeSwap: (stage) => {
    writeFileSync(join(stage, 'package.json'), '{');
  } }), /npm pack failed/);
  assert.deepEqual(readFileSync(first.archive), prior);
  assert.equal(pinned(), revision);
  const second = assemble(folder, { revision: 'd'.repeat(40), version: '0.0.2', pack: true });
  assert.equal(pinned(), 'd'.repeat(40));
  assert(!existsSync(first.archive) && existsSync(second.archive));

  // A failure while assembling leaves the last package complete and nothing beside it.
  assert.throws(() => assemble(folder, { revision, beforeSwap: () => { throw Error('The disk is full'); } }), /disk is full/);
  assert.equal(pinned(), 'd'.repeat(40));
  assert(existsSync(join(folder, 'template/main.cpp')) && existsSync(join(folder, 'index.mjs')));
  assert.throws(() => assemble(folder, { revision: 'main' }), /commit of this checkout is unknown|40 characters/);
  assert.deepEqual(readdirSync(join(work, 'nested')), ['package']);
  // A file somebody added to the package stops the next run instead of being deleted.
  writeFileSync(join(folder, 'notes.txt'), 'mine');
  assert.throws(() => assemble(folder, { revision }), /already holds notes\.txt/);
  assert.equal(readFileSync(join(folder, 'notes.txt'), 'utf8'), 'mine');
  assert.equal(pinned(), 'd'.repeat(40));
});

test('a nested addition, edit or link is never removed with an earlier assembly', (t) => {
  const work = mkdtempSync(join(tmpdir(), 'create-'));
  t.after(() => rmSync(work, { recursive: true, force: true, maxRetries: 5 }));
  for (const path of ['template/host/web/notes.txt', 'template/main.cpp', 'create-raysynapse-updated.tgz']) {
    const { folder } = assemble(join(work, path.split('/').at(-1)), { revision });
    writeFileSync(join(folder, path), 'mine');
    assert.throws(() => assemble(folder, { revision }), /Nothing was changed/);
    assert.equal(readFileSync(join(folder, path), 'utf8'), 'mine');
  }
  const { folder } = assemble(join(work, 'linked'), { revision });
  symlinkSync(checkoutRoot, join(folder, 'template/linked'), 'junction');
  assert.throws(() => assemble(folder, { revision }), /link/);
  assert(existsSync(join(folder, 'template/linked/README.md')));
});

test('the command line refuses a source folder with a message and no stack', () => {
  const result = spawnSync(process.execPath, [join(import.meta.dirname, 'build.mjs'), join(checkoutRoot, 'packages'), '--revision', '0'.repeat(40)], { encoding: 'utf8' });
  assert.equal(result.status, 1);
  assert.match(result.stderr, /part of the source of this checkout/);
  assert.doesNotMatch(result.stderr, /\n\s+at /);
  assert(existsSync(join(import.meta.dirname, 'package.json')));
});
