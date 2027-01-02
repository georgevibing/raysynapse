// SPDX-License-Identifier: MIT
// Project creation, pinning, packaging, options, messages and model import. No compiler, browser or GPU starts.
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import fs, { cpSync, existsSync, statSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, renameSync, rmSync, symlinkSync, utimesSync, writeFileSync } from 'node:fs';
import { syncBuiltinESMExports } from 'node:module';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { test } from 'node:test';
import { inflateRawSync } from 'node:zlib';
import { checkout, createProject, repositoryUrl, revisionOf } from './create.mjs';
import { ImportError, advise, bakeTransforms, bindActions, failure, foresee, foreseeLines, glbJson, importForGame, importModel, packGlow, packOcclusion, readGame, report, settle } from './import.mjs';
import { changedFiles, classify, devServer, develop, message, problemFrom, removedFiles, snapshot } from './live.mjs';
import { builtProgram, describe, knownToWindows, fileName, foreign, imports, packageWeb, packageWindows, serveFolder, writeNotices, zip } from './package.mjs';
import { SLANG, parse } from './run.mjs';
import { describeScene, gameList, publishModels, modelsOf, refreshModels, requireActions, settingsOf } from './publish.mjs';
import { importLevelForGame } from './import.mjs';
import { buildYard } from './yard.mjs';
import { check, largeLimits, suggest, tuner } from './template/host/web/support.js';
import { basisTestSkipReason } from '../../engine/assets/basis.mjs';
import { bundledTools, findVisualStudio, which } from '../../tools/toolchain.mjs';

const template = join(import.meta.dirname, 'template');
const temporary = (t) => {
  const folder = mkdtempSync(join(tmpdir(), 'starter-'));
  t.after(() => rmSync(folder, { recursive: true, force: true, maxRetries: 5 }));
  return folder;
};
// The converter comes from pnpm. Without it these tests skip on a developer's computer and
// fail in CI, where a skipped import check would hide a broken starter.
const gltf = await import('@gltf-transform/core').catch(() => null);
const png = await import('pngjs').then((m) => m.default.PNG, () => null);
if (process.env.CI && (!gltf || !png)) throw Error('The model importer is not installed. Run pnpm install --frozen-lockfile before the tests.');
const converter = { skip: (!gltf || !png) && 'Run pnpm install first' };
const pin = { repository: 'https://github.com/example/renderer.git', revision: 'a'.repeat(40) };

test('the light room stages one diffuse grid with occlusion for every material', (t) => {
  const folder = join(temporary(t), 'light-room');
  execFileSync(process.execPath, [join(import.meta.dirname, '../light-room/create.mjs'), folder]);
  const build = readFileSync(join(folder, 'CMakeLists.txt'), 'utf8');
  assert.equal(build.match(/\bengine_stage_diffuse_grid\b/g)?.length, 1);
  assert.match(build, /engine_stage_ambient_occlusion\(game\)/);
  const materials = build.match(/^engine_stage_material\(game .+$/gm);
  assert(materials?.length && materials.every(line => line.includes(' OCCLUSION)')));
});

test('a project is complete, named and pinned to one renderer revision', (t) => {
  const { folder, title } = createProject(join(temporary(t), 'my-first_game'), { renderer: pin });
  assert.equal(title, 'My first game');
  for (const file of ['main.cpp', 'raster.hpp', 'looks.hpp', 'CMakeLists.txt', 'dev', 'dev.cmd', 'dev.mjs', 'README.md', '.gitignore', '.gitattributes', 'raysynapse.json', 'game.json',
    'models/robot.glb', 'host/hud.hpp', 'host/resolution.hpp', 'fonts/NotoSans.ttf', 'fonts/OFL.txt', 'sounds/motor.wav', 'shaders/toon.slang', 'shaders/dissolve.slang', 'shaders/wobble.slang', 'host/web/host.js', 'host/web/support.js'])
    assert(existsSync(join(folder, file)), file);
  assert.deepEqual(JSON.parse(readFileSync(join(folder, 'raysynapse.json'), 'utf8')), { title, renderer: pin });
  // The checkout that made it is used on this computer only and is never committed.
  const local = JSON.parse(readFileSync(join(folder, 'raysynapse.local.json'), 'utf8'));
  assert.equal(resolve(folder, local.renderer), resolve(import.meta.dirname, '../..'));
  const ignored = readFileSync(join(folder, '.gitignore'), 'utf8').split(/\r?\n/);
  for (const line of ['out/', 'dist/', '.raysynapse/', 'raysynapse.local.json']) assert(ignored.includes(line), line);
  assert.equal(readFileSync(join(folder, 'dev.cmd'), 'latin1').includes('dev.mjs'), true);
});

test('a project made without a checkout holds only the pin', (t) => {
  const { folder } = createProject(join(temporary(t), 'solo'), { renderer: pin, local: false });
  assert(!existsSync(join(folder, 'raysynapse.local.json')));
  assert.throws(() => createProject(join(temporary(t), 'none'), { renderer: { ...pin, revision: 'main' }, local: false }), /40-character commit/);
});

// On Windows the copy of Node 24 ends the program without a message when its target is D:\my-game and its
// source is on the same drive. A test cannot write there, so it checks that the project folder is never the target.
test('a project can sit right under a drive letter', (t) => {
  const targets = [], copy = fs.cpSync, folder = join(temporary(t), 'my-game');
  t.mock.method(fs, 'cpSync', (from, to, options) => { targets.push(resolve(to)); copy(from, to, options); });
  syncBuiltinESMExports();
  try {
    createProject(folder, { renderer: pin, local: false });
  } finally {
    t.mock.restoreAll();
    syncBuiltinESMExports();
  }
  assert(targets.includes(join(folder, 'main.cpp')));
  assert(!targets.includes(folder));
});

test('the renderer knows its own address and revision', (t) => {
  assert.equal(repositoryUrl('github:georgevibing/raysynapse'), 'https://github.com/georgevibing/raysynapse.git');
  assert.equal(repositoryUrl({ type: 'git', url: 'git+https://example.org/r.git' }), 'https://example.org/r.git');
  assert.match(checkout().repository, /^https:\/\/github\.com\/[\w.-]+\/[\w.-]+\.git$/);
  // A source archive has no git folder. git archive writes the commit into tools/revision.txt.
  const folder = temporary(t);
  assert.equal(revisionOf(folder), null);
  mkdirSync(join(folder, 'tools'));
  writeFileSync(join(folder, 'tools/revision.txt'), '$Format:%H$\n');
  assert.equal(revisionOf(folder), null);
  writeFileSync(join(folder, 'tools/revision.txt'), 'b'.repeat(40) + '\n');
  assert.equal(revisionOf(folder), 'b'.repeat(40));
  writeFileSync(join(folder, '.revision'), 'c'.repeat(40) + '\n');
  assert.equal(revisionOf(folder), 'c'.repeat(40));
  assert.match(readFileSync(resolve(import.meta.dirname, '../../.gitattributes'), 'utf8'), /^tools\/revision\.txt export-subst$/m);
});

test('creation never writes into the checkout or over existing files', (t) => {
  const parent = temporary(t), used = join(parent, 'used');
  mkdirSync(used);
  writeFileSync(join(used, 'save.txt'), 'mine');
  assert.throws(() => createProject(used, { renderer: pin }), /not empty/);
  assert.equal(readFileSync(join(used, 'save.txt'), 'utf8'), 'mine');
  const inside = resolve(import.meta.dirname, '../../never-created');
  assert.throws(() => createProject(inside, { renderer: pin }), /outside the RaySynapse checkout/);
  assert(!existsSync(inside));
  const dots = resolve(import.meta.dirname, '../../..never-created');
  assert.throws(() => createProject(dots, { renderer: pin }), /outside the RaySynapse checkout/);
  assert(!existsSync(dots));
  const link = join(parent, 'link');
  symlinkSync(resolve(import.meta.dirname, '../..'), link, 'junction');
  assert.throws(() => createProject(join(link, 'never-created'), { renderer: pin }), /outside the RaySynapse checkout/);
  assert.throws(() => createProject(join(parent, 'a;b'), { renderer: pin }), /without quotes/);
});

// A renderer repository small enough to restore in a test. Its tool prints what it was given.
function fakeRenderer(t) {
  const origin = temporary(t);
  const git = (...args) => execFileSync('git', ['-C', origin, '-c', 'user.name=Test', '-c', 'user.email=test@example.org', '-c', 'core.autocrlf=false', ...args], { encoding: 'utf8' }).trim();
  const commit = (label, files) => {
    for (const [name, text] of Object.entries(files)) {
      mkdirSync(join(origin, name, '..'), { recursive: true });
      writeFileSync(join(origin, name), text);
    }
    git('add', '-A');
    git('commit', '-q', '-m', label);
    return git('rev-parse', 'HEAD');
  };
  git('init', '-q', '-b', 'main');
  // Any commit may be asked for by name, as on GitHub.
  git('config', 'uploadpack.allowAnySHA1InWant', 'true');
  const tool = (label) => `export const main = (project, args, context) => { console.log(JSON.stringify({ label: '${label}', args, pinned: context.pinned, revision: context.revision })); return 0; };\n`;
  const first = commit('one', { 'examples/starter/run.mjs': tool('one'), 'examples/starter/template/main.cpp': 'old\n', 'examples/starter/template/gitignore': 'out/\n' });
  const second = commit('two', { 'examples/starter/run.mjs': tool('two'), 'examples/starter/template/main.cpp': 'new\n', 'examples/starter/template/extra.hpp': 'added\n' });
  return { origin, first, second };
}
const git = spawnSync('git', ['--version']).status === 0 ? {} : { skip: 'git is not installed' };
if (process.env.CI && git.skip) throw Error('git is needed to test restoring a pinned renderer.');

test('a cloned game restores its pinned renderer and keeps it when the renderer moves on', git, (t) => {
  const { origin, first, second } = fakeRenderer(t);
  const { folder } = createProject(join(temporary(t), 'game'), { renderer: { repository: origin, revision: first }, local: false });
  const dev = (...args) => spawnSync(process.execPath, [join(folder, 'dev.mjs'), ...args], { encoding: 'utf8' });
  let result = dev('build', '--web');
  assert.equal(result.status, 0, result.stderr);
  assert.deepEqual(JSON.parse(result.stdout.trim().split('\n').pop()), { label: 'one', args: ['build', '--web'], pinned: true, revision: first });
  const restored = join(folder, '.raysynapse', 'renderer-' + first.slice(0, 12));
  assert.equal(readFileSync(join(restored, '.revision'), 'utf8').trim(), first);
  assert(!existsSync(join(restored, '.git')));
  // The repository has a newer commit. The game still builds with the one it names.
  assert.equal(JSON.parse(dev().stdout.trim().split('\n').pop()).label, 'one');

  // A local renderer wins until --pinned asks for the committed one.
  writeFileSync(join(folder, 'raysynapse.local.json'), JSON.stringify({ renderer: join(folder, '.raysynapse/renderer-' + first.slice(0, 12)) }));
  assert.equal(JSON.parse(dev().stdout.trim().split('\n').pop()).pinned, false);
  assert.equal(JSON.parse(dev('--pinned').stdout.trim().split('\n').pop()).pinned, true);
  writeFileSync(join(folder, 'raysynapse.local.json'), JSON.stringify({ renderer: '../gone' }));
  result = dev();
  assert.equal(result.status, 1);
  assert.match(result.stderr, /No RaySynapse renderer at .*gone[^]*delete that file/);
  rmSync(join(folder, 'raysynapse.local.json'));

  // Upgrading is explicit, names what changed in the template and how to go back.
  result = dev('upgrade', 'main');
  assert.equal(result.status, 0, result.stderr);
  assert.match(result.stdout, /changed  main\.cpp/);
  assert.match(result.stdout, /new      extra\.hpp/);
  assert.match(result.stdout, new RegExp('To go back: ./dev upgrade ' + first));
  assert.equal(JSON.parse(readFileSync(join(folder, 'raysynapse.json'), 'utf8')).renderer.revision, second);
  assert.equal(JSON.parse(dev().stdout.trim().split('\n').pop()).label, 'two');
  assert.match(dev('upgrade').stdout, /Already at/);
  assert.equal(dev('upgrade', first).status, 0);
  assert.equal(JSON.parse(dev().stdout.trim().split('\n').pop()).label, 'one');
});

test('a pin that cannot be restored says why and changes nothing', git, (t) => {
  const { origin, first } = fakeRenderer(t);
  const { folder } = createProject(join(temporary(t), 'game'), { renderer: { repository: origin, revision: 'd'.repeat(40) }, local: false });
  const dev = (...args) => spawnSync(process.execPath, [join(folder, 'dev.mjs'), ...args], { encoding: 'utf8' });
  let result = dev();
  assert.equal(result.status, 1);
  assert.match(result.stderr, /could not be fetched[^]*commit was pushed/);
  assert.deepEqual(
    readdirSync(join(folder, '.raysynapse')).filter((name) => !name.endsWith('.partial') && name !== 'api' && name !== 'recipes'),
    [],
  );
  result = dev('upgrade', 'no-such-branch');
  assert.equal(result.status, 1);
  assert.match(result.stderr, /no-such-branch was not found/);
  assert.equal(JSON.parse(readFileSync(join(folder, 'raysynapse.json'), 'utf8')).renderer.revision, 'd'.repeat(40));
  writeFileSync(join(folder, 'raysynapse.json'), '{ "title": ');
  assert.match(dev().stderr, /raysynapse\.json is not valid JSON/);
  void first;
});

test('package names are safe file names', () => {
  assert.equal(fileName('My first game!'), 'MyFirstGame');
  assert.equal(fileName('tidal relay 2'), 'TidalRelay2');
  assert.equal(fileName('ゲーム'), 'ゲーム');
  assert.equal(fileName('...'), 'Game');
});

// The smallest 64-bit Windows program that names its DLLs.
function program(names) {
  const exe = Buffer.alloc(0x400);
  exe.writeUInt16LE(0x5a4d, 0);
  exe.writeUInt32LE(0x80, 0x3c);
  exe.writeUInt32LE(0x4550, 0x80);
  exe.writeUInt16LE(1, 0x86);          // One section.
  exe.writeUInt16LE(240, 0x94);        // Optional header size.
  exe.writeUInt16LE(0x20b, 0x98);
  exe.writeUInt32LE(0x1000, 0x98 + 120);
  const section = 0x98 + 240;
  exe.writeUInt32LE(0x200, section + 8);
  exe.writeUInt32LE(0x1000, section + 12);
  exe.writeUInt32LE(0x200, section + 16);
  exe.writeUInt32LE(0x200, section + 20);
  let text = 0x200 + (names.length + 1) * 20;
  names.forEach((name, i) => {
    exe.writeUInt32LE(0x1000 + text - 0x200, 0x200 + i * 20 + 12);
    text += exe.write(name + '\0', text, 'latin1');
  });
  return exe;
}

test('a Windows package refuses a program that needs an installed runtime', (t) => {
  assert.deepEqual(imports(program(['KERNEL32.dll', 'd3d12.dll', 'VCRUNTIME140.dll'])), ['KERNEL32.dll', 'd3d12.dll', 'VCRUNTIME140.dll']);
  assert.deepEqual(foreign(['KERNEL32.dll', 'USER32.dll', 'd3d12.dll', 'dxgi.dll', 'ole32.dll', 'api-ms-win-crt-math-l1-1-0.dll']), []);
  assert.deepEqual(foreign(['MSVCP140.dll', 'VCRUNTIME140_1.dll', 'slang.dll']), ['MSVCP140.dll', 'VCRUNTIME140_1.dll', 'slang.dll']);
  assert.throws(() => imports(Buffer.from('not a program')), /Windows program/);

  const project = temporary(t), player = join(project, 'out/windows/player');
  mkdirSync(join(player, 'content/models/.pending-x'), { recursive: true });
  mkdirSync(join(player, 'shaders'));
  writeFileSync(join(player, 'content/models/a.pack'), 'model');
  writeFileSync(join(player, 'content/models/.pending-x/a.pack'), 'half');
  writeFileSync(join(player, 'shaders/scene-ps.dxil'), 'shader');
  writeFileSync(join(player, 'game.exe'), program(['KERNEL32.dll', 'MSVCP140.dll']));
  assert.throws(() => packageWindows(project, 'My game'), /needs MSVCP140\.dll/);
  assert(!existsSync(join(project, 'dist')));
  writeFileSync(join(player, 'game.exe'), program(['KERNEL32.dll', 'd3d12.dll']));
  const made = packageWindows(project, 'My game');
  assert.deepEqual(readdirSync(join(project, 'dist/windows'), { recursive: true }).map((name) => name.replaceAll('\\', '/')).sort(),
    ['MyGame.exe', 'content', 'content/models', 'content/models/a.pack', 'licenses', 'licenses/NOTICES.txt', 'licenses/RaySynapse.txt', 'shaders', 'shaders/scene-ps.dxil']);
  assert.equal(made.program, join(project, 'dist/windows/MyGame.exe'));
  assert(existsSync(join(project, 'dist/MyGame-windows.zip')));
  // A second run replaces the first completely.
  rmSync(join(player, 'shaders/scene-ps.dxil'));
  packageWindows(project, 'My game');
  assert(!existsSync(join(project, 'dist/windows/shaders/scene-ps.dxil')));

  // New projects build playtest.exe. A game.exe left by an earlier build stays out of the package.
  assert.equal(builtProgram(player), join(player, 'game.exe'));
  writeFileSync(join(player, 'playtest.exe'), program(['KERNEL32.dll', 'USER32.dll']));
  writeFileSync(join(player, 'playtest.previous.exe'), 'running');
  assert.equal(builtProgram(player), join(player, 'playtest.exe'));
  packageWindows(project, 'My game');
  assert.deepEqual(readdirSync(join(project, 'dist/windows'), { recursive: true }).map((name) => name.replaceAll('\\', '/')).sort(),
    ['MyGame.exe', 'content', 'content/models', 'content/models/a.pack', 'licenses', 'licenses/NOTICES.txt', 'licenses/RaySynapse.txt', 'shaders']);
  assert.deepEqual(imports(readFileSync(join(project, 'dist/windows/MyGame.exe'))), ['KERNEL32.dll', 'USER32.dll']);
  assert.equal(builtProgram(join(project, 'nothing')), join(project, 'nothing', 'playtest.exe'));
  assert(knownToWindows('Game') && knownToWindows('game') && !knownToWindows('MyGame'));
});

// Read an archive back with the layout every zip tool expects.
function unzip(bytes) {
  const end = bytes.lastIndexOf(Buffer.from([0x50, 0x4b, 5, 6])), files = {};
  let at = bytes.readUInt32LE(end + 16);
  for (let i = 0; i < bytes.readUInt16LE(end + 10); ++i) {
    assert.equal(bytes.readUInt32LE(at), 0x02014b50);
    const method = bytes.readUInt16LE(at + 10), packed = bytes.readUInt32LE(at + 20), length = bytes.readUInt16LE(at + 28);
    const name = bytes.toString('utf8', at + 46, at + 46 + length), local = bytes.readUInt32LE(at + 42);
    const start = local + 30 + bytes.readUInt16LE(local + 26) + bytes.readUInt16LE(local + 28);
    const data = bytes.subarray(start, start + packed);
    files[name] = method ? inflateRawSync(data) : Buffer.from(data);
    at += 46 + length + bytes.readUInt16LE(at + 30) + bytes.readUInt16LE(at + 32);
  }
  return files;
}

const filesIn = (folder) => readdirSync(folder, { recursive: true, withFileTypes: true }).filter((item) => item.isFile())
  .map((item) => join(item.parentPath, item.name).slice(folder.length + 1).replaceAll('\\', '/')).sort();

test('archives unpack to the same bytes', () => {
  const noise = Buffer.from(Array.from({ length: 300 }, (_, i) => (i * 7919) % 251));
  const files = unzip(zip([{ name: 'index.html', data: Buffer.from('<p>hello hello hello hello hello hello</p>') }, { name: 'content/音.bin', data: noise }, { name: 'empty', data: Buffer.alloc(0) }]));
  assert.deepEqual(Object.keys(files), ['index.html', 'content/音.bin', 'empty']);
  assert.equal(files['index.html'].toString(), '<p>hello hello hello hello hello hello</p>');
  assert.deepEqual(files['content/音.bin'], noise);
  assert.equal(files.empty.length, 0);
});

test('a web package works from a subfolder of any plain host', async (t) => {
  const project = temporary(t), player = join(project, 'out/web/player');
  mkdirSync(join(player, 'content'), { recursive: true });
  cpSync(join(template, 'host/web'), player, { recursive: true });
  for (const name of ['game.js', 'game.wasm', 'game.data']) writeFileSync(join(player, name), name);
  writeFileSync(join(player, 'content/loose.txt'), 'already inside game.data');
  mkdirSync(join(player, 'content/models'));
  for (const name of ['wall.pack', 'wall.pages']) writeFileSync(join(player, 'content/models', name), 'the ' + name);
  const made = packageWeb(project, 'My game');
  assert.deepEqual(filesIn(join(made.folder, 'content')), ['models/wall.pages'], 'what the game reads while it plays');
  assert.deepEqual(readdirSync(made.folder).sort(), ['content', 'game.data', 'game.js', 'game.wasm', 'host.js', 'index.html', 'licenses', 'support.js']);
  assert.deepEqual(Object.keys(unzip(readFileSync(made.archive))).sort(), filesIn(made.folder));
  // The template itself never reaches for the site root.
  writeFileSync(join(player, 'host.js'), "fetch('/game.data')");
  assert.throws(() => packageWeb(project, 'My game'), /site root/);
  assert(existsSync(join(made.folder, 'index.html')), 'the last package stays');

  const server = await serveFolder(made.folder, 'games/mygame', 0);
  t.after(() => server.close());
  const base = `http://127.0.0.1:${server.address().port}`;
  const get = (path) => fetch(base + path, { redirect: 'manual' });
  assert.equal((await get('/')).headers.get('location'), '/games/mygame/');
  assert.match((await get('/games/mygame/')).headers.get('content-type'), /text\/html/);
  assert.equal((await get('/games/mygame/host.js')).headers.get('content-type'), 'text/javascript');
  assert.equal((await get('/games/mygame/game.wasm')).headers.get('content-type'), 'application/wasm');
  assert.equal((await get('/games/mygame/game.data')).headers.get('content-length'), '9');
  const part = await fetch(base + '/games/mygame/content/models/wall.pages?1', { headers: { Range: 'bytes=4-7' } });
  assert.deepEqual([part.status, part.headers.get('content-range'), await part.text()], [206, 'bytes 4-7/14', 'wall']);
  assert.equal((await get('/game.js')).status, 404);
  assert.equal((await get('/games/mygame/%2e%2e/%2e%2e/secret')).status, 404);
});

test('a web package needs every file its page loads, and a refusal keeps the last package', (t) => {
  const project = temporary(t), player = join(project, 'out/web/player'), dist = join(project, 'dist');
  const fill = () => {
    rmSync(player, { recursive: true, force: true });
    mkdirSync(player, { recursive: true });
    cpSync(join(template, 'host/web'), player, { recursive: true });
    for (const name of ['game.js', 'game.wasm', 'game.data']) writeFileSync(join(player, name), 'first ' + name);
  };
  fill();
  assert.throws(() => (rmSync(join(player, 'index.html')), packageWeb(project, 'My game')), /index\.html is missing\. Build the browser player first/);
  assert(!existsSync(dist), 'nothing is written for a player that was never whole');
  fill();
  const made = packageWeb(project, 'My game'), archive = readFileSync(made.archive);
  // Each of these is fetched by the page. Without it the upload shows a page that never starts.
  for (const [name, by] of [['game.data', 'host.js loads it'], ['host.js', 'index.html loads it'], ['support.js', 'host.js loads it'], ['game.js', 'cannot start'], ['game.wasm', 'cannot start']]) {
    fill();
    for (const file of ['game.js', 'game.wasm', 'game.data']) writeFileSync(join(player, file), 'second ' + file);
    rmSync(join(player, name));
    assert.throws(() => packageWeb(project, 'My game'), (error) => error.message.includes(join(player, name) + ' is missing') && error.message.includes(by) &&
      /dev build --web[^]*last package was kept/.test(error.message), name);
    assert.deepEqual(filesIn(made.folder), ['game.data', 'game.js', 'game.wasm', 'host.js', 'index.html', 'licenses/NOTICES.txt', 'licenses/RaySynapse.txt', 'support.js'], name);
    assert.equal(readFileSync(join(made.folder, 'game.wasm'), 'utf8'), 'first game.wasm', name);
    assert.deepEqual(readFileSync(made.archive), archive, name);
    assert.deepEqual(readdirSync(dist).sort(), ['MyGame-web.zip', 'web'], 'no half package is left behind');
  }
  // A page of the project's own is held to what it names, and a link to a download is not a file it loads.
  fill();
  writeFileSync(join(player, 'index.html'), '<a href="MyGame-windows.zip">Windows</a><link rel="stylesheet" href="look.css"><script type="module" src="./start.js"></script>');
  writeFileSync(join(player, 'start.js'), "import('./game.js'); fetch(`levels.json`);");
  assert.throws(() => packageWeb(project, 'My game'), /look\.css is missing, and index\.html loads it/);
  writeFileSync(join(player, 'look.css'), 'body {}');
  assert.throws(() => packageWeb(project, 'My game'), /levels\.json is missing, and start\.js loads it/);
  writeFileSync(join(player, 'levels.json'), '[]');
  assert.equal(readFileSync(join(packageWeb(project, 'My game').folder, 'game.wasm'), 'utf8'), 'first game.wasm');
  // An old interrupted swap may have left the only working copy here. Never adopt it blindly.
  renameSync(join(dist, 'web'), join(dist, 'web.previous'));
  assert.throws(() => packageWeb(project, 'My game'), /web\.previous.*[Rr]estore/);
  assert(existsSync(join(dist, 'web.previous/look.css')) && !existsSync(join(dist, 'web')));
});

test('packaging leaves previous and pending names alone and rolls back an unsuccessful swap', (t) => {
  const project = temporary(t), player = join(project, 'out/web/player'), dist = join(project, 'dist');
  cpSync(join(template, 'host/web'), player, { recursive: true });
  for (const name of ['game.js', 'game.wasm', 'game.data']) writeFileSync(join(player, name), 'first');
  const made = packageWeb(project, 'My game');
  const keep = ['web.pending', 'web.previous', 'MyGame-web.zip.pending'];
  for (const name of keep) {
    mkdirSync(join(dist, name));
    writeFileSync(join(dist, name, 'save.txt'), 'mine');
  }
  writeFileSync(join(player, 'game.data'), 'second');
  packageWeb(project, 'My game');
  for (const name of keep) assert.equal(readFileSync(join(dist, name, 'save.txt'), 'utf8'), 'mine');
  // A directory at the destination prevents the archive rename, after the folder swap.
  renameSync(made.archive, made.archive + '.saved');
  mkdirSync(made.archive);
  writeFileSync(join(player, 'game.data'), 'third');
  assert.throws(() => packageWeb(project, 'My game'), /rename/);
  assert.equal(readFileSync(join(made.folder, 'game.data'), 'utf8'), 'second');
  assert(!readdirSync(dist).some((entry) => entry.includes('.staging-')));
});

test('a nested runtime dependency cannot disappear from a web package', (t) => {
  const project = temporary(t), player = join(project, 'out/web/player');
  cpSync(join(template, 'host/web'), player, { recursive: true });
  for (const name of ['game.js', 'game.wasm', 'game.data']) writeFileSync(join(player, name), 'first');
  mkdirSync(join(player, 'assets'));
  writeFileSync(join(player, 'assets/levels.json'), '[]');
  for (const script of ["fetch('./assets/levels.json')", "import './scripts/game.js'", "import('../outside.js')"]) {
    writeFileSync(join(player, 'host.js'), script);
    assert.throws(() => packageWeb(project, 'My game'), /host\.js.*beside index\.html/);
  }
  writeFileSync(join(player, 'host.js'), "import './game.js'");
  writeFileSync(join(player, 'index.html'), '<script src="scripts/start.js"></script>');
  assert.throws(() => packageWeb(project, 'My game'), /index\.html.*beside index\.html/);
  assert(!existsSync(join(project, 'dist')));
});

test('every package carries the licences of what is built into it', (t) => {
  const project = temporary(t), renderer = resolve(import.meta.dirname, '../..');
  for (const target of ['web', 'windows']) mkdirSync(join(project, 'out', target, 'player/shaders'), { recursive: true });
  cpSync(join(template, 'host/web'), join(project, 'out/web/player'), { recursive: true });
  for (const name of ['game.js', 'game.wasm', 'game.data']) writeFileSync(join(project, 'out/web/player', name), name);
  writeFileSync(join(project, 'out/windows/player/game.exe'), program(['KERNEL32.dll']));
  mkdirSync(join(project, 'fonts'));
  cpSync(join(template, 'fonts/OFL.txt'), join(project, 'fonts/OFL.txt'));
  writeFileSync(join(project, 'fonts/Mine.ttf'), 'font');
  // On a computer that never built the player only the renderer's own licence is at hand.
  const bare = packageWeb(project, 'Tidal Relay 2'), licenses = join(bare.folder, 'licenses');
  assert.deepEqual(readdirSync(licenses).sort(), ['NOTICES.txt', 'RaySynapse.txt', 'fonts-OFL.txt']);
  assert.deepEqual(readFileSync(join(licenses, 'RaySynapse.txt')), readFileSync(join(renderer, 'LICENSE')));
  assert.match(readFileSync(join(licenses, 'RaySynapse.txt'), 'utf8'), /^MIT License[^]*Permission is hereby granted/);
  assert.deepEqual(readFileSync(join(licenses, 'fonts-OFL.txt')), readFileSync(join(template, 'fonts/OFL.txt')));
  assert.deepEqual(bare.unlisted, ['GLM', 'stb_truetype', 'Basis Universal', 'Emscripten runtime with musl, libc++ and compiler-rt', 'Emdawnwebgpu, the WebGPU bindings of Dawn']);
  let notices = readFileSync(join(licenses, 'NOTICES.txt'), 'utf8');
  assert.match(notices, /^Notices for Tidal Relay 2\n[^]*RaySynapse renderer\. MIT\. RaySynapse\.txt\nGLM\. MIT\. Its text was not found on this computer\. Copy it from https:\/\/github\.com\/g-truc\/glm/);
  assert.match(notices, /Fonts in fonts\/\. fonts-OFL\.txt\n[^]*does not cover the game itself/);
  assert.doesNotMatch(notices, /Microsoft/);
  assert.match(describe(bare), /No licence text on this computer for GLM, stb_truetype[^]*NOTICES\.txt/);
  assert(Object.keys(unzip(readFileSync(bare.archive))).includes('licenses/RaySynapse.txt'));

  // After a build the fetched libraries and the Emscripten that linked the page are found.
  const emscripten = join(project, 'emsdk/upstream/emscripten');
  for (const [file, text] of [['out/web/_deps/glm-src/copying.txt', 'The MIT License, GLM'], ['out/windows/_deps/glm-src/copying.txt', 'The MIT License, GLM'],
    ['out/web/_deps/stb_truetype-src/stb_truetype.h', 'int code;\n/*\n---\nThis software is available under 2 licenses -- choose whichever you prefer.\nALTERNATIVE A - MIT License\nALTERNATIVE B - Public Domain\n---\n*/\n'],
    ['out/web/engine/device/basis-v1_50_0_2/LICENSE', 'Apache License 2.0 Basis Universal'],
    ['out/windows/engine/device/basis-v1_50_0_2/LICENSE', 'Apache License 2.0 Basis Universal'],
    ['emsdk/upstream/emscripten/LICENSE', 'Emscripten is available under 2 licenses'], ['emsdk/upstream/emscripten/cache/ports/emdawnwebgpu/emdawnwebgpu_pkg/LICENSE', 'Copyright The Dawn Authors'],
    ['out/web/CMakeCache.txt', `CMAKE_BUILD_TYPE:STRING=Release\nCMAKE_TOOLCHAIN_FILE:UNINITIALIZED=${join(emscripten, 'cmake/Modules/Platform/Emscripten.cmake').replaceAll('\\', '/')}\n`]]) {
    mkdirSync(join(project, file, '..'), { recursive: true });
    writeFileSync(join(project, file), text);
  }
  const web = packageWeb(project, 'Tidal Relay 2');
  assert.deepEqual(web.unlisted, []);
  assert.deepEqual(readdirSync(licenses).sort(), ['BasisUniversal.txt', 'Emdawnwebgpu.txt', 'Emscripten.txt', 'GLM.txt', 'NOTICES.txt', 'RaySynapse.txt', 'fonts-OFL.txt', 'stb_truetype.txt']);
  assert.equal(readFileSync(join(licenses, 'stb_truetype.txt'), 'utf8'), 'This software is available under 2 licenses -- choose whichever you prefer.\nALTERNATIVE A - MIT License\nALTERNATIVE B - Public Domain\n---\n');
  assert.equal(readFileSync(join(licenses, 'Emdawnwebgpu.txt'), 'utf8'), 'Copyright The Dawn Authors');
  assert.doesNotMatch(describe(web), /licence/i);
  const split = join(emscripten, 'cache/ports/emdawnwebgpu/emdawnwebgpu_pkg');
  mkdirSync(join(split, 'webgpu_cpp'));
  mkdirSync(join(split, 'webgpu/src'), { recursive: true });
  renameSync(join(split, 'LICENSE'), join(split, 'webgpu_cpp/LICENSE'));
  writeFileSync(join(split, 'webgpu/src/LICENSE'), 'Emscripten bindings');
  assert.deepEqual(packageWeb(project, 'Tidal Relay 2').unlisted, []);
  assert.equal(readFileSync(join(licenses, 'Emdawnwebgpu.txt'), 'utf8'), 'Copyright The Dawn Authors\n\nEmscripten bindings');
  // The Windows program has no browser runtime in it and names the C++ runtime it carries.
  const windows = packageWindows(project, 'Tidal Relay 2');
  assert.deepEqual(readdirSync(join(windows.folder, 'licenses')).sort(), ['BasisUniversal.txt', 'GLM.txt', 'NOTICES.txt', 'RaySynapse.txt', 'fonts-OFL.txt']);
  assert.deepEqual(windows.unlisted, ['stb_truetype']);
  notices = readFileSync(join(windows.folder, 'licenses/NOTICES.txt'), 'utf8');
  assert.match(notices, /GLM\. MIT\. GLM\.txt\nstb_truetype\. MIT or public domain\. Its text was not found[^]*Microsoft C\+\+ runtime/);
  assert.doesNotMatch(notices, /Emscripten|Dawn/);
  assert(Object.keys(unzip(readFileSync(windows.archive))).includes('TidalRelay2/licenses/NOTICES.txt'));
  // A renderer folder without its licence is said, not hidden.
  assert.deepEqual(writeNotices(join(project, 'elsewhere'), { project, title: 'x', web: false, renderer: join(project, 'no-renderer') }), ['RaySynapse renderer', 'stb_truetype']);
  // A player built somewhere else names its build folder. A library CMake was pointed at with
  // FETCHCONTENT_SOURCE_DIR is read from there.
  const away = join(project, 'away'), shared = join(project, 'shared-stb');
  mkdirSync(join(away, '_deps/glm-src'), { recursive: true });
  mkdirSync(shared, { recursive: true });
  writeFileSync(join(away, '_deps/glm-src/copying.txt'), 'GLM away');
  writeFileSync(join(shared, 'stb_truetype.h'), 'code\nThis software is available under 2 licenses\nstb terms\n*/\n');
  writeFileSync(join(away, 'CMakeCache.txt'), `FETCHCONTENT_SOURCE_DIR_GLM:PATH=\nFETCHCONTENT_SOURCE_DIR_STB_TRUETYPE:PATH=${shared.replaceAll('\\', '/')}\n`);
  assert.deepEqual(writeNotices(join(project, 'hosted'), { project, title: 'x', web: false, build: away }), ['Basis Universal']);
  // A build with the texture transcoder off has no Basis Universal code, so none is listed.
  writeFileSync(join(away, 'CMakeCache.txt'), readFileSync(join(away, 'CMakeCache.txt'), 'utf8') + 'ENGINE_BASIS_TRANSCODER:BOOL=OFF\n');
  assert.deepEqual(writeNotices(join(project, 'plain'), { project, title: 'x', web: false, build: away }), []);
  assert.equal(existsSync(join(project, 'plain/licenses/BasisUniversal.txt')), false);
  assert.doesNotMatch(readFileSync(join(project, 'plain/licenses/NOTICES.txt'), 'utf8'), /Basis/);
  // Jolt Physics is listed when the build has fetched it for the physics module.
  mkdirSync(join(away, '_deps/jolt-src'), { recursive: true });
  writeFileSync(join(away, '_deps/jolt-src/LICENSE'), 'Jolt terms');
  assert.deepEqual(writeNotices(join(project, 'solid'), { project, title: 'x', web: false, build: away }), []);
  assert.equal(readFileSync(join(project, 'solid/licenses/JoltPhysics.txt'), 'utf8'), 'Jolt terms');
  assert.equal(existsSync(join(project, 'plain/licenses/JoltPhysics.txt')), false);
  const saved = readFileSync(join(away, 'CMakeCache.txt'), 'utf8');
  const source = join(away, '_deps/jolt-src').replaceAll('\\', '/');
  writeFileSync(join(away, 'CMakeCache.txt'), saved + `ENGINE_BUILD_PHYSICS:BOOL=OFF\nFETCHCONTENT_SOURCE_DIR_JOLT:PATH=${source}\n`);
  writeFileSync(join(project, 'solid/licenses/project.txt'), 'Project terms');
  assert.deepEqual(writeNotices(join(project, 'solid'), { project, title: 'x', web: false, build: away }), []);
  assert.equal(existsSync(join(project, 'solid/licenses/JoltPhysics.txt')), false);
  assert.equal(readFileSync(join(project, 'solid/licenses/project.txt'), 'utf8'), 'Project terms');
  assert.doesNotMatch(readFileSync(join(project, 'solid/licenses/NOTICES.txt'), 'utf8'), /Jolt Physics/);
  mkdirSync(join(away, 'renderer/physics'), { recursive: true });
  assert.deepEqual(writeNotices(join(project, 'physics'), { project, title: 'x', web: false, build: away }), []);
  assert.equal(readFileSync(join(project, 'physics/licenses/JoltPhysics.txt'), 'utf8'), 'Jolt terms');
  writeFileSync(join(away, 'CMakeCache.txt'), saved);
  // The changed copy of Recast comes with the navigation module.
  assert.equal(existsSync(join(project, 'solid/licenses/Recast.txt')), false);
  mkdirSync(join(away, 'renderer/navigation'), { recursive: true });
  assert.deepEqual(writeNotices(join(project, 'paths'), { project, title: 'x', web: false, build: away }), []);
  assert.match(readFileSync(join(project, 'paths/licenses/Recast.txt'), 'utf8'), /Mikko Mononen/);
  // The same for a build without text.
  writeFileSync(join(away, 'CMakeCache.txt'), readFileSync(join(away, 'CMakeCache.txt'), 'utf8') + 'ENGINE_BUILD_TEXT:BOOL=OFF\n');
  assert.deepEqual(writeNotices(join(project, 'mute'), { project, title: 'x', web: false, build: away }), []);
  assert.doesNotMatch(readFileSync(join(project, 'mute/licenses/NOTICES.txt'), 'utf8'), /stb_truetype/);
  assert.equal(readFileSync(join(project, 'hosted/licenses/GLM.txt'), 'utf8'), 'GLM away');
  assert.match(readFileSync(join(project, 'hosted/licenses/stb_truetype.txt'), 'utf8'), /^This software is available under 2 licenses\nstb terms/);
});

test('an unsupported browser is told what to do before anything downloads', async () => {
  const chrome = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36';
  const agents = {
    firefox: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64; rv:130.0) Gecko/20100101 Firefox/130.0',
    safari: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.4 Safari/605.1.15',
    phone: 'Mozilla/5.0 (iPhone; CPU iPhone OS 17_4 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.4 Mobile/15E148 Safari/604.1',
    linux: 'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36',
  };
  for (const [name, agent] of Object.entries(agents)) {
    const result = await check({ gpu: undefined, secure: true, agent });
    assert.equal(result.ok, false, name);
    assert.match(result.title, /WebGPU/);
    assert(result.steps.length >= 1 && result.steps.every((step) => step.length > 20), name);
  }
  assert.match((await check({ gpu: undefined, secure: true, agent: agents.firefox })).steps.join(' '), /Chrome or Edge[^]*Firefox/);
  assert.match((await check({ gpu: undefined, secure: true, agent: agents.linux })).steps[0], /enable-unsafe-webgpu/);
  assert.match((await check({ gpu: undefined, secure: false, agent: chrome })).title, /secure address/);
  const none = await check({ gpu: { requestAdapter: async () => null }, secure: true, agent: chrome });
  assert.match(none.title, /no graphics adapter/);
  assert.equal((await check({ gpu: { requestAdapter: async () => { throw Error('lost'); } }, secure: true, agent: chrome })).ok, false);
  const device = {}, adapter = { info: { isFallbackAdapter: false }, requestDevice: async () => device };
  assert.deepEqual(await check({ gpu: { requestAdapter: async () => adapter }, secure: true, agent: chrome }), { ok: true, adapter, device, slow: false, title: '', steps: [] });
  assert.equal((await check({ gpu: { requestAdapter: async () => ({ info: { isFallbackAdapter: true }, requestDevice: async () => device }) }, secure: true, agent: chrome })).slow, true);
  // A device that does not start is reported before the download too.
  for (const requestDevice of [async () => null, async () => { throw Error('out of memory'); }]) {
    const stopped = await check({ gpu: { requestAdapter: async () => ({ info: {}, requestDevice }) }, secure: true, agent: chrome });
    assert.deepEqual([stopped.ok, stopped.steps.length > 0], [false, true]);
    assert.match(stopped.title, /did not start/);
  }
  // The page asks before it loads the game.
  const host = readFileSync(join(template, 'host/web/host.js'), 'utf8');
  assert(host.indexOf('await check(') < host.indexOf("import('./game.js')") && host.indexOf('await check(') < host.indexOf("download('game.data'"));
});

test('the page asks for the limits of the adapter and starts without them where the device refuses', async () => {
  const mega = 2 ** 20, giga = 2 ** 30;
  const limits = (maxBufferSize, maxStorageBufferBindingSize, maxTextureDimension2D = 8192) => ({ maxBufferSize, maxStorageBufferBindingSize, maxTextureDimension2D });
  assert.deepEqual(largeLimits(limits(4 * giga, 2 * giga)), limits(4 * giga, 2 * giga), 'All that the adapter has');
  assert.deepEqual(largeLimits(limits(512 * mega, 128 * mega)), limits(512 * mega, 128 * mega));
  for (const [adapter, asked] of [[8192, 8192], [16384, 16384], [32768, 16384]])
    assert.equal(largeLimits(limits(giga, giga, adapter)).maxTextureDimension2D, asked, `Texture side on an adapter with ${adapter}`);
  assert.deepEqual([largeLimits(undefined), largeLimits({})], [{}, {}]);
  const chrome = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36';
  const start = async (refuse) => {
    const asked = [], device = {};
    const adapter = { info: {}, limits: limits(2 * giga, 2 * giga, 32768), features: new Set(['texture-compression-bc']),
      requestDevice: async (wanted) => { asked.push(wanted); if (refuse(wanted)) throw Error('refused'); return device; } };
    const result = await check({ gpu: { requestAdapter: async () => adapter }, secure: true, agent: chrome });
    return { ok: result.ok, asked };
  };
  const requiredFeatures = ['texture-compression-bc'], requiredLimits = limits(2 * giga, 2 * giga, 16384);
  assert.deepEqual(await start(() => false), { ok: true, asked: [{ requiredFeatures, requiredLimits }] });
  assert.deepEqual(await start((wanted) => wanted.requiredLimits), { ok: true, asked: [{ requiredFeatures, requiredLimits }, { requiredFeatures }] });
  assert.deepEqual(await start((wanted) => wanted.requiredFeatures), { ok: true, asked: [{ requiredFeatures, requiredLimits }, { requiredFeatures }, {}] });
  assert.equal((await start(() => true)).ok, false);
});

test('late frames lower the quality and it never goes back up', () => {
  // Frame times as a page would measure them: fast, slow, and a recording with a hidden tab.
  const play = (tune, times) => times.map((ms) => tune.frame(ms)).filter(Boolean);
  const steady = (ms, frames) => Array.from({ length: frames }, (_, i) => ms + (i % 3) - 1);
  assert.deepEqual(play(tuner('high'), steady(7, 2000)), [], 'A fast device keeps its quality');
  const slow = tuner('high');
  assert.deepEqual(play(slow, steady(40, 135)).map((step) => step.preset), ['medium'], 'One step after 45 skipped and 90 measured frames');
  assert.deepEqual(play(slow, steady(40, 134)), [], 'The lower preset is measured in full before the next step');
  assert.deepEqual(play(slow, steady(40, 1)).map((step) => step.preset), ['low']);
  assert.deepEqual([play(slow, steady(40, 2000)).length, slow.done], [0, true], 'Low is the last step');
  // A preset that has held survives a busy moment of two groups. Three in a row lower it.
  const settles = tuner('high');
  assert.deepEqual(play(settles, [...steady(33, 135), ...steady(12, 135), ...steady(60, 180), ...steady(12, 90)]).map((step) => step.preset), ['medium']);
  assert.deepEqual(play(settles, steady(60, 269)), []);
  assert.deepEqual(play(settles, steady(60, 1)).map((step) => step.preset), ['low']);
  // The middle frame is fast here, but one frame in four misses 60 a second. The second group says so.
  const mixed = (every, frames) => Array.from({ length: frames }, (_, i) => (i % every ? 16.7 : 33.3));
  assert.deepEqual(play(tuner('high'), mixed(4, 224)), []);
  assert.deepEqual(play(tuner('high'), mixed(4, 225)).map((step) => [step.preset, step.median, Math.round(step.late * 100)]), [['medium', 16.7, 26]]);
  // A long frame now and then changes nothing, however long the game runs.
  assert.deepEqual(play(tuner('high'), mixed(30, 20000)), []);
  // A hidden tab or a restart of the renderer starts the count again.
  const paused = tuner('medium');
  assert.deepEqual(play(paused, [...steady(40, 130), 900, ...steady(40, 134)]), []);
  assert.deepEqual(play(paused, steady(40, 1)).map((step) => Math.round(step.median)), [40]);
  // The player's choice ends it, and low has nowhere to go.
  const chosen = tuner('high');
  chosen.stop();
  assert.deepEqual([play(chosen, steady(40, 500)).length, play(tuner('low'), steady(90, 500)).length], [0, 0]);
});

test('the page starts with a quality that fits what the device reports', () => {
  const desktop = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36';
  const mac = 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15';
  const phone = 'Mozilla/5.0 (iPhone; CPU iPhone OS 26_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Mobile/15E148 Safari/604.1';
  const card = (vendor, more = {}) => ({ info: { vendor, ...more } });
  const preset = (device) => suggest(device).preset;
  assert.equal(preset({ adapter: card('nvidia'), agent: desktop }), 'high');
  assert.equal(preset({ adapter: card('', { description: 'AMD Radeon RX 7800' }), agent: desktop }), 'high');
  assert.equal(preset({ adapter: card('apple'), agent: mac }), 'medium');
  assert.equal(preset({ adapter: card('intel'), agent: desktop }), 'medium');
  assert.equal(preset({ adapter: card(''), agent: desktop }), 'medium');
  // A weak device starts low whatever its graphics are called.
  assert.equal(preset({ adapter: card('nvidia', { isFallbackAdapter: true }), agent: desktop }), 'low');
  assert.equal(preset({ adapter: card('apple'), agent: phone }), 'low');
  assert.equal(preset({ adapter: card('nvidia'), agent: desktop, touch: true }), 'low');
  assert.equal(preset({ adapter: card('nvidia'), agent: desktop, memory: 4 }), 'low');
  assert.equal(preset({ adapter: card('nvidia'), agent: desktop, memory: 8 }), 'high');
  assert.equal(preset({}), 'medium');
  for (const device of [{ adapter: card('nvidia'), agent: desktop }, { adapter: card('apple'), agent: phone }, {}])
    assert.match(suggest(device).reason, /\.$/, 'Every choice says why');
  // The address, then an earlier choice, come before the guess. Each preset reaches the game by number.
  const host = readFileSync(join(template, 'host/web/host.js'), 'utf8');
  const large = { maxTextureDimension2D: 16384, maxBufferSize: 2 ** 30 };
  for (const vendor of ['apple', 'nvidia', '']) {
    assert.equal(preset({ adapter: { info: { vendor }, limits: large } }), 'high');
    assert.equal(preset({ adapter: { info: { vendor }, limits: { ...large, maxTextureDimension2D: 8192 } } }), 'medium');
    assert.equal(preset({ adapter: { info: { vendor }, limits: large }, cores: 2 }), 'low');
  }
  assert.match(host, /tune = .*mode === 'auto' .*tuner/);
  assert.match(readFileSync(join(template, 'host/game.hpp'), 'utf8'), /enum class Preset : unsigned \{ low, medium, high \}/);
  assert.match(host, /const PRESETS = \['low', 'medium', 'high'\]/);
});

test('the file a developer edits stays short', () => {
  const lines = readFileSync(join(template, 'main.cpp'), 'utf8').split('\n').length;
  assert(lines < 180, `main.cpp has ${lines} lines`);
});

test('Escape asks the game once a press and closes the window only when it is not used', () => {
  const read = (file) => readFileSync(join(template, 'host', file), 'utf8');
  assert.match(read('game.hpp'), /virtual bool escape\(\) \{ return false; \}/, 'a game without an override closes as before');
  const windows = read('windows.cpp');
  // The start button asks too, but only Escape closes. engine/input counts the presses.
  assert.match(windows, /if \(\(listener\.escaped\(\) \|\| listener\.asked\(\)\) && !game->escape\(\) && listener\.escaped\(\)\)\s*window\.closing = true;/);
  assert.match(windows, /case WM_CLOSE:[^\n]*\n\s*w->closing = true;/, 'Alt+F4 and the close button ask nobody');
});

test('options choose a player and pass the rest through', () => {
  const windows = parse(['--', '--smoke', '3'], 'win32');
  assert.equal(windows.web, false);
  assert.deepEqual(windows.extra, ['--smoke', '3']);
  assert.equal(parse(['--web', '--port', '9000'], 'linux').port, 9000);
  assert.throws(() => parse(['--port', '99999'], 'win32'));
  assert.throws(() => parse(['--unknown'], 'win32'));
  for (const [file, hash] of Object.values(SLANG.files)) assert.match(file + ' ' + hash, /^[\w.-]+ [0-9a-f]{64}$/);
});

test('commands build, package and serve, and earlier spellings still work', () => {
  assert.deepEqual([parse([], 'win32').command, parse([], 'win32').targets], ['run', ['windows']]);
  assert.deepEqual([parse([], 'linux').command, parse([], 'linux').targets], ['run', ['web']]);
  assert.equal(parse(['build', '--web'], 'win32').build, true);
  assert.equal(parse(['--web', '--build'], 'win32').build, true); // node run.mjs --web --build
  assert.equal(parse(['build', '--clean'], 'win32').clean, true);
  assert.deepEqual(parse(['package'], 'win32').targets, ['windows', 'web']);
  assert.deepEqual(parse(['package', '--windows'], 'win32').targets, ['windows']);
  assert.deepEqual(parse(['package', '--web'], 'win32').targets, ['web']);
  assert.deepEqual(parse(['package'], 'darwin').targets, ['web']);
  assert.throws(() => parse(['package', '--windows'], 'linux'), /built on Windows/);
  assert.throws(() => parse(['package', '--windows', '--web'], 'win32'), /one of/);
  assert.equal(parse(['serve', '--port', '0'], 'win32').port, 0);
  assert.equal(parse(['help'], 'win32').help, true);
  assert.equal(parse(['--help'], 'win32').help, true);
  assert.throws(() => parse(['--web', 'build'], 'win32'), /Unknown option build/);
});

test('every rejection ends with something to do', () => {
  for (const message of ['Bake mirrored or singular transforms on Body', 'Invalid typed array length: 3000', 'Something new'])
    assert(advise(message).length > 20, message);
});

test('a failed replacement keeps the complete last playable model set until recovery', (t) => {
  const root = temporary(t), stage = join(root, 'imports'), output = join(root, 'models');
  mkdirSync(stage);
  const install = () => publishModels(stage, output);
  const read = (file) => readFileSync(join(output, file), 'utf8');
  writeFileSync(join(stage, 'list.txt'), 'a.pack\nb.pack\n');
  writeFileSync(join(stage, 'a.pack'), 'old actor');
  writeFileSync(join(stage, 'b.pack'), 'old prop');
  install();
  writeFileSync(join(output, 'unlisted.pack'), 'unrelated');

  // A changed actor succeeds but the renamed prop has no compiled pack.
  writeFileSync(join(stage, 'a.pack'), 'new actor');
  writeFileSync(join(stage, 'list.txt'), 'a.pack\nz.pack\n');
  assert.throws(install, /z\.pack/);
  assert.equal(read('list.txt'), 'a.pack\nb.pack\n');
  assert.equal(read('a.pack'), 'old actor');
  assert.equal(read('b.pack'), 'old prop');

  writeFileSync(join(stage, 'z.pack'), 'new prop');
  mkdirSync(join(output, 'z.pack')); // A collision after earlier files have moved.
  assert.throws(install, /Cannot replace/);
  assert.equal(read('a.pack'), 'old actor');
  assert.equal(read('b.pack'), 'old prop');
  assert.equal(read('list.txt'), 'a.pack\nb.pack\n');
  rmSync(join(output, 'z.pack'), { recursive: true });
  install();
  assert.equal(read('a.pack'), 'new actor');
  assert.equal(read('z.pack'), 'new prop');
  assert.equal(read('list.txt'), 'a.pack\nz.pack\n');
  assert(!existsSync(join(output, 'b.pack')));
  writeFileSync(join(stage, 'list.txt'), '');
  install();
  assert.equal(read('list.txt'), '');
  assert(!existsSync(join(output, 'a.pack')));
  assert.equal(read('unlisted.pack'), 'unrelated');
});

test('game.json names the player and the clip of each action', (t) => {
  const project = temporary(t);
  const write = (value) => writeFileSync(join(project, 'game.json'), typeof value === 'string' ? value : JSON.stringify(value));
  assert.throws(() => readGame(project), /game\.json is missing/);
  write('{ "player": ');
  assert.throws(() => readGame(project), /not valid JSON/);
  for (const bad of [{}, { player: {} }, { player: { model: 'models/robot.glb' } }, { player: { model: 'robot.txt' } }])
    assert.throws(() => (write(bad), readGame(project)), /player\.model/, JSON.stringify(bad));
  for (const actions of [['Walk'], { 'two words': 'Walk' }, { walk: 3 }, { walk: '' }])
    assert.throws(() => (write({ player: { model: 'robot.glb', actions } }), readGame(project)), /player\.actions/, JSON.stringify(actions));
  // Everything but the player has a default, so a file from an earlier starter still works.
  write({ player: { model: 'robot.glb' } });
  assert.deepEqual(readGame(project), { player: { model: 'robot.glb', actions: {}, size: 1.6 },
    scene: { sky: [0.3, 0.45, 0.7], sun: { toward: [0.5, 1, 0.45], light: [3.4, 3.1, 2.7] }, objects: [] }, materials: [], text: [] });
  // The template's own file is valid and asks for the clips the sample robot has.
  const own = readGame(template);
  assert.deepEqual(own.player, { model: 'robot.glb', actions: { idle: 'Idle', walk: 'Walk', turn: 'Turn' }, size: 1.6 });
  assert.deepEqual(own.text.map((line) => line.when), ['wide', 'narrow', 'narrow']);
});

test('game.json describes the scene, and a wrong value says what belongs there', (t) => {
  const project = temporary(t), player = { model: 'robot.glb' };
  const read = (rest) => (writeFileSync(join(project, 'game.json'), JSON.stringify({ player, ...rest })), readGame(project));
  const game = read({
    scene: { sky: [0, 0.5, 1], sun: { toward: [0, 1, 0], light: [9, 8, 7] }, objects: [{ model: 'crate.glb', at: [1, 0, -2], turn: 90, size: 0.5 }, { model: 'crate.glb' }] },
    materials: { 'robot.glb': { Shell: { colour: [1, 0, 0], roughness: 0.2 }, Eye: { glow: [0, 4, 0], metallic: 1, wetting: 'sealed' } } },
    text: [{ words: 'Score 0', at: [20, 30] }, { words: 'Tap to move', at: [20, 60], size: 28, when: 'narrow' }],
  });
  assert.deepEqual(game.scene, { sky: [0, 0.5, 1], sun: { toward: [0, 1, 0], light: [9, 8, 7] },
    objects: [{ model: 'crate.glb', at: [1, 0, -2], turn: 90, size: 0.5 }, { model: 'crate.glb', at: [0, 0, 0], turn: 0, size: 1.6 }] });
  assert.deepEqual(game.materials, [{ model: 'robot.glb', name: 'Shell', colour: [1, 0, 0], roughness: 0.2 }, { model: 'robot.glb', name: 'Eye', glow: [0, 4, 0], metallic: 1, wetting: 'sealed' }]);
  assert.deepEqual(game.text, [{ words: 'Score 0', at: [20, 30], size: 20, when: 'always' }, { words: 'Tap to move', at: [20, 60], size: 28, when: 'narrow' }]);

  // A misspelt setting is named with what the group can hold. A silent default would hide it.
  for (const [rest, message] of [
    [{ scenes: {} }, /the file has no setting named "scenes"/],
    [{ scene: { sun: { colour: [1, 1, 1] } } }, /"scene\.sun" has no setting named "colour"/],
    [{ scene: { sky: [0.3, 0.4] } }, /"scene\.sky" must be three numbers from 0 to 1/],
    [{ scene: { sky: [0.3, 0.4, 2] } }, /"scene\.sky"/],
    [{ scene: { sun: { toward: [0, -1, 0] } } }, /"scene\.sun\.toward" must be three numbers that point from the ground up/],
    [{ scene: { sun: 3 } }, /"scene\.sun" must be a \{ \} group/],
    [{ scene: { objects: {} } }, /"scene\.objects" must be a \[ \] list/],
    [{ scene: { objects: [{ model: 'crate.txt' }] } }, /entry 1 "model" must be the file name of a model in models/],
    [{ scene: { objects: [{ model: 'crate.glb' }, { model: 'crate.glb', at: [1, 2] }] } }, /entry 2 "at" must be three numbers in metres/],
    [{ scene: { objects: [{ model: 'crate.glb', size: 0 }] } }, /"size" must be a length in metres/],
    [{ materials: { 'robot.glb': { Shell: { color: [1, 0, 0] } } } }, /the material "Shell" of robot\.glb has no setting named "color"/],
    [{ materials: { 'robot.glb': { Shell: { roughness: 2 } } } }, /"roughness" must be a number from 0 to 1/],
    [{ materials: { 'robot.glb': { Shell: { wetting: 'wet' } } } }, /"wetting" must be "automatic", "sealed", "porous" or "foliage"/],
    [{ materials: { robot: {} } }, /"materials" key "robot" must be the file name/],
    [{ text: [{ words: 'two\nlines', at: [0, 0] }] }, /entry 1 "words" must be one line of text/],
    [{ text: [{ words: 'Hi' }] }, /entry 1 "at" must be two numbers/],
    [{ text: [{ words: 'Hi', at: [0, 0], when: 'sometimes' }] }, /"when" must be "always", "wide" or "narrow"/],
  ]) assert.throws(() => read(rest), (error) => error instanceof ImportError && message.test(error.message), JSON.stringify(rest));
  assert.throws(() => read({ scene: { sun: { colour: 1 } } }), (error) => /It can hold "toward", "light"/.test(error.steps[0]));
});

test('the scene file places every model and carries material values and text', (t) => {
  const stage = temporary(t), project = temporary(t);
  writeFileSync(join(stage, 'robot.pack.json'), JSON.stringify({ clips: ['Idle', 'Walk'], actions: { idle: 0, walk: 1 }, materials: ['Shell', 'Eye'] }));
  for (const name of ['crate', 'tree', 'well'])
    writeFileSync(join(stage, name + '.pack.json'), JSON.stringify({ clips: [], actions: null, materials: ['Wood'] }));
  const names = ['crate.pack', 'robot.pack', 'tree.pack', 'well.pack'];
  const scene = (rest = {}) => (writeFileSync(join(project, 'game.json'), JSON.stringify({ player: { model: 'robot.glb', actions: { idle: 'Idle', walk: 'Walk' }, size: 2 }, ...rest })),
  describeScene(names, stage, readGame(project)));
  // With nothing placed, the player leads and the rest stand behind it, right and left in turn.
  assert.equal(scene(), ['scene 1', 'sky\t0.3 0.45 0.7', 'sun\t0.5 1 0.45 3.4 3.1 2.7', 'model\t2 0 0 0 0\trobot.pack\tidle=0\twalk=1',
    'model\t1.6 2.4 0 -2 0\tcrate.pack', 'model\t1.6 -2.4 0 -2 0\ttree.pack', 'model\t1.6 4.8 0 -2 0\twell.pack', ''].join('\n'));
  // One file can stand in several places. Models nobody placed keep a default seat.
  const full = scene({
    scene: { sky: [0, 0.5, 1], sun: { light: [9, 8, 7] }, objects: [{ model: 'crate.glb', at: [1, 0, -2], turn: 180, size: 0.5 }, { model: 'crate.glb', at: [3, 0, 0] }, { model: 'well.glb' }] },
    materials: { 'robot.glb': { Shell: { colour: [1, 0, 0], roughness: 0.25 }, Eye: { glow: [0, 4, 0], metallic: 1, wetting: 'sealed' } }, 'crate.glb': { Wood: { colour: [0, 0, 1, 0.5], wetting: 'automatic' } } },
    text: [{ words: 'Score 0\u2603', at: [20, 30] }, { words: 'Tap to move', at: [20, 60], size: 28, when: 'narrow' }],
  }).split('\n');
  assert.deepEqual(full.slice(1, 3), ['sky\t0 0.5 1', 'sun\t0.5 1 0.45 9 8 7']);
  assert.deepEqual(full.filter((line) => line.startsWith('model')), ['model\t2 0 0 0 0\trobot.pack\tidle=0\twalk=1', 'model\t0.5 1 0 -2 3.141593\tcrate.pack',
    'model\t1.6 3 0 0 0\tcrate.pack', 'model\t1.6 0 0 0 0\twell.pack', 'model\t1.6 2.4 0 -2 0\ttree.pack']);
  assert.deepEqual(full.filter((line) => line.startsWith('material')), ['material\t3 1 0 0 1 0.25 0 0 0 0\trobot.pack\tShell',
    'material\t12 1 1 1 1 0 1 0 4 0\trobot.pack\tEye\t1', 'material\t1 0 0 1 0.5 0 0 0 0 0\tcrate.pack\tWood\t0']);
  assert.deepEqual(full.filter((line) => line.startsWith('text')), ['text\t0 20 30 20\tScore 0\u2603', 'text\t2 20 60 28\tTap to move']);

  assert.throws(() => scene({ scene: { objects: [{ model: 'Crate.glb' }] } }), (error) => error instanceof ImportError &&
    /names Crate\.glb in "scene\.objects", but models\/ holds crate\.glb, robot\.glb/.test(error.message) && /Use "crate\.glb"/.test(error.steps[0]));
  assert.throws(() => scene({ materials: { 'robot.glb': { shell: { roughness: 1 } } } }), (error) => error instanceof ImportError &&
    /robot\.glb has no material named "shell"/.test(error.message) && /"Shell", "Eye"/.test(error.steps[0]) && /Use "Shell"/.test(error.steps[1]));
  assert.throws(() => scene({ materials: { 'rock.glb': { Stone: {} } } }), /names rock\.glb under "materials"/);
});

test('a renamed clip stops the import and names what the file offers', () => {
  const actions = { idle: 'Idle', walk: 'Walk' };
  assert.deepEqual(bindActions('models/robot.glb', actions, ['Walk', 'Idle']), { idle: 1, walk: 0 });
  assert.deepEqual(bindActions('models/rock.glb', {}, []), {});
  const renamed = (() => { try { bindActions('models/robot.glb', actions, ['Idle', 'Pace']); } catch (error) { return error; } })();
  assert(renamed instanceof ImportError);
  assert.match(renamed.message, /models\/robot\.glb has no clip named "Walk" for the action "walk"\./);
  assert.match(renamed.steps.join('\n'), /Its clips are "Idle", "Pace"\.[^]*game\.json/);
  assert.doesNotMatch(renamed.message, /"Idle" for/); // The action that still matches is not reported.
  const cased = (() => { try { bindActions('models/robot.glb', actions, ['idle', 'Walk']); } catch (error) { return error; } })();
  assert.match(cased.message, /case sensitive\. It has "idle"/);
  const still = (() => { try { bindActions('models/robot.glb', actions, [], 'More than eight influences on a vertex'); } catch (error) { return error; } })();
  assert.match(still.message, /no animation the game can play/);
  assert.match(still.steps.join('\n'), /eight influences[^]*"actions": \{\}/);
  // Every tool prints these lines, so a viewer and a game say the same thing.
  assert.deepEqual(failure('models/robot.glb', renamed).slice(0, 2),
    ['models/robot.glb was not imported. models/robot.glb has no clip named "Walk" for the action "walk".', 'Its clips are "Idle", "Pace".']);
  assert.deepEqual(report('models/robot.glb', { draws: 17, clips: ['Idle', 'Walk'], dropped: ['glow'], actions: { idle: 0, walk: 1 } }),
    ['models/robot.glb imported, 17 draws, plays Idle, Walk', 'models/robot.glb: The player. idle plays Idle, walk plays Walk',
      'models/robot.glb: Its glow texture was skipped. Put it on the same UV map as the other textures as a PNG, JPEG or WebP, or give glowing parts their own material with a plain emission colour.']);
  assert.deepEqual(report('models/vase.glb', { draws: 2, leftOut: ['see-through glass', 'lights'] }),
    ['models/vase.glb imported, 2 draws', 'models/vase.glb: It also asks for see-through glass, lights. Those are not shown.']);
  assert.deepEqual(report('models/barrel.glb', { draws: 1 }), ['models/barrel.glb imported, 1 draw']);
});

test('adding a model never changes the player, and a wrong name lists the files', (t) => {
  const stage = temporary(t);
  writeFileSync(join(stage, 'robot.pack.json'), JSON.stringify({ clips: ['Idle', 'Walk'], actions: { idle: 0, walk: 1 } }));
  const game = { player: { model: 'robot.glb', actions: { idle: 'Idle', walk: 'Walk' } } };
  // a-barrel sorts first. The player still leads the list with its actions.
  assert.equal(gameList(['a-barrel.pack', 'robot.pack', 'zebra.pack'], stage, game), 'robot.pack\tidle=0\twalk=1\na-barrel.pack\nzebra.pack\n');
  assert.throws(() => gameList(['a-barrel.pack', 'Robot.pack'], stage, game), (error) => error instanceof ImportError &&
    /names robot\.glb as the player, but models\/ holds a-barrel\.glb, Robot\.glb/.test(error.message) && /Use "Robot\.glb"/.test(error.steps[0]));
  assert.throws(() => gameList([], stage, game), /models\/ is empty/);

  const project = temporary(t), output = join(project, 'player-models');
  writeFileSync(join(project, 'game.json'), JSON.stringify(game));
  writeFileSync(join(stage, 'list.txt'), 'a-barrel.pack\nrobot.pack\n');
  writeFileSync(join(stage, 'a-barrel.pack'), 'prop');
  writeFileSync(join(stage, 'robot.pack'), 'actor');
  writeFileSync(join(stage, 'a-barrel.pack.json'), JSON.stringify({ clips: [], actions: null, materials: [] }));
  publishModels(stage, output, project);
  assert.equal(readFileSync(join(output, 'list.txt'), 'utf8'), 'robot.pack\tidle=0\twalk=1\na-barrel.pack\n');
  assert.match(readFileSync(join(output, 'scene.txt'), 'utf8'), /^scene 1\n[^]*\nmodel\t1\.6 0 0 0 0\trobot\.pack\tidle=0\twalk=1\nmodel\t1\.6 2\.4 0 -2 0\ta-barrel\.pack\n$/);
  // A later failure keeps this set, and the next good one removes what is no longer listed.
  writeFileSync(join(project, 'game.json'), JSON.stringify({ player: { model: 'hero.glb' } }));
  assert.throws(() => publishModels(stage, output, project), /names hero\.glb/);
  assert.equal(readFileSync(join(output, 'list.txt'), 'utf8'), 'robot.pack\tidle=0\twalk=1\na-barrel.pack\n');
  writeFileSync(join(project, 'game.json'), JSON.stringify(game));
  writeFileSync(join(stage, 'list.txt'), 'robot.pack\n');
  publishModels(stage, output, project);
  assert(!existsSync(join(output, 'a-barrel.pack')));
});

test('a mistyped action the game plays stops the build and keeps the last game', (t) => {
  const stage = temporary(t), project = temporary(t), output = join(project, 'player-models');
  const robot = (actions, clips = ['Idle', 'Walk']) => {
    writeFileSync(join(project, 'game.json'), JSON.stringify({ player: { model: 'robot.glb', actions: Object.fromEntries(Object.keys(actions).map((action) => [action, 'Idle'])) } }));
    writeFileSync(join(stage, 'robot.pack.json'), JSON.stringify({ clips, actions: clips.length ? actions : null, materials: [] }));
  };
  writeFileSync(join(stage, 'list.txt'), 'robot.pack\n');
  writeFileSync(join(stage, 'robot.pack'), 'actor');
  const game = ['idle', 'walk'], list = () => readFileSync(join(output, 'list.txt'), 'utf8'), scene = () => readFileSync(join(output, 'scene.txt'), 'utf8');
  robot({ idle: 0, walk: 1 });
  publishModels(stage, output, project, game);
  const good = [list(), scene()];
  assert.equal(good[0], 'robot.pack\tidle=0\twalk=1\n');

  // The clip exists, so the import passed. Only the action name is wrong.
  robot({ idle: 0, walkk: 1 });
  const typo = (() => { try { publishModels(stage, output, project, game); } catch (error) { return error; } })();
  assert(typo instanceof ImportError);
  assert.equal(typo.message, 'The game plays "walk" on robot.glb, but "player.actions" in game.json has only "idle", "walkk".');
  assert.deepEqual(typo.steps, ['"walkk" looks like a typing mistake. Rename it to "walk".',
    'The actions the game needs are listed as GAME_ACTIONS in CMakeLists.txt. Change that list together with main.cpp.']);
  assert.deepEqual([list(), scene()], good);
  assert.deepEqual(readdirSync(output).sort(), ['list.txt', 'robot.pack', 'scene.txt']); // Nothing half installed.

  // An action that is simply absent names the clips to choose from. Case counts.
  assert.throws(() => requireActions({ player: { model: 'robot.glb' } }, { clips: ['Idle', 'Walk'], actions: { idle: 0 } }, game),
    (error) => /has only "idle"\.$/.test(error.message) && error.steps[0] === 'Add "walk": "<clip>" with one of its clips, "Idle", "Walk".');
  assert.throws(() => requireActions({ player: { model: 'robot.glb' } }, { clips: ['Idle'], actions: null }, game),
    (error) => /plays "idle", "walk" on robot\.glb[^]*has no actions\.$/.test(error.message) && error.steps.length === 3);
  assert.throws(() => requireActions({ player: { model: 'robot.glb' } }, { clips: ['Idle'], actions: { idle: 0, Walk: 0 } }, game), (error) => error.steps[0] === '"Walk" looks like a typing mistake. Rename it to "walk".');
  // Another word is not taken for a typing mistake.
  assert.throws(() => requireActions({ player: { model: 'robot.glb' } }, { clips: ['Idle'], actions: { idle: 0, jump: 0 } }, game), (error) => /^Add "walk"/.test(error.steps[0]));

  // More actions than the game's own are welcome, and the corrected file is installed.
  robot({ idle: 0, walk: 1, wave: 0, walkk: 1 });
  publishModels(stage, output, project, game);
  assert.equal(list(), 'robot.pack\tidle=0\twalk=1\twave=0\twalkk=1\n');
  // A player without clips stands still, whatever the game plays.
  robot({}, []);
  publishModels(stage, output, project, game);
  assert.equal(list(), 'robot.pack\n');
  // A game that plays other actions lists them. A project made before the list is not checked.
  robot({ idle: 0, walkk: 1 });
  assert.throws(() => publishModels(stage, output, project, ['idle', 'fly']), (error) => error.steps[0] === 'Add "fly": "<clip>" with one of its clips, "Idle", "Walk".');
  publishModels(stage, output, project, ['idle']);
  publishModels(stage, output, project, []);
  publishModels(stage, output, project);
  assert.equal(list(), 'robot.pack\tidle=0\twalkk=1\n');

  // The build passes the list on the command line and prints the reason without a stack.
  const run = (...more) => spawnSync(process.execPath, [join(import.meta.dirname, 'publish.mjs'), stage, output, project, ...more], { encoding: 'utf8' });
  const refused = run('--actions', 'idle,walk');
  assert.equal(refused.status, 1);
  assert.match(refused.stderr, /game\.json cannot be used\. The game plays "walk" on robot\.glb[^]*Rename it to "walk"\.[^]*The last working player was kept\./);
  assert.doesNotMatch(refused.stderr, /\n\s+at /);
  assert.equal(list(), 'robot.pack\tidle=0\twalkk=1\n');
  assert.match(run('--actions', 'idle,wa lk').stderr, /GAME_ACTIONS in CMakeLists\.txt holds "wa lk"/);
  assert.equal(run('--actions', '').status, 0);
  robot({ idle: 0, walk: 1 });
  assert.equal(run('--actions', 'idle,walk').status, 0);
  assert.equal(list(), 'robot.pack\tidle=0\twalk=1\n');
  // The template asks for exactly what its main.cpp plays on a model. sounds.play() names a file.
  const cmake = readFileSync(join(template, 'CMakeLists.txt'), 'utf8'), played = [...readFileSync(join(template, 'main.cpp'), 'utf8').matchAll(/(?<!sounds)(?:\.|->)play\(([^)]*)\)/g)].flatMap((call) => [...call[1].matchAll(/"([\w-]+)"/g)].map((name) => name[1]));
  assert.deepEqual(/set\(GAME_ACTIONS ([^)]*)\)/.exec(cmake)[1].split(' ').sort(), [...new Set(played)].sort());
  assert.match(cmake, /--actions "\$\{actions\}"/);
});

test('the game import binds the sample robot and refuses it after a rename', converter, async (t) => {
  const project = temporary(t), stage = join(project, 'stage'), robot = join(project, 'models/robot.glb');
  mkdirSync(join(project, 'models'));
  cpSync(join(template, 'models/robot.glb'), robot);
  cpSync(join(template, 'game.json'), join(project, 'game.json'));
  const good = await importForGame(robot, join(stage, 'robot.pack'), project);
  assert.deepEqual(good.actions, { idle: 0, walk: 1, turn: 2 });
  assert.deepEqual(JSON.parse(readFileSync(join(stage, 'robot.pack.json'), 'utf8')),
    { clips: ['Idle', 'Walk', 'Turn'], actions: { idle: 0, walk: 1, turn: 2 }, materials: ['Shell', 'Cream', 'Dark', 'Rubber', 'Eye'] });
  // Scenery gets no actions, whatever clips it has.
  cpSync(robot, join(project, 'models/a-copy.glb'));
  assert.equal((await importForGame(join(project, 'models/a-copy.glb'), join(stage, 'a-copy.pack'), project)).actions, undefined);
  assert.equal(JSON.parse(readFileSync(join(stage, 'a-copy.pack.json'), 'utf8')).actions, null);

  const io = new gltf.NodeIO(), doc = await io.read(robot);
  doc.getRoot().listAnimations().find((animation) => animation.getName() === 'Walk').setName('Pace');
  await io.write(robot, doc);
  await assert.rejects(importForGame(robot, join(stage, 'robot.pack'), project), (error) => error instanceof ImportError &&
    /no clip named "Walk" for the action "walk"/.test(error.message) && /"Idle", "Pace", "Turn"/.test(error.steps[0]));
  // Nothing half-made is left for the install step to pick up.
  assert(!existsSync(join(stage, 'robot.pack')) && !existsSync(join(stage, 'robot.pack.json')));
});

test('imports the sample model and rejects a damaged one with advice', converter, async (t) => {
  const folder = temporary(t), robot = join(template, 'models/robot.glb');
  const { clips } = await importModel(robot, join(folder, 'robot.pack'));
  assert.deepEqual(clips, ['Idle', 'Walk', 'Turn']); // moves.hpp asks for these words through game.json.
  assert.equal(readFileSync(join(folder, 'robot.pack')).toString('latin1', 0, 8), 'SKIN0002');
  writeFileSync(join(folder, 'cut.glb'), readFileSync(robot).subarray(0, 3000));
  await assert.rejects(importModel(join(folder, 'cut.glb'), join(folder, 'cut.pack')));
  assert(!existsSync(join(folder, 'cut.pack')));
});

// A triangle without normals on one joint, in a file with awkward but common animation data.
function swinging(sets = 1) {
  const doc = new gltf.Document(), buffer = doc.createBuffer();
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  const primitive = doc.createPrimitive().setAttribute('POSITION', accessor('VEC3', new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0])));
  for (let i = 0; i < sets; ++i)
    primitive.setAttribute('JOINTS_' + i, accessor('VEC4', new Uint8Array(12)))
      .setAttribute('WEIGHTS_' + i, accessor('VEC4', new Float32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])));
  const joint = doc.createNode('Hip'), hidden = doc.createNode('Hidden');
  const body = doc.createNode('Body').setMesh(doc.createMesh().addPrimitive(primitive)).setSkin(doc.createSkin().addJoint(joint));
  doc.getRoot().setDefaultScene(doc.createScene().addChild(joint).addChild(body));
  doc.createScene().addChild(hidden);
  const times = accessor('SCALAR', new Float32Array([0, 1])), moves = accessor('VEC3', new Float32Array([0, 0, 0, 0, 2, 0]));
  for (const [name, node] of [['Wave', joint], ['Wave', joint], ['', joint], ['Elsewhere', hidden]]) {
    const sampler = doc.createAnimationSampler().setInput(times).setOutput(moves);
    doc.createAnimation(name).addSampler(sampler)
      .addChannel(doc.createAnimationChannel().setTargetNode(node).setTargetPath('translation').setSampler(sampler));
  }
  return doc;
}

test('clips of the imported scene play under unique names', converter, async (t) => {
  const folder = temporary(t), input = join(folder, 'wave.glb'), output = join(folder, 'wave.pack');
  await new gltf.NodeIO().write(input, swinging());
  const { clips, frozen } = await importModel(input, output);
  assert.equal(frozen, undefined);
  assert.deepEqual(clips, ['Wave', 'Wave 2', 'Clip']);
  assert.equal(readFileSync(output).toString('latin1', 0, 8), 'SKIN0002');
});

test('a model whose animation cannot be used still arrives and says why', converter, async (t) => {
  const folder = temporary(t), input = join(folder, 'wave.glb'), output = join(folder, 'wave.pack');
  await new gltf.NodeIO().write(input, swinging(3));
  const { clips, frozen } = await importModel(input, output);
  assert.match(frozen, /eight influences/);
  assert.deepEqual(clips, []);
  assert.equal(readFileSync(output).toString('latin1', 0, 8), 'SCENE002');
});

test('a skinned character lands in its posed position', converter, () => {
  const doc = new gltf.Document(), buffer = doc.createBuffer();
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  const primitive = doc.createPrimitive()
    .setAttribute('POSITION', accessor('VEC3', new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0])))
    .setAttribute('JOINTS_0', accessor('VEC4', new Uint8Array(12)))
    .setAttribute('WEIGHTS_0', accessor('VEC4', new Float32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])));
  const joint = doc.createNode('Hip').setTranslation([0, 5, 0]);
  const body = doc.createNode('Body').setMesh(doc.createMesh().addPrimitive(primitive)).setSkin(doc.createSkin().addJoint(joint));
  doc.createScene().addChild(joint).addChild(body);
  assert.deepEqual(settle(doc), ['skeleton']);
  const still = doc.getRoot().listNodes().filter((node) => node.getMesh());
  assert.equal(still.length, 1);
  assert.equal(still[0].getSkin(), null);
  const position = still[0].getMesh().listPrimitives()[0].getAttribute('POSITION');
  assert.deepEqual([...position.getElement(1, [])], [1, 5, 0]);
});

test('posed normals stay perpendicular and other scenes stay out', converter, () => {
  const doc = new gltf.Document(), buffer = doc.createBuffer();
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  const half = Math.SQRT1_2;
  const mesh = () => doc.createMesh().addPrimitive(doc.createPrimitive()
    .setAttribute('POSITION', accessor('VEC3', new Float32Array([0, 0, 0, 1, -1, 0, 0, 0, 1])))
    .setAttribute('NORMAL', accessor('VEC3', new Float32Array([half, half, 0, half, half, 0, half, half, 0])))
    .setAttribute('JOINTS_0', accessor('VEC4', new Uint8Array(12)))
    .setAttribute('WEIGHTS_0', accessor('VEC4', new Float32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0]))));
  const joint = doc.createNode('Hip').setScale([2, 1, 1]), skin = doc.createSkin().addJoint(joint);
  const shown = doc.createScene().addChild(joint).addChild(doc.createNode('Body').setMesh(mesh()).setSkin(skin));
  doc.createScene().addChild(doc.createNode('Hidden').setMesh(mesh()).setSkin(skin));
  doc.getRoot().setDefaultScene(shown);
  settle(doc);
  const meshes = [];
  shown.traverse((node) => node.getMesh() && meshes.push(node));
  assert.deepEqual(meshes.map((node) => node.getName()), ['Body']);
  const normal = meshes[0].getMesh().listPrimitives()[0].getAttribute('NORMAL').getElement(0, []);
  for (const [i, value] of [0.4472136, 0.8944272, 0].entries()) assert(Math.abs(normal[i] - value) < 1e-5, String(normal));
});

test('a Meshopt file with separate occlusion imports', converter, async (t) => {
  const { EXTMeshoptCompression } = await import('@gltf-transform/extensions');
  const { MeshoptDecoder, MeshoptEncoder } = await import('meshoptimizer');
  const { PNG } = (await import('pngjs')).default;
  await Promise.all([MeshoptDecoder.ready, MeshoptEncoder.ready]);
  const folder = temporary(t);
  const io = new gltf.NodeIO().registerExtensions([EXTMeshoptCompression])
    .registerDependencies({ 'meshopt.decoder': MeshoptDecoder, 'meshopt.encoder': MeshoptEncoder });
  const doc = await io.read(join(template, 'models/robot.glb'));
  doc.createExtension(EXTMeshoptCompression).setRequired(true);
  const texture = doc.createTexture('shade').setMimeType('image/png').setImage(PNG.sync.write(new PNG({ width: 2, height: 2 })));
  for (const mesh of doc.getRoot().listMeshes())
    for (const primitive of mesh.listPrimitives())
      if (!primitive.getAttribute('TEXCOORD_0'))
        primitive.setAttribute('TEXCOORD_0', doc.createAccessor().setType('VEC2').setBuffer(doc.getRoot().listBuffers()[0])
          .setArray(new Float32Array(primitive.getAttribute('POSITION').getCount() * 2)));
  doc.getRoot().listMaterials()[0].setOcclusionTexture(texture);
  const file = join(folder, 'packed.glb');
  await io.write(file, doc);
  assert.match(readFileSync(file).toString('latin1'), /EXT_meshopt_compression/);
  assert((await importModel(file, join(folder, 'packed.pack'))).draws > 0);
});

test('occlusion on another UV map is skipped and the model imports', converter, async (t) => {
  const folder = temporary(t), io = new gltf.NodeIO();
  for (const shared of [false, true]) {
    const doc = new gltf.Document(), buffer = doc.createBuffer();
    const accessor = (type, ...values) => doc.createAccessor().setType(type).setArray(new Float32Array(values)).setBuffer(buffer);
    const texture = (name) => doc.createTexture(name).setMimeType('image/png').setImage(png.sync.write(new png({ width: 2, height: 2 })));
    const shade = texture('shade');
    const material = doc.createMaterial('Wall').setBaseColorTexture(texture('paint')).setOcclusionTexture(shade);
    if (shared) material.setMetallicRoughnessTexture(shade);
    material.getOcclusionTextureInfo().setTexCoord(1);
    const primitive = doc.createPrimitive().setMaterial(material)
      .setAttribute('POSITION', accessor('VEC3', 0, 0, 0, 1, 0, 0, 0, 1, 0))
      .setAttribute('NORMAL', accessor('VEC3', 0, 0, 1, 0, 0, 1, 0, 0, 1))
      .setAttribute('TEXCOORD_0', accessor('VEC2', 0, 0, 1, 0, 0, 1))
      .setAttribute('TEXCOORD_1', accessor('VEC2', 0, 0, .5, 0, 0, .5));
    doc.createScene().addChild(doc.createNode('Wall').setMesh(doc.createMesh().addPrimitive(primitive)));
    const file = join(folder, `wall-${shared}.glb`);
    await io.write(file, doc);
    const { draws, dropped } = await importModel(file, join(folder, 'wall.pack'));
    assert.deepEqual([draws, dropped], [1, ['occlusion']]);
  }
});

test('occlusion reaches the packed red channel and a missing map means none', converter, async () => {
  const image = (r, g, b) => {
    const out = new png({ width: 4, height: 4 });
    for (let i = 0; i < 16; ++i) out.data.set([r, g, b, 255], i * 4);
    return png.sync.write(out);
  };
  const doc = new gltf.Document();
  const texture = (name, ...rgb) => doc.createTexture(name).setMimeType('image/png').setImage(image(...rgb));
  const surface = texture('surface', 0, 90, 200), shade = texture('shade', 100, 0, 0);
  const bare = doc.createMaterial('Bare').setMetallicRoughnessTexture(surface);
  const shaded = doc.createMaterial('Shaded').setMetallicRoughnessTexture(surface).setOcclusionTexture(shade).setOcclusionStrength(0.5);
  const joined = doc.createMaterial('Joined').setMetallicRoughnessTexture(shade).setOcclusionTexture(shade);
  const muted = doc.createMaterial('Muted').setMetallicRoughnessTexture(shade).setOcclusionTexture(shade).setOcclusionStrength(0);
  // One roughness texel under an occlusion map with two halves.
  const halves = new png({ width: 4, height: 4 });
  for (let i = 0; i < 16; ++i) halves.data.set([i % 4 < 2 ? 0 : 255, 0, 0, 255], i * 4);
  const single = new png({ width: 1, height: 1 });
  single.data.set([0, 60, 70, 255]);
  const add = (name, data) => doc.createTexture(name).setMimeType('image/png').setImage(png.sync.write(data));
  const mixed = doc.createMaterial('Mixed').setMetallicRoughnessTexture(add('single', single)).setOcclusionTexture(add('halves', halves));
  assert.equal(await packOcclusion(doc, { PNG: png, decodeJPEG: async () => {} }), false);
  const pixel = (material) => [...png.sync.read(Buffer.from(material.getMetallicRoughnessTexture().getImage())).data.subarray(0, 4)];
  assert.deepEqual(pixel(bare), [255, 90, 200, 255]);
  assert.deepEqual(pixel(shaded), [178, 90, 200, 255]);
  assert.equal(joined.getMetallicRoughnessTexture(), shade);
  assert.equal(pixel(muted)[0], 255);
  const both = png.sync.read(Buffer.from(mixed.getMetallicRoughnessTexture().getImage()));
  assert.deepEqual([both.width, both.height, ...both.data.subarray(4, 8)], [4, 4, 0, 60, 70, 255]);
  assert.deepEqual([...both.data.subarray(8, 12)], [255, 60, 70, 255]);
  shaded.setMetallicRoughnessTexture(surface).setOcclusionTexture(shade).getOcclusionTextureInfo().setTexCoord(1);
  assert.equal(await packOcclusion(doc, { PNG: png, decodeJPEG: async () => {} }), true);
});

// A square with a colour map and a glow map. Each option changes one thing an export can do.
function glowing({ move = [0.25, 0, Math.PI / 2, 2, 2], glowMove = move, tints = [[255, 128, 0]], second = false } = {}) {
  const doc = new gltf.Document(), buffer = doc.createBuffer();
  const accessor = (type, ...values) => doc.createAccessor().setType(type).setArray(new Float32Array(values)).setBuffer(buffer);
  const image = (paint) => {
    const out = new png({ width: 4, height: 4 });
    for (let i = 0; i < 16; ++i) out.data.set(paint(i % 4, i >> 2), i * 4);
    return png.sync.write(out);
  };
  const texture = (name, paint) => doc.createTexture(name).setMimeType('image/png').setImage(image(paint));
  // The left half glows at full strength, the next column at half, the rest is dark.
  const glow = texture('glow', (x) => [...(tints[x % tints.length]).map((c) => (x === 0 ? c : x === 1 ? Math.round(c * 0.735) : 0)), 255]);
  const material = doc.createMaterial('Panel').setBaseColorTexture(texture('paint', () => [200, 200, 200, 255]))
    .setEmissiveTexture(glow).setEmissiveFactor([2, 2, 2]);
  return { doc, material, glow, accessor, texture, finish(io, file) {
    const primitive = doc.createPrimitive().setMaterial(material)
      .setAttribute('POSITION', accessor('VEC3', 0, 0, 0, 1, 0, 0, 0, 1, 0))
      .setAttribute('NORMAL', accessor('VEC3', 0, 0, 1, 0, 0, 1, 0, 0, 1))
      .setAttribute('TEXCOORD_0', accessor('VEC2', 0, 0, 1, 0, 0, 1));
    if (second) primitive.setAttribute('TEXCOORD_1', accessor('VEC2', 0, 0, .5, 0, 0, .5));
    doc.createScene().addChild(doc.createNode('Panel').setMesh(doc.createMesh().addPrimitive(primitive)));
    return { primitive, write: () => io.write(file, doc) };
  }, async transform(extensions) {
    const extension = doc.createExtension(extensions.KHRTextureTransform).setRequired(true);
    const make = ([x, y, turn, sx, sy]) => extension.createTransform().setOffset([x, y]).setRotation(turn).setScale([sx, sy]);
    if (move) material.getBaseColorTextureInfo().setExtension('KHR_texture_transform', make(move));
    if (glowMove) material.getEmissiveTextureInfo().setExtension('KHR_texture_transform', make(glowMove));
  } };
}

test('a texture offset, rotation and scale move into the UVs', converter, async (t) => {
  const extensions = await import('@gltf-transform/extensions');
  const made = glowing();
  await made.transform(extensions);
  const { primitive } = made.finish();
  assert.deepEqual(bakeTransforms(made.doc), []);
  // glTF: u' = cos*sx*u + sin*sy*v + x, v' = -sin*sx*u + cos*sy*v + y. A quarter turn, doubled, moved right.
  const uv = [...primitive.getAttribute('TEXCOORD_0').getArray()].map((x) => Math.round(x * 1e6) / 1e6);
  assert.deepEqual(uv, [0.25, 0, 0.25, -2, 2.25, 0]);
  assert.equal(made.material.getBaseColorTextureInfo().getExtension('KHR_texture_transform'), null);
  assert(!made.doc.getRoot().listExtensionsUsed().length);

  // A glow with its own mapping cannot share the UVs. It is skipped and said so.
  const apart = glowing({ glowMove: [0, 0, 0, 3, 3] });
  await apart.transform(extensions);
  apart.finish();
  assert.deepEqual(bakeTransforms(apart.doc), ['glow']);
  assert.deepEqual([apart.material.getEmissiveTexture(), ...apart.material.getEmissiveFactor()], [null, 0, 0, 0]);

  // Colour and normal maps that disagree would be wrong either way, so the import stops.
  const torn = glowing({ glowMove: null });
  torn.material.setNormalTexture(torn.texture('bumps', () => [128, 128, 255, 255]));
  await torn.transform(extensions);
  torn.finish();
  assert.throws(() => bakeTransforms(torn.doc), /textures of Panel use different texture mappings/);
  assert.match(advise('The textures of Panel use different texture mappings'), /one Mapping node/);

  const folder = temporary(t), io = new gltf.NodeIO().registerExtensions(extensions.ALL_EXTENSIONS);
  const whole = glowing();
  await whole.transform(extensions);
  await whole.finish(io, join(folder, 'panel.glb')).write();
  assert.deepEqual((await importModel(join(folder, 'panel.glb'), join(folder, 'panel.pack'))).dropped, []);
});

test('a shared glow and occlusion image keeps both channels across a size change', converter, async () => {
  const { doc, material, glow, finish } = glowing();
  const surface = new png({ width: 1, height: 1 });
  surface.data.set([0, 60, 70, 255]);
  material.setMetallicRoughnessTexture(doc.createTexture().setMimeType('image/png').setImage(png.sync.write(surface)));
  material.setOcclusionTexture(glow);
  finish();
  const tools = { PNG: png, decodeJPEG: async () => {} };
  assert.equal(await packOcclusion(doc, tools), false);
  assert.deepEqual(await packGlow(doc, tools), []);
  const packed = png.sync.read(Buffer.from(material.getMetallicRoughnessTexture().getImage()));
  // Red is the original occlusion. Alpha is the same pattern converted to linear light.
  assert.deepEqual([packed.width, packed.height], [4, 4]);
  assert.deepEqual([...packed.data.subarray(0, 12)], [255, 60, 70, 255, 187, 60, 70, 127, 0, 60, 70, 0]);
});

test('a glow texture keeps its pattern in the surface map and its colour in the factor', converter, async () => {
  const tools = { PNG: png, decodeJPEG: async () => {} };
  const made = glowing();
  made.finish();
  assert.deepEqual(await packGlow(made.doc, tools), []);
  const packed = png.sync.read(Buffer.from(made.material.getMetallicRoughnessTexture().getImage()));
  // No surface map before, so occlusion, roughness and metallic stay at one. Alpha holds the pattern.
  const near = (data) => [...data].map((x) => (Math.abs(x - 128) < 3 ? 'half' : x)); // The second column is half as bright in linear light.
  assert.deepEqual(near(packed.data.subarray(0, 16)), [255, 255, 255, 255, 255, 255, 255, 'half', 255, 255, 255, 0, 255, 255, 255, 0]);
  assert.equal(made.material.getEmissiveTexture(), null);
  assert.equal(made.material.getOcclusionTexture(), made.material.getMetallicRoughnessTexture());
  // sRGB 255, 128, 0 is linear 1, 0.216, 0. The factor of two is kept.
  const factor = made.material.getEmissiveFactor();
  assert(Math.abs(factor[0] - 2) < 0.01 && Math.abs(factor[1] - 0.432) < 0.01 && factor[2] === 0, factor.join(' '));

  // An existing surface map keeps its three channels.
  const rough = glowing();
  rough.material.setMetallicRoughnessTexture(rough.texture('surface', () => [255, 90, 200, 255]));
  rough.finish();
  assert.equal(await packOcclusion(rough.doc, tools), false);
  assert.deepEqual(await packGlow(rough.doc, tools), []);
  const both = png.sync.read(Buffer.from(rough.material.getMetallicRoughnessTexture().getImage()));
  assert.deepEqual(near(both.data.subarray(0, 8)), [255, 90, 200, 255, 255, 90, 200, 'half']);

  // Two colours cannot share one factor. The pattern stays and the note says what happened.
  const mixed = glowing({ tints: [[255, 128, 0], [0, 64, 255]] });
  mixed.finish();
  assert.deepEqual(await packGlow(mixed.doc, tools), ['glowColour']);
  assert(mixed.material.getEmissiveFactor().every((x) => x > 0));

  // On another UV map the pattern would land in the wrong place, so it is skipped.
  const apart = glowing({ second: true });
  apart.material.getEmissiveTextureInfo().setTexCoord(1);
  apart.finish();
  assert.deepEqual(await packGlow(apart.doc, tools), ['glow']);
  assert.deepEqual(apart.material.getEmissiveFactor(), [0, 0, 0]);

  const dark = glowing({ tints: [[0, 0, 0]] });
  dark.finish();
  assert.deepEqual([await packGlow(dark.doc, tools), dark.material.getEmissiveFactor()], [[], [0, 0, 0]]);
});

test('Draco geometry and WebP textures import without another export', converter, async (t) => {
  const extensions = await import('@gltf-transform/extensions');
  const { compressTexture, draco } = await import('@gltf-transform/functions');
  const draco3d = (await import('draco3dgltf')).default;
  const folder = temporary(t);
  const io = new gltf.NodeIO().registerExtensions(extensions.ALL_EXTENSIONS)
    .registerDependencies({ 'draco3d.encoder': await draco3d.createEncoderModule(), 'draco3d.decoder': await draco3d.createDecoderModule() });
  const robot = await io.read(join(template, 'models/robot.glb'));
  await robot.transform(draco());
  await io.write(join(folder, 'squeezed.glb'), robot);
  assert(glbJson(readFileSync(join(folder, 'squeezed.glb'))).extensionsRequired.includes('KHR_draco_mesh_compression'));
  const plain = await importModel(join(template, 'models/robot.glb'), join(folder, 'plain.pack'));
  const squeezed = await importModel(join(folder, 'squeezed.glb'), join(folder, 'squeezed.pack'));
  assert.deepEqual([squeezed.draws, squeezed.clips], [plain.draws, ['Idle', 'Walk', 'Turn']]);

  const made = glowing({ move: null });
  made.doc.createExtension(extensions.EXTTextureWebP).setRequired(true);
  for (const texture of made.doc.getRoot().listTextures()) await compressTexture(texture, { targetFormat: 'webp', lossless: true });
  await made.finish(io, join(folder, 'web.glb')).write();
  assert.deepEqual(glbJson(readFileSync(join(folder, 'web.glb'))).images.map((image) => image.mimeType), ['image/webp', 'image/webp']);
  assert.deepEqual((await importModel(join(folder, 'web.glb'), join(folder, 'web.pack'))).dropped, []);
});

test('the same words say what an import will do before it runs', converter, async (t) => {
  const robot = glbJson(readFileSync(join(template, 'models/robot.glb')));
  assert.deepEqual(foresee(robot), { clips: ['Idle', 'Walk', 'Turn'], refused: [], notes: [], leftOut: [], animated: true });
  assert.deepEqual(foreseeLines('robot.glb', robot), ['robot.glb plays Idle, Walk, Turn']);
  assert.equal(glbJson(new Uint8Array(40)), null);
  // The names match what the import gives duplicate, unnamed and unshown clips.
  const folder = temporary(t), io = new gltf.NodeIO();
  await io.write(join(folder, 'swing.glb'), swinging());
  const swing = glbJson(readFileSync(join(folder, 'swing.glb')));
  assert.deepEqual(foresee(swing).clips, (await importModel(join(folder, 'swing.glb'), join(folder, 'swing.pack'))).clips);

  const json = { scenes: [{ nodes: [0] }], nodes: [{ mesh: 0, skin: 0 }], meshes: [{ primitives: [{ attributes: {}, targets: [{}] }] }],
    extensionsUsed: ['KHR_materials_clearcoat', 'KHR_materials_iridescence', 'KHR_materials_transmission', 'KHR_lights_punctual'],
    materials: [{ emissiveTexture: { index: 0 } }] };
  // Transmission and clear coat are drawn (Quality::lobes). Iridescence and lights are not.
  assert.deepEqual(foresee(json), { clips: [], refused: [], notes: ['living'], leftOut: ['iridescence', 'lights'], animated: true });
  assert.deepEqual(foreseeLines('vase.glb', json).slice(-2), ['vase.glb: Its glow texture is kept as a pattern in one colour.',
    'vase.glb: It also asks for iridescence, lights. Those are not shown.']);
  // Lobe maps on UV0 without a transform are drawn and not listed. One on UV1, one with a
  // transform and the volume's thickness map are listed.
  const cloth = { materials: [{ extensions: {
    KHR_materials_sheen: { sheenColorTexture: { index: 0 }, sheenRoughnessTexture: { index: 0, texCoord: 1 } },
    KHR_materials_anisotropy: { anisotropyTexture: { index: 0, extensions: { KHR_texture_transform: { scale: [2, 2] } } } },
    KHR_materials_volume: { thicknessTexture: { index: 0 } },
    KHR_materials_specular: { specularTexture: { index: 0, texCoord: 0 } } } }] };
  assert.deepEqual(foresee(cloth).leftOut, ['the textures KHR_materials_volume.thicknessTexture, ' +
    'KHR_materials_sheen.sheenRoughnessTexture, KHR_materials_anisotropy.anisotropyTexture']);
  // KTX2 without a PNG or JPEG copy is now accepted out of the box.
  const squeezed = { textures: [{ extensions: { KHR_texture_basisu: { source: 0 } } }], images: [{ mimeType: 'image/ktx2' }] };
  assert.deepEqual(foreseeLines('crate.glb', squeezed), ['crate.glb stands still']);
  // A refusal is the first line the importer would print, with the same advice.
  const unsupported = { extensionsRequired: ['VENDOR_shiny'] };
  assert.match(foresee(unsupported).refused[0], /requires VENDOR_shiny/);
  const source = readFileSync(join(template, 'models/robot.glb')), length = source.readUInt32LE(12);
  const edited = { ...robot, extensionsUsed: ['VENDOR_shiny'], extensionsRequired: ['VENDOR_shiny'] };
  const text = Buffer.from(JSON.stringify(edited).padEnd(Math.ceil(JSON.stringify(edited).length / 4) * 4));
  const head = Buffer.alloc(20), rest = source.subarray(20 + length);
  head.writeUInt32LE(0x46546c67, 0);
  head.writeUInt32LE(2, 4);
  head.writeUInt32LE(20 + text.length + rest.length, 8);
  head.writeUInt32LE(text.length, 12);
  head.writeUInt32LE(0x4e4f534a, 16);
  writeFileSync(join(folder, 'crate.glb'), Buffer.concat([head, text, rest]));
  const refusal = await importModel(join(folder, 'crate.glb'), join(folder, 'crate.pack')).then(() => null, (error) => error);
  assert.deepEqual(failure('crate.glb', refusal).map((line) => line.replace('could not be', 'cannot be')), foreseeLines('crate.glb', edited));
  assert.match(foresee({ meshes: [{ primitives: [{ mode: 1 }] }] }).refused[0], /TRIANGLES/);
  assert.deepEqual(failure('crate.glb', Error(foresee(unsupported).refused[0])).slice(0, 2).map((line) => line.replace('could not be', 'cannot be')),
    foreseeLines('crate.glb', unsupported));
});

test('a page foresees a skipped glow texture exactly when the import skips it', converter, async (t) => {
  const extensions = await import('@gltf-transform/extensions');
  const folder = temporary(t), io = new gltf.NodeIO().registerExtensions(extensions.ALL_EXTENSIONS);
  const kept = 'Its glow texture is kept as a pattern in one colour.', skipped = report('', { draws: 1, dropped: ['glow'] })[1].slice(2);
  // Each file is imported for real, and the page reads only its JSON.
  const cases = {
    'same map': [glowing({ move: null }), false],
    'other map': [glowing({ move: null, second: true }), true, (made) => made.material.getEmissiveTextureInfo().setTexCoord(1)],
    'colour on the other map': [glowing({ move: null, second: true }), true, (made) => made.material.getBaseColorTextureInfo().setTexCoord(1)],
    'both on the other map': [glowing({ move: null, second: true }), false, (made) => {
      made.material.getBaseColorTextureInfo().setTexCoord(1);
      made.material.getEmissiveTextureInfo().setTexCoord(1);
    }],
    'occlusion on the other map': [glowing({ move: null, second: true }), false, (made) =>
      made.material.setOcclusionTexture(made.texture('shade', () => [128, 128, 128, 255])).getOcclusionTextureInfo().setTexCoord(1)],
    'same transform': [glowing(), false, (made) => made.transform(extensions)],
    'own transform': [glowing({ glowMove: [0, 0, 0, 3, 3] }), true, (made) => made.transform(extensions)],
    'transform on the glow alone': [glowing({ move: null, glowMove: [0.5, 0, 0, 1, 1] }), true, (made) => made.transform(extensions)],
    'transform on the colour alone': [glowing({ glowMove: null }), true, (made) => made.transform(extensions)],
  };
  for (const [name, [made, skips, change]] of Object.entries(cases)) {
    await change?.(made);
    const file = join(folder, name.replaceAll(' ', '-') + '.glb');
    await made.finish(io, file).write();
    const json = glbJson(readFileSync(file)), result = await importModel(file, file.replace('.glb', '.pack'));
    assert.equal(result.dropped.includes('glow'), skips, name);
    assert.equal(foresee(json).notes.includes('glow'), skips, name);
    // The page shows the sentence the import prints, and never both.
    const lines = foreseeLines('panel.glb', json).map((line) => line.replace('panel.glb: ', ''));
    assert.deepEqual([lines.includes(skipped), lines.includes(kept)], [skips, !skips], name);
    assert.equal(report('panel.glb', result).includes('panel.glb: ' + skipped), skips, name);
  }
  // From the JSON alone: a transform can name the UV map, and an occlusion map that stands alone decides it.
  const slot = (texCoord, moved) => ({ index: 0, texCoord, ...(moved ? { extensions: { KHR_texture_transform: moved } } : {}) });
  const notes = (material) => foresee({ materials: [material] }).notes;
  assert.deepEqual(notes({ pbrMetallicRoughness: { baseColorTexture: slot(0) }, emissiveTexture: slot(0, { texCoord: 1 }) }), ['glow']);
  assert.deepEqual(notes({ pbrMetallicRoughness: { baseColorTexture: slot(1) }, emissiveTexture: slot(0, { texCoord: 1 }) }), []);
  assert.deepEqual(notes({ normalTexture: slot(1), emissiveTexture: slot() }), ['glow']);
  assert.deepEqual(notes({ pbrMetallicRoughness: { metallicRoughnessTexture: slot(2) }, emissiveTexture: slot(2) }), []);
  assert.deepEqual(notes({ occlusionTexture: slot(1), emissiveTexture: slot(0) }), ['glow']);
  assert.deepEqual(notes({ emissiveTexture: slot(3) }), []);
  // One material that keeps its glow and one that loses it show both sentences.
  const mixed = foreseeLines('lamp.glb', { materials: [{ emissiveTexture: slot(0) }, { normalTexture: slot(0), emissiveTexture: slot(1) }, { name: 'Plain' }] });
  assert.deepEqual(mixed, ['lamp.glb stands still', 'lamp.glb: ' + skipped, 'lamp.glb: ' + kept]);
});

test('a saved file is taken by the running game, restarts it or is ignored', () => {
  for (const path of ['game.json', 'models/robot.glb', 'models/Hero.GLB', 'models/tree.fbx', 'models/tree.usdz', 'models/parts/leaf.usdc', 'models/textures/bark.png', 'levels/yard.glb', 'shaders/toon.slang', 'sounds/jump.wav', 'sounds/steps/Wood1.OGG'])
    assert.equal(classify(path), 'content', path);
  for (const path of ['main.cpp', 'raster.hpp', 'host/world.hpp', 'host/web/host.js', 'host/web/index.html', 'fonts/NotoSans.ttf', 'CMakeLists.txt', 'src/enemy.cpp', 'raysynapse.json'])
    assert.equal(classify(path), 'code', path);
  // Build output, editor leftovers and files the build does not read change nothing.
  for (const path of ['out/windows/player/content/models/scene.txt', 'dist/web/index.html', '.raysynapse/renderer/README.md', '.git/index', 'README.md', 'models/robot.blend',
    'models/robot.glb~', 'models/.robot.glb.swp', 'models/sub/rock.glb', 'levels/yard.fbx', 'bark.png', 'game.json.tmp', 'notes.txt', 'raysynapse.local.json', 'dev.mjs'])
    assert.equal(classify(path), null, path);
});

test('only files a build changed are sent to the game', (t) => {
  const folder = temporary(t);
  mkdirSync(join(folder, 'models'));
  writeFileSync(join(folder, 'models/robot.pack'), 'one');
  writeFileSync(join(folder, 'models/scene.txt'), 'scene 1');
  writeFileSync(join(folder, 'models/.pending-1'), 'half');
  const before = snapshot(folder);
  assert.deepEqual([...before.keys()].sort(), ['models/robot.pack', 'models/scene.txt']);
  assert.deepEqual(changedFiles(before, snapshot(folder, before)), []);
  // A build that writes the same bytes again changes nothing for the game.
  writeFileSync(join(folder, 'models/robot.pack'), 'one');
  utimesSync(join(folder, 'models/robot.pack'), new Date(), new Date(Date.now() + 5000));
  writeFileSync(join(folder, 'models/scene.txt'), 'scene 1\nsky');
  writeFileSync(join(folder, 'models/crate.pack'), 'new');
  const after = snapshot(folder, before);
  assert.notEqual(after.get('models/robot.pack').stamp, before.get('models/robot.pack').stamp);
  assert.deepEqual(changedFiles(before, after).sort(), ['models/crate.pack', 'models/scene.txt']);
  assert.deepEqual([...snapshot(join(folder, 'absent'))], []);
});

test('a failed build is reduced to what the importer or compiler said', () => {
  const imported = `[1/3] Importing models/robot.glb
FAILED: [code=1] stage/robot.pack D:/game/out/windows/stage/robot.pack
C:\\WINDOWS\\system32\\cmd.exe /C "cd /D D:\\game && node.exe import.mjs models/robot.glb stage/robot.pack --project D:/game"

models/robot.glb was not imported.
models/robot.glb has no clip named "Walk" for the action "walk".
  Its clips are "Idle", "Pace".
  Use one of them in game.json, or name the clip Walk in Blender.

ninja: build stopped: subcommand failed.
`;
  assert.equal(problemFrom(imported), 'models/robot.glb was not imported.\nmodels/robot.glb has no clip named "Walk" for the action "walk".\nIts clips are "Idle", "Pace".\nUse one of them in game.json, or name the clip Walk in Blender.');
  // The same shader is compiled for several passes. One report is enough, with its place in the file.
  const shader = `[1/9] Generating game-materials/material-toon-light-ps.wgsl
FAILED: [code=2] game-materials/material-toon-light-ps.wgsl D:/game/out/web/game-materials/material-toon-light-ps.wgsl
cmd.exe /C "cd /D D:\\game\\out\\web && slangc.exe a very long command"
error[E20001]: unexpected token
  --> D:/game/shaders/toon.slang:20:9
   |
20 | this is not slang;
   |         ^^^ unexpected identifier, expected ';'
---'
[2/9] Generating game-materials/material-toon-page-ps.wgsl
FAILED: [code=2] game-materials/material-toon-page-ps.wgsl
cmd.exe /C "another"
error[E20001]: unexpected token
ninja: build stopped: subcommand failed.
`;
  assert.equal(problemFrom(shader, 'D:\\game'), "error[E20001]: unexpected token\n--> shaders/toon.slang:20:9\n20 | this is not slang;\n|         ^^^ unexpected identifier, expected ';'");
  const code = `[1/2] Building CXX object CMakeFiles/game.dir/main.cpp.obj
FAILED: [code=2] CMakeFiles/game.dir/main.cpp.obj
cl.exe /nologo /TP long command
main.cpp
D:\\game\\main.cpp(70): error C2065: 'oops': undeclared identifier
ninja: build stopped: subcommand failed.
`;
  assert.equal(problemFrom(code, 'D:\\game'), "main.cpp(70): error C2065: 'oops': undeclared identifier");
  assert.equal(problemFrom('x'.repeat(400)).length, 220);
  assert.equal(problemFrom(''), 'The build failed. Read the terminal.');
  // One command per line reaches the game, whatever the message holds.
  assert.equal(message(7, ['problem first\r\nsecond', 'reload look']), '7\nproblem first\\nsecond\nreload look\n');
});

test('the development server adds its script to the page and nothing to a packaged game', async (t) => {
  const player = temporary(t), folder = temporary(t), shown = [];
  writeFileSync(join(player, 'index.html'), '<!doctype html><body><canvas></canvas>\n</body>');
  writeFileSync(join(player, 'game.wasm'), 'wasm');
  mkdirSync(join(folder, 'player/content/models'), { recursive: true });
  writeFileSync(join(folder, 'player/content/models/scene.txt'), 'scene 1\n');
  let missed = null;
  const site = await devServer({ player, folder, port: 0, onShown: (text) => shown.push(text), hello: () => missed });
  t.after(() => site.close());
  const base = `http://127.0.0.1:${site.server.address().port}`;
  const page = await fetch(base + '/');
  assert.match(await page.text(), /<script type="module" src="\.\/__dev\/live\.js"><\/script>\n<\/body>/);
  assert.equal(page.headers.get('cache-control'), 'no-store');
  assert.equal(readFileSync(join(player, 'index.html'), 'utf8').includes('__dev'), false);
  assert.equal((await fetch(base + '/game.wasm')).headers.get('content-type'), 'application/wasm');
  assert.match(await (await fetch(base + '/__dev/live.js')).text(), /EventSource/);
  assert.equal(await (await fetch(base + '/__dev/file/player/content/models/scene.txt?v=3')).text(), 'scene 1\n');
  for (const outside of ['/__dev/file/../secret.txt', '/__dev/file/%2e%2e/secret.txt', '/%2e%2e/%2e%2e/x', '/missing.js'])
    assert.equal((await fetch(base + outside)).status, 404, outside);

  // A page that listens receives each change once and reports the frame that showed it.
  const events = await fetch(base + '/__dev/events'), reader = events.body.getReader();
  assert.match(new TextDecoder().decode((await reader.read()).value), /connected/);
  assert.equal(site.pages(), 1);
  site.send({ serial: 4, commands: '4\nreload look\n', files: [] });
  assert.deepEqual(JSON.parse(new TextDecoder().decode((await reader.read()).value).replace(/^data: /, '')), { serial: 4, commands: '4\nreload look\n', files: [] });
  assert.equal((await fetch(base + '/__dev/shown', { method: 'POST', body: '4 ok' })).status, 204);
  assert.deepEqual(shown, ['4 ok']);
  await reader.cancel();
  // A page that opens later is first told what changed since the game was linked.
  missed = { serial: 4, commands: '4\nreload all\n', files: [{ from: 'player/content/models/scene.txt', to: '/content/models/scene.txt' }] };
  const late = (await fetch(base + '/__dev/events')).body.getReader();
  let text = '';
  while (!text.includes('data: ')) text += new TextDecoder().decode((await late.read()).value);
  assert.deepEqual(JSON.parse(text.slice(text.indexOf('data: ') + 6)), missed);
  await late.cancel();
});

test('a page that reloads after a model was removed gets the files that exist and the newest scene', async (t) => {
  const project = temporary(t), folder = temporary(t), stage = join(folder, 'imports'), player = join(folder, 'player'), installed = join(player, 'content/models');
  mkdirSync(join(project, 'models'));
  mkdirSync(stage);
  writeFileSync(join(project, 'models/robot.glb'), 'robot');
  const words = (text) => writeFileSync(join(project, 'game.json'), JSON.stringify({ player: { model: 'robot.glb' }, text: [{ words: text, at: [20, 30] }] }));
  words('Hello');
  // What a build does: import every model that is there, then install the complete set.
  const make = async () => {
    const packs = readdirSync(join(project, 'models')).sort().map((name) => name.replace('.glb', '.pack'));
    for (const pack of packs) {
      cpSync(join(project, 'models', pack.replace('.pack', '.glb')), join(stage, pack));
      writeFileSync(join(stage, pack + '.json'), JSON.stringify({ clips: [], actions: null, materials: [] }));
    }
    writeFileSync(join(stage, 'list.txt'), packs.join('\n') + '\n');
    publishModels(stage, installed, project, ['idle', 'walk']);
    return { ok: true, output: '' };
  };
  await make();

  const logs = [], stop = new AbortController();
  let push;
  const running = develop({ project, folder, player, web: true, port: 0, extra: [], make, targets: ['content'], log: (line) => logs.push(line), signal: stop.signal,
    follow: (_, onBatch) => { push = onBatch; return () => {}; } });
  const logged = async (pattern, from = 0) => {
    for (let tries = 0; tries < 2000 && !logs.slice(from).some((line) => pattern.test(line)); ++tries) await new Promise((done) => setTimeout(done, 5));
    const line = logs.slice(from).find((entry) => pattern.test(entry));
    assert(line, `No ${pattern} in\n${logs.join('\n')}`);
    return line;
  };
  const base = /http:\/\/127\.0\.0\.1:\d+/.exec(await logged(/Open http/))[0];
  // A page: every message it is sent, in order.
  const open = async () => {
    const reader = (await fetch(base + '/__dev/events')).body.getReader();
    let text = '';
    return { close: () => reader.cancel(), async next() {
      while (!/data: .*\n\n/.test(text)) text += new TextDecoder().decode((await reader.read()).value);
      const [whole, data] = /data: (.*)\n\n/.exec(text);
      text = text.slice(text.indexOf(whole) + whole.length);
      return JSON.parse(data);
    } };
  };
  // What live-client.js does with a message: fetch every file, or give up on all of them.
  const take = async (change) => {
    const got = {};
    for (const file of change.files) {
      const response = await fetch(`${base}/__dev/file/${file.from}?v=${change.serial}`);
      assert.equal(response.status, 200, `${file.from} is sent to the page and cannot be fetched`);
      got[file.to] = await response.text();
    }
    return got;
  };
  const first = await open();
  t.after(async () => {
    await first.close();
    stop.abort();
    await running;
  });
  const save = async (path, change) => {
    const from = logs.length;
    change();
    push(new Map([[path, { kind: 'content', seen: Date.now() }]]));
    const told = await first.next(), got = await take(told);
    await fetch(base + '/__dev/shown', { method: 'POST', body: `${told.serial} ok` });
    await logged(/^Updated /, from);
    return { command: told.commands.split('\n')[1], files: Object.keys(got).sort() };
  };
  const crate = join(project, 'models/crate.glb');
  assert.deepEqual(await save('models/crate.glb', () => writeFileSync(crate, 'crate')),
    { command: 'reload models', files: ['/content/models/crate.pack', '/content/models/list.txt', '/content/models/scene.txt'] });
  assert.deepEqual(await save('models/crate.glb', () => rmSync(crate)), { command: 'reload models', files: ['/content/models/list.txt', '/content/models/scene.txt'] });
  assert(!existsSync(join(installed, 'crate.pack')));
  // Text alone changes the look only, and the open page gets one small file.
  assert.deepEqual(await save('game.json', () => words('Score 7')), { command: 'reload look', files: ['/content/models/scene.txt'] });

  // The page is reloaded. Its download is the game as linked, so it is sent what changed since.
  const again = await open(), missed = await again.next(), got = await take(missed);
  await again.close();
  assert.equal(missed.commands.split('\n')[1], 'reload all');
  assert.deepEqual(Object.keys(got).sort(), ['/content/models/list.txt', '/content/models/scene.txt']);
  assert.equal(got['/content/models/list.txt'], 'robot.pack\n');
  assert.match(got['/content/models/scene.txt'], /^text\t0 20 30 20\tScore 7$/m);
  assert.doesNotMatch(got['/content/models/scene.txt'], /crate|Hello/);

  // A model that comes back is sent again, with the bytes it has now.
  await save('models/crate.glb', () => writeFileSync(crate, 'crate two'));
  const third = await open(), back = await take(await third.next());
  await third.close();
  assert.equal(back['/content/models/crate.pack'], 'crate two');
  // A file that vanished without a build is left out, and the rest still arrives.
  rmSync(join(installed, 'crate.pack'));
  const fourth = await open(), rest = await take(await fourth.next());
  await fourth.close();
  assert.deepEqual(Object.keys(rest).sort(), ['/content/models/list.txt', '/content/models/scene.txt']);
  assert.deepEqual(removedFiles(new Map([['a', {}], ['b', {}]]), new Map([['b', {}], ['c', {}]])), ['a']);
});

test('live saves and full builds use the same clips, validation and installed files', converter, async (t) => {
  const project = temporary(t), models = join(project, 'models'), stage = join(project, 'imports');
  const output = join(project, 'output'), cache = new Map(), messages = [];
  cpSync(join(template, 'models'), models, { recursive: true });
  const game = JSON.parse(readFileSync(join(template, 'game.json')));
  delete game.level; // Levels have their own test below.
  const save = () => {
    writeFileSync(join(project, 'game.json'), JSON.stringify(game));
    return refreshModels(project, stage, output, 'idle,walk', cache, (line) => messages.push(line));
  };
  assert.ok((await save()).ok);
  const scene = () => readFileSync(join(output, 'scene.txt'), 'utf8');
  const first = scene();
  assert.match(first, /robot\.pack\tidle=0\twalk=1/);
  const prop = join(models, 'prop.glb');
  cpSync(join(models, 'robot.glb'), prop);
  messages.length = 0;
  assert.ok((await save()).ok);
  assert.match(scene(), /prop\.pack/);
  assert(!messages.some(line => line.includes('robot.glb')));
  const second = scene();
  game.player.actions = { idle: 'Idle', walkk: 'Walk' };
  assert.match((await save()).output, /Rename it to "walk"/);
  assert.equal(scene(), second);
  game.player.actions = { idle: 'Idle', walk: 'Walk', turn: 'Turn' };
  writeFileSync(prop, 'broken');
  assert.match((await save()).output, /prop.glb/);
  assert.equal(scene(), second);
  rmSync(prop);
  assert.ok((await save()).ok);
  assert.equal(scene(), first);
  assert(!existsSync(join(output, 'prop.pack')));
  const full = join(project, 'build');
  await importForGame(join(models, 'robot.glb'), join(full, 'robot.pack'), project);
  writeFileSync(join(full, 'list.txt'), 'robot.pack\n');
  publishModels(full, join(project, 'built'), project, ['idle', 'walk']);
  for (const name of ['list.txt', 'scene.txt', 'robot.pack'])
    assert.deepEqual(readFileSync(join(output, name)), readFileSync(join(project, 'built', name)));
});

test('a detailed model leaves its detail beside it when the project streams', converter, async (t) => {
  const project = temporary(t), stage = join(project, 'imports'), output = join(project, 'output'), cache = new Map(), messages = [];
  cpSync(join(template, 'models'), join(project, 'models'), { recursive: true });
  const { level, ...game } = JSON.parse(readFileSync(join(template, 'game.json')));
  writeFileSync(join(project, 'game.json'), JSON.stringify(game));
  const text = readFileSync(join(template, 'CMakeLists.txt'), 'utf8'), rules = (change) => writeFileSync(join(project, 'CMakeLists.txt'), change(text));
  rules((x) => x);
  assert.deepEqual(settingsOf(project), { stream: false });
  rules((x) => x.replace('GAME_STREAM_MODELS OFF', 'GAME_STREAM_MODELS ON'));
  assert.deepEqual(settingsOf(project), { stream: true });
  rules((x) => x.replace('GAME_KEEP_SKELETONS OFF', 'GAME_KEEP_SKELETONS ON'));
  assert.deepEqual(settingsOf(project), { stream: false, animated: true });
  rules((x) => x.replace('GAME_STREAM_MODELS OFF', 'GAME_STREAM_MODELS ON'));
  // A hill with 20,000 triangles.
  const { Document, NodeIO } = await import('@gltf-transform/core');
  const doc = new Document(), buffer = doc.createBuffer(), n = 100, position = [], index = [];
  for (let z = 0; z <= n; ++z) for (let x = 0; x <= n; ++x) position.push(x / n, .1 * Math.sin(9 * x / n) * Math.cos(7 * z / n), z / n);
  for (let z = 0; z < n; ++z) for (let x = 0; x < n; ++x) { const a = z * (n + 1) + x; index.push(a, a + n + 1, a + n + 2, a, a + n + 2, a + 1); }
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  doc.createScene().addChild(doc.createNode('Hill').setMesh(doc.createMesh('Hill').addPrimitive(doc.createPrimitive()
    .setAttribute('POSITION', accessor('VEC3', new Float32Array(position))).setIndices(accessor('SCALAR', new Uint32Array(index))))));
  await new NodeIO().write(join(project, 'models/hill.glb'), doc);
  const save = async () => {
    const result = await refreshModels(project, stage, output, 'idle,walk', cache, (line) => messages.push(line));
    assert.ok(result.ok, result.output);
  };
  await save();
  assert.match(messages.join('\n'), /models\/hill\.glb: .* of its detail load while the game plays, from hill\.pages/);
  const installed = readFileSync(join(output, 'hill.pages')), pack = readFileSync(join(output, 'hill.pack'));
  assert.deepEqual(readFileSync(join(stage, 'hill.pages')), installed);
  assert(!existsSync(join(output, 'robot.pages')), 'nothing for the player');
  // Nothing changed, and nothing goes.
  await save();
  assert.deepEqual(readFileSync(join(output, 'hill.pages')), installed);
  // The switch turned off again.
  rules((x) => x);
  rmSync(join(stage, 'hill.pack'));
  await save();
  assert(!existsSync(join(output, 'hill.pages')) && readFileSync(join(output, 'hill.pack')).length > pack.length);
  rules((x) => x.replace('GAME_VIRTUAL_GEOMETRY ON', 'GAME_VIRTUAL_GEOMETRY OFF'));
  assert.deepEqual(settingsOf(project), { stream: false, virtualGeometry: false });
});

test('a model that is not a GLB saves live with the pictures beside it', converter, async (t) => {
  const project = temporary(t), models = join(project, 'models'), output = join(project, 'output'), cache = new Map(), messages = [];
  cpSync(join(template, 'models/robot.glb'), join(models, 'robot.glb'));
  writeFileSync(join(models, 'robot.fbx'), 'The source of robot.glb.');
  assert.deepEqual(modelsOf(project), ['robot.glb'], 'a project from before this takes GLB only');
  cpSync(join(template, 'CMakeLists.txt'), join(project, 'CMakeLists.txt'));
  const game = { player: { model: 'robot.glb', actions: { idle: 'Idle', walk: 'Walk' } }, scene: { objects: [{ model: 'crate.obj' }] } };
  writeFileSync(join(project, 'game.json'), JSON.stringify(game));
  writeFileSync(join(models, 'crate.obj'), 'mtllib crate.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nusemtl Wood\nf 1/1 2/2 3/3\n');
  writeFileSync(join(models, 'crate.mtl'), 'newmtl Wood\nmap_Kd wood.png\n');
  const save = async (...dirty) => {
    messages.length = 0;
    const result = await refreshModels(project, join(project, 'imports'), output, 'idle,walk', cache, (line) => messages.push(line), dirty.length ? new Map(dirty.map((path) => [path])) : undefined);
    assert.ok(result.ok, result.output);
    return result.copiedPacks;
  };
  await save();
  assert.ok(messages.some((line) => /crate\.obj: The picture wood\.png is missing/.test(line)), messages.join('\n'));
  assert.match(readFileSync(join(output, 'scene.txt'), 'utf8'), /\tcrate\.obj\.pack/);
  assert.deepEqual(modelsOf(project), ['crate.obj', 'robot.glb']);
  // Adding the picture imports the crate again and leaves the robot alone.
  const picture = new png({ width: 4, height: 4 });
  picture.data.fill(255);
  writeFileSync(join(models, 'wood.png'), png.sync.write(picture));
  assert.equal(await save('models/wood.png'), 1);
  assert.ok(!messages.some((line) => /missing|robot/.test(line)), messages.join('\n'));
  assert.equal(await save('models/wood.png'), 0);
});

test('a live HUD edit does not touch any installed pack and a rejected batch retries only dirty inputs', converter, async (t) => {
  const project = temporary(t), models = join(project, 'models'), output = join(project, 'output'), cache = new Map();
  const messages = [], config = JSON.parse(readFileSync(join(template, 'game.json')));
  delete config.level;
  cpSync(join(template, 'models'), models, { recursive: true });
  const robot = join(models, 'robot.glb'), stock = readFileSync(robot);
  for (let n = 0; n < 12; n++) writeFileSync(join(models, 'prop' + n + '.glb'), stock);
  const save = async (...paths) => {
    messages.length = 0;
    writeFileSync(join(project, 'game.json'), JSON.stringify(config));
    return refreshModels(project, join(project, 'stage'), output, 'idle,walk', cache, line => messages.push(line), new Set(paths));
  };
  const id = file => {
    const s = statSync(join(output, file), { bigint: true });
    return [s.ino, s.mtimeNs, s.ctimeNs];
  };
  assert.ok((await save()).ok);
  const packs = readdirSync(output).filter(n => n.endsWith('.pack'));
  assert.equal(packs.length, 13);
  const original = packs.map(id);
  config.text[0].words = 'Keep playing';
  const hud = await save('game.json');
  assert.equal(hud.ok, true);
  assert.deepEqual(packs.map(id), original);
  assert.equal(hud.readBytes, 0);
  assert.equal(hud.copiedPacks, 0);
  assert.equal(messages.length, 0);
  const prop = join(models, 'prop1.glb');
  const before = statSync(prop);
  writeFileSync(prop, Buffer.alloc(stock.length));
  utimesSync(prop, before.atime, before.mtime);
  assert.equal((await save('models/prop1.glb')).ok, false);
  assert.deepEqual(packs.map(id), original);
  writeFileSync(prop, stock);
  assert.equal((await save('models/prop1.glb')).ok, true);
  const installed = join(output, 'prop5.pack'), good = readFileSync(installed);
  writeFileSync(installed, Buffer.alloc(good.length));
  const recovered = await save('game.json');
  assert.equal(recovered.copiedPacks, 1);
  assert.deepEqual(readFileSync(installed), good);
  assert.deepEqual(id('robot.pack'), original[packs.indexOf('robot.pack')]);
});

test('the shipped level is the one yard.mjs writes', converter, async () => {
  const { NodeIO } = await import('@gltf-transform/core');
  const { KHRLightsPunctual } = await import('@gltf-transform/extensions');
  const bytes = Buffer.from(await new NodeIO().registerExtensions([KHRLightsPunctual]).writeBinary(buildYard()));
  assert.ok(bytes.equals(readFileSync(join(template, 'levels/yard.glb'))), 'template/levels/yard.glb drifted: run node examples/starter/yard.mjs');
  assert.equal(JSON.parse(readFileSync(join(template, 'game.json'), 'utf8')).level, 'yard.glb');
});

test('a level saves live, a broken save keeps the last level with the reason, and a full build installs the same files', converter, async (t) => {
  const project = temporary(t), stage = join(project, 'imports'), output = join(project, 'output'), cache = new Map(), messages = [];
  cpSync(join(template, 'models'), join(project, 'models'), { recursive: true });
  cpSync(join(template, 'levels'), join(project, 'levels'), { recursive: true });
  const game = JSON.parse(readFileSync(join(template, 'game.json')));
  const level = join(project, 'levels/yard.glb'), good = readFileSync(level);
  const save = (...dirty) => {
    writeFileSync(join(project, 'game.json'), JSON.stringify(game));
    messages.length = 0;
    return refreshModels(project, stage, output, 'idle,walk', cache, (line) => messages.push(line), dirty.length ? new Set(dirty) : undefined);
  };
  assert.ok((await save()).ok);
  const installed = () => readFileSync(join(output, 'yard.level'));
  const first = installed();
  assert.match(readFileSync(join(output, 'scene.txt'), 'utf8'), /^level\t\tyard\.level$/m);
  assert.equal(readFileSync(join(output, 'levels.txt'), 'utf8'), 'yard.level\n');
  assert.ok(messages.some((line) => /levels\/yard\.glb imported as a level: 5 models, 21 placements, 6 lights, 2 cameras/.test(line)), messages.join('\n'));
  // A broken save names the file, and the last level stays installed.
  writeFileSync(level, good.subarray(0, 900));
  const broken = await save('levels/yard.glb');
  assert.equal(broken.ok, false);
  assert.match(broken.output, /^levels\/yard\.glb was not imported\./m);
  assert.deepEqual(installed(), first);
  // Control: a save of the good file again is taken.
  writeFileSync(level, good);
  const recovered = await save('levels/yard.glb');
  assert.ok(recovered.ok, recovered.output);
  assert.deepEqual(installed(), first);
  // A HUD edit leaves the level alone.
  game.text[0].words = 'Keep playing';
  const hud = await save('game.json');
  assert.ok(hud.ok);
  assert.equal(hud.copiedPacks, 0);
  // A level name that is not in levels/ says what is.
  game.level = 'Yard.glb';
  const missing = await save('game.json');
  assert.equal(missing.ok, false);
  assert.match(missing.output, /names Yard\.glb as its level, but levels\/ holds yard\.glb[\s\S]*Use "yard\.glb"/);
  game.level = 'yard.glb';
  assert.ok((await save('game.json')).ok);
  // A full build installs the same bytes.
  const full = join(project, 'build');
  await importForGame(join(project, 'models/robot.glb'), join(full, 'robot.pack'), project);
  await importLevelForGame(level, join(full, 'yard.level'));
  writeFileSync(join(full, 'list.txt'), 'robot.pack\n');
  writeFileSync(join(full, 'levels.txt'), 'yard.level\n');
  publishModels(full, join(project, 'built'), project, ['idle', 'walk']);
  for (const name of ['list.txt', 'scene.txt', 'levels.txt', 'yard.level', 'robot.pack'])
    assert.deepEqual(readFileSync(join(output, name)), readFileSync(join(project, 'built', name)), name);
  // A level that cannot be a level says so by name with its problem code.
  const { Document, NodeIO } = await import('@gltf-transform/core');
  const doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene('Hero');
  const bone = doc.createNode('Bone');
  const shape = doc.createMesh('Hero').addPrimitive(doc.createPrimitive()
    .setAttribute('POSITION', doc.createAccessor().setType('VEC3').setArray(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0])).setBuffer(buffer)));
  scene.addChild(bone).addChild(doc.createNode('Hero').setMesh(shape).setSkin(doc.createSkin('Rig').addJoint(bone)));
  const hero = join(project, 'levels/hero.glb');
  await new NodeIO().write(hero, doc);
  const skinned = await importLevelForGame(hero, join(project, 'hero.level')).then(() => null, (error) => error);
  assert.equal(skinned?.code, 'RS-LEVEL-INVALID');
  assert.match(skinned.message, /levels\/hero\.glb: "Hero" is a skinned mesh/);
  assert.match(skinned.steps.join(' '), /models\//);
  assert(!existsSync(join(project, 'hero.level')));
});

test('starter CMake switches transcoder cleanly in both orders, rejects mismatch, and packs match mode (C-new-1)', converter, async (t) => {
  const studio = process.platform === 'win32' ? findVisualStudio(process.env) : null;
  const bundled = studio ? bundledTools(studio) : {};
  const cmake = which('cmake', process.env) ?? (bundled.cmake && existsSync(bundled.cmake) ? bundled.cmake : null);
  if (!cmake) return t.skip('CMake not found on PATH or Visual Studio');

  const work = temporary(t);
  // Minimal stub renderer so the real template CMakeLists.txt configures offline with zero FetchContent.
  const fakeRenderer = join(work, 'renderer');
  mkdirSync(join(fakeRenderer, 'engine'), { recursive: true });
  mkdirSync(join(fakeRenderer, 'examples/starter'), { recursive: true });
  writeFileSync(join(fakeRenderer, 'engine/CMakeLists.txt'), [
    'option(ENGINE_BASIS_TRANSCODER "transcoder" OFF)',
    'add_library(engine_device INTERFACE)',
    'add_library(engine::device ALIAS engine_device)',
    'add_library(engine_stage INTERFACE)',
    'add_library(engine::stage ALIAS engine_stage)',
    'add_library(engine_text INTERFACE)',
    'add_library(engine::text ALIAS engine_text)',
    'add_library(engine_sound INTERFACE)',
    'add_library(engine::sound ALIAS engine_sound)',
    'add_library(engine_input INTERFACE)',
    'add_library(engine::input ALIAS engine_input)',
    'add_library(engine_save INTERFACE)',
    'add_library(engine::save ALIAS engine_save)',
    // Every staging function the template calls, so a new one cannot break this stub.
    ...[...new Set(readFileSync(join(template, 'CMakeLists.txt'), 'utf8').match(/\bengine_stage_\w+/g))]
      .map((name) => `function(${name} target)\nendfunction()`),
  ].join('\n'));
  writeFileSync(join(fakeRenderer, 'examples/starter/import.mjs'), '');
  writeFileSync(join(fakeRenderer, 'examples/starter/publish.mjs'), '');

  const project = join(work, 'proj');
  cpSync(template, project, { recursive: true });
  writeFileSync(join(project, 'raysynapse.json'), JSON.stringify({ title: 'CacheCheck', renderer: pin }));

  const emptyCache = join(work, 'empty-cache');
  const fullCache = join(work, 'full-cache');
  mkdirSync(emptyCache, { recursive: true });
  mkdirSync(join(fullCache, 'transcoder'), { recursive: true });
  writeFileSync(join(fullCache, 'transcoder/basisu_transcoder.cpp'), '// stub\n');

  // The template configures natively only on Windows. Elsewhere take its browser branch, as a
  // web build would: this test only configures, so the host compiler never builds it.
  const platformArgs = process.platform === 'win32' ? [] : ['-DEMSCRIPTEN=ON'];
  const configure = (buildDir, extraArgs, basisEnvDir) =>
    spawnSync(cmake, [
      '-S', project, '-B', buildDir,
      `-DRAYSYNAPSE_ROOT=${fakeRenderer.replaceAll('\\', '/')}`,
      `-DNODE_EXECUTABLE=${process.execPath.replaceAll('\\', '/')}`,
      ...platformArgs,
      ...extraArgs,
    ], {
      encoding: 'utf8',
      env: { ...process.env, RAYSYNAPSE_BASIS_DIR: basisEnvDir },
    });
  const cacheValue = (buildDir, key) => {
    const text = readFileSync(join(buildDir, 'CMakeCache.txt'), 'utf8');
    const m = new RegExp(`^${key}:[^=]+=([^\\r\\n]+)$`, 'm').exec(text);
    return m ? m[1].trim() : null;
  };

  // Order 1: fast (empty cache -> OFF), then compressed (full cache -> ON) in the same folder.
  const b1 = join(work, 'build-fast-then-comp');
  let r = configure(b1, ['-DGAME_TEXTURES=fast', '-DENGINE_BASIS_CACHE_DIR='], emptyCache);
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.equal(cacheValue(b1, 'GAME_TEXTURES'), 'fast');
  assert.equal(cacheValue(b1, 'ENGINE_BASIS_TRANSCODER'), 'OFF');

  r = configure(b1, ['-DGAME_TEXTURES=compressed', `-DENGINE_BASIS_CACHE_DIR=${fullCache.replaceAll('\\', '/')}`], fullCache);
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.equal(cacheValue(b1, 'GAME_TEXTURES'), 'compressed');
  assert.equal(cacheValue(b1, 'ENGINE_BASIS_TRANSCODER'), 'ON');

  // Order 2: compressed (full cache -> ON), then fast (empty cache -> OFF) in the same folder.
  const b2 = join(work, 'build-comp-then-fast');
  r = configure(b2, ['-DGAME_TEXTURES=compressed', `-DENGINE_BASIS_CACHE_DIR=${fullCache.replaceAll('\\', '/')}`], fullCache);
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.equal(cacheValue(b2, 'GAME_TEXTURES'), 'compressed');
  assert.equal(cacheValue(b2, 'ENGINE_BASIS_TRANSCODER'), 'ON');

  r = configure(b2, ['-DGAME_TEXTURES=fast', '-DENGINE_BASIS_CACHE_DIR='], emptyCache);
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.equal(cacheValue(b2, 'GAME_TEXTURES'), 'fast');
  assert.equal(cacheValue(b2, 'ENGINE_BASIS_TRANSCODER'), 'OFF');

  // Explicit mismatch (GAME_TEXTURES=compressed with ENGINE_BASIS_TRANSCODER=OFF) must fail configure.
  const b3 = join(work, 'build-mismatch');
  r = configure(b3, ['-DGAME_TEXTURES=compressed', '-DENGINE_BASIS_TRANSCODER=OFF'], fullCache);
  assert.notEqual(r.status, 0, 'CMake must reject GAME_TEXTURES=compressed when ENGINE_BASIS_TRANSCODER=OFF');
  assert.match(r.stderr + r.stdout, /GAME_TEXTURES=compressed requires ENGINE_BASIS_TRANSCODER=ON/);

  // Packager belt-and-suspenders guard refuses to package a mismatched cache.
  const badPkgProj = join(work, 'bad-pkg');
  mkdirSync(join(badPkgProj, 'out/windows/player'), { recursive: true });
  writeFileSync(join(badPkgProj, 'out/windows/CMakeCache.txt'), 'GAME_TEXTURES:STRING=compressed\nENGINE_BASIS_TRANSCODER:BOOL=OFF\n');
  assert.throws(() => packageWindows(badPkgProj, 'BadPkg'), /GAME_TEXTURES=compressed but ENGINE_BASIS_TRANSCODER is OFF/);

  // Inspect actual packs produced by fast vs compressed mode on a textured GLB.
  const doc = new gltf.Document(), buf = doc.createBuffer();
  const img = doc.createTexture('albedo').setMimeType('image/png')
    .setImage(png.sync.write({ width: 16, height: 16, data: Buffer.alloc(16 * 16 * 4, 200) }));
  const mat = doc.createMaterial('M').setBaseColorTexture(img);
  const pos = doc.createAccessor().setType('VEC3').setArray(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0])).setBuffer(buf);
  const nrm = doc.createAccessor().setType('VEC3').setArray(new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1])).setBuffer(buf);
  const uv = doc.createAccessor().setType('VEC2').setArray(new Float32Array([0, 0, 1, 0, 0, 1])).setBuffer(buf);
  const prim = doc.createPrimitive().setMaterial(mat).setAttribute('POSITION', pos).setAttribute('NORMAL', nrm).setAttribute('TEXCOORD_0', uv);
  doc.createScene('S').addChild(doc.createNode('N').setMesh(doc.createMesh('M').addPrimitive(prim)));
  const texGlb = join(project, 'models/tex.glb');
  await new gltf.NodeIO().write(texGlb, doc);

  const fastInfo = await importForGame(texGlb, join(work, 'tex-fast.pack'), project, { textures: 'fast' });
  assert.equal(fastInfo.textures[0].storedFormat, 'srgb8');
  if (!basisTestSkipReason('all')) {
    const compInfo = await importForGame(texGlb, join(work, 'tex-comp.pack'), project, { textures: 'compressed' });
    assert.equal(compInfo.textures[0].storedFormat, 'uastcsrgb');
  }
});
