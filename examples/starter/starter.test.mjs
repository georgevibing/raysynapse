// SPDX-License-Identifier: MIT
// Project creation, pinning, packaging, options, messages and model import. No compiler, browser or GPU starts.
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { test } from 'node:test';
import { inflateRawSync } from 'node:zlib';
import { checkout, createProject, repositoryUrl, revisionOf } from './create.mjs';
import { advise, importModel, packOcclusion, settle } from './import.mjs';
import { fileName, foreign, imports, packageWeb, packageWindows, serveFolder, zip } from './package.mjs';
import { SLANG, parse } from './run.mjs';
import { publishModels } from './publish.mjs';
import { check } from './template/host/web/support.js';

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

test('a project is complete, named and pinned to one renderer revision', (t) => {
  const { folder, title } = createProject(join(temporary(t), 'my-first_game'), { renderer: pin });
  assert.equal(title, 'My first game');
  for (const file of ['main.cpp', 'raster.hpp', 'CMakeLists.txt', 'dev', 'dev.cmd', 'dev.mjs', 'README.md', '.gitignore', '.gitattributes', 'raysynapse.json',
    'models/robot.glb', 'fonts/NotoSans.ttf', 'fonts/OFL.txt', 'shaders/toon.slang', 'shaders/dissolve.slang', 'host/web/host.js', 'host/web/support.js'])
    assert(existsSync(join(folder, file)), file);
  assert.deepEqual(JSON.parse(readFileSync(join(folder, 'raysynapse.json'), 'utf8')), { title, renderer: pin });
  // The checkout that made it is used on this computer only and is never committed.
  const local = JSON.parse(readFileSync(join(folder, 'raysynapse.local.json'), 'utf8'));
  assert.equal(resolve(folder, local.renderer), resolve(import.meta.dirname, '../..'));
  const ignored = readFileSync(join(folder, '.gitignore'), 'utf8').split('\n');
  for (const line of ['out/', 'dist/', '.raysynapse/', 'raysynapse.local.json']) assert(ignored.includes(line), line);
  assert.equal(readFileSync(join(folder, 'dev.cmd'), 'latin1').includes('dev.mjs'), true);
});

test('a project made without a checkout holds only the pin', (t) => {
  const { folder } = createProject(join(temporary(t), 'solo'), { renderer: pin, local: false });
  assert(!existsSync(join(folder, 'raysynapse.local.json')));
  assert.throws(() => createProject(join(temporary(t), 'none'), { renderer: { ...pin, revision: 'main' }, local: false }), /40-character commit/);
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
  assert.deepEqual(readdirSync(join(folder, '.raysynapse')).filter((name) => !name.endsWith('.partial')), []);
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
    ['MyGame.exe', 'content', 'content/models', 'content/models/a.pack', 'shaders', 'shaders/scene-ps.dxil']);
  assert.equal(made.program, join(project, 'dist/windows/MyGame.exe'));
  assert(existsSync(join(project, 'dist/MyGame-windows.zip')));
  // A second run replaces the first completely.
  rmSync(join(player, 'shaders/scene-ps.dxil'));
  packageWindows(project, 'My game');
  assert(!existsSync(join(project, 'dist/windows/shaders/scene-ps.dxil')));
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
  const made = packageWeb(project, 'My game');
  assert.deepEqual(readdirSync(made.folder).sort(), ['game.data', 'game.js', 'game.wasm', 'host.js', 'index.html', 'support.js']);
  assert.deepEqual(Object.keys(unzip(readFileSync(made.archive))).sort(), readdirSync(made.folder).sort());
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
  assert.equal((await get('/game.js')).status, 404);
  assert.equal((await get('/games/mygame/%2e%2e/%2e%2e/secret')).status, 404);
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
  const adapter = { info: { isFallbackAdapter: false } };
  assert.deepEqual(await check({ gpu: { requestAdapter: async () => adapter }, secure: true, agent: chrome }), { ok: true, adapter, slow: false, title: '', steps: [] });
  assert.equal((await check({ gpu: { requestAdapter: async () => ({ info: { isFallbackAdapter: true } }) }, secure: true, agent: chrome })).slow, true);
  // The page asks before it loads the game.
  const host = readFileSync(join(template, 'host/web/host.js'), 'utf8');
  assert(host.indexOf('await check(') < host.indexOf("import('./game.js')") && host.indexOf('await check(') < host.indexOf("download('game.data'"));
});

test('the file a developer edits stays short', () => {
  const lines = readFileSync(join(template, 'main.cpp'), 'utf8').split('\n').length;
  assert(lines < 150, `main.cpp has ${lines} lines`);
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

test('imports the sample model and rejects a damaged one with advice', converter, async (t) => {
  const folder = temporary(t), robot = join(template, 'models/robot.glb');
  const { clips } = await importModel(robot, join(folder, 'robot.pack'));
  assert.deepEqual(clips, ['Idle', 'Walk']); // main.cpp asks for these words.
  assert.equal(readFileSync(join(folder, 'robot.pack')).toString('latin1', 0, 8), 'SKIN0001');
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
  assert.equal(readFileSync(output).toString('latin1', 0, 8), 'SKIN0001');
});

test('a model whose animation cannot be used still arrives and says why', converter, async (t) => {
  const folder = temporary(t), input = join(folder, 'wave.glb'), output = join(folder, 'wave.pack');
  await new gltf.NodeIO().write(input, swinging(3));
  const { clips, frozen } = await importModel(input, output);
  assert.match(frozen, /eight influences/);
  assert.deepEqual(clips, []);
  assert.equal(readFileSync(output).toString('latin1', 0, 8), 'SCENE001');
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
