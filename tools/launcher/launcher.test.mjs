// The menu without a terminal, compiler, browser or GPU. Child processes are short Node scripts.
import assert from 'node:assert/strict';
import { EventEmitter } from 'node:events';
import { copyFileSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { PassThrough } from 'node:stream';
import { test } from 'node:test';
import { TARGETS, createHost, main } from '../dev.mjs';
import { jobHost, listening, open, openBrowser } from './app.mjs';
import { projects, remember } from '../projects.mjs';
import { library } from './library.mjs';
import { intent, menu, navigate, preferences, results, selected } from './menu.mjs';
import { paint, render } from './screen.mjs';

const press = (state, ...names) => names.map((name) => navigate(state, { name, sequence: name })).at(-1);
const text = (frame) => frame.map((row) => row.map((cell) => cell[0]).join('')).join('\n');
// The real Makefile and checkout, with no tools and no builds unless listed.
function bare(tools = [], built = false, platform = process.platform) {
  const host = createHost();
  host.platform = platform;
  host.env = { PATH: tools.length ? '/tools' : '' };
  host.isExecutable = (file) => tools.some((tool) => new RegExp(`[\\\\/]${tool}(\\.exe)?$`).test(file));
  const real = host.isFile;
  host.isFile = (file) => built || (real(file) && !/[\\/]out[\\/]/.test(file.slice(host.root.length)) && !file.includes('blender'));
  host.prepare = async () => {};
  host.out = host.err = () => {};
  return host;
}

test('every player that dev knows is in the menu with a command', () => {
  for (const platform of ['win32', 'linux', 'darwin']) {
    const { items } = library(bare([], true, platform));
    assert.equal(new Set(items.map((item) => item.id)).size, items.length);
    for (const name of Object.keys(TARGETS)) {
      const item = items.find(({ id }) => id === name);
      assert(item, name);
      assert.equal(item.fields.player.includes('native'), platform === 'win32' && Boolean(TARGETS[name].native), name);
      for (const player of item.fields.player) assert(item.plan({ ...item.values, player }).commands.length, name);
    }
  }
});

test('an entry says whether it is ready, needs a build or needs tools', () => {
  const find = (host) => library(host).items.find(({ id }) => id === 'particles');
  const values = { player: 'web' };
  assert.equal(find(bare([], true)).plan(values).state, 'ready');
  const missing = find(bare()).plan(values);
  assert.equal(missing.state, 'setup');
  assert(missing.missing.includes('Emscripten') && missing.advice.some((line) => line.includes('EMSDK')));
  assert.equal(find(bare(['make', 'cmake', 'ninja', 'emcmake', 'slangc'])).plan(values).state, 'build');
});

for (const platform of ['win32', 'linux']) test(`choices reach the ${platform} player and survive a restart`, () => {
  const state = menu(library(bare([], true, platform)).items);
  assert.equal(selected(state).group, 0);
  state.index = results(state).findIndex(({ id }) => id === 'game');
  const game = selected(state);
  assert.match(game.action.commands.at(-1), /pipeline/);
  state.field = Object.keys(game.fields).indexOf('renderer');
  assert.equal(press(state, 'right'), 'save');
  assert.doesNotMatch(game.action.commands.at(-1), /pipeline/);
  press(state, 'escape');
  press(state, 'f');
  const again = menu(library(bare([], true)).items, JSON.parse(JSON.stringify(preferences(state))));
  const kept = again.items.find(({ id }) => id === 'game');
  assert.equal(kept.values.renderer, 'Forward');
  assert.equal(kept.star, true);
  // Damaged settings fall back to the defaults.
  assert.equal(menu(library(bare([], true)).items, { stars: 4, options: { game: { renderer: 9 } } }).items.find(({ id }) => id === 'game').values.renderer, 'Pipeline');
});

test('a build asks first, missing tools explain themselves and a ready player starts', () => {
  const at = (host) => {
    const state = menu(library(host).items);
    state.index = results(state).findIndex(({ id }) => id === 'particles');
    return state;
  };
  const ready = at(bare([], true));
  assert.equal(intent(selected(ready)), 'Play');
  assert.equal(press(ready, 'return'), 'run');
  const build = at(bare(['make', 'cmake', 'ninja', 'emcmake', 'slangc']));
  assert.equal(press(build, 'return'), undefined);
  assert.equal(build.modal, 'confirm');
  assert.equal(press(build, 'return'), 'run');
  const setup = at(bare());
  press(setup, 'return');
  assert.equal(setup.modal, 'info');
  assert.match(text(render(setup, 100, 30)), /Missing[^]*Emscripten/);
});

test('search text is never a command and every size draws a full frame', () => {
  const state = menu(library(bare()).items);
  press(state, '/');
  for (const letter of 'relay') navigate(state, { name: letter, sequence: letter });
  assert(results(state).some(({ id }) => id === 'relay'));
  press(state, 'escape');
  for (const [width, height] of [[20, 5], [40, 12], [60, 18], [80, 24], [120, 34], [240, 70]])
    for (const item of results(state)) {
      state.index = results(state).indexOf(item);
      for (const modal of [null, 'info', 'help']) {
        state.modal = modal;
        const frame = render(state, width, height, 1.5);
        assert.equal(frame.length, height);
        assert(frame.every((row) => row.length === width - 1));
      }
      state.modal = null;
    }
  const frame = render(state, 80, 24);
  assert(paint(frame).length > 1000);
  assert.equal(paint(frame, frame), '');
  assert.doesNotMatch(paint(frame, undefined, false), /38;2/);
});

test('projects beside the checkout are found and unrelated folders are not', (t) => {
  const parent = mkdtempSync(join(tmpdir(), 'menu-'));
  t.after(() => rmSync(parent, { recursive: true, force: true }));
  const write = (name, content) => {
    mkdirSync(join(parent, name));
    writeFileSync(join(parent, name, 'raysynapse.json'), content);
  };
  mkdirSync(join(parent, 'checkout'));
  copyFileSync(join(import.meta.dirname, '../../Makefile'), join(parent, 'checkout/Makefile'));
  write('mine', '{"title":"Mine","root":"../checkout"}');
  write('other', '{"title":"Other","root":"../elsewhere"}');
  write('broken', '{');
  // A pinned project names this checkout in a local file and starts with dev.mjs.
  write('pinned', '{"title":"Pinned","renderer":{"repository":"https://example.org/r.git","revision":"' + 'a'.repeat(40) + '"}}');
  writeFileSync(join(parent, 'pinned/raysynapse.local.json'), '{"renderer":"../checkout"}');
  write('cloned', '{"title":"Cloned","renderer":{"repository":"https://example.org/r.git","revision":"' + 'a'.repeat(40) + '"}}');
  const host = Object.assign(bare([], true), { root: join(parent, 'checkout') });
  assert.deepEqual(projects(host).map(({ title, entry }) => [title, entry]), [['Mine', 'run.mjs'], ['Pinned', 'dev.mjs']]);
  // A folder cannot mark itself as trusted, regardless of its name or its builds.
  const find = () => menu(library(host).items);
  let state = find();
  assert.notEqual(selected(state).id, 'project:mine');
  state.index = results(state).findIndex(({ id }) => id === 'project:mine');
  assert.equal(press(state, 'return'), undefined);
  assert.equal(state.modal, 'confirm');
  const shown = text(render(state, 240, 40));
  assert(shown.includes(join(parent, 'mine')) && /only if you trust it/.test(shown));
  // Once accepted or created here it comes first and starts directly.
  remember(host, join(parent, 'mine'));
  state = find();
  assert.equal(selected(state).id, 'project:mine');
  assert.equal(press(state, 'return'), 'run');
});

test('a job streams its output, reports the page and stops its whole process tree', { timeout: 60000 }, async (t) => {
  const host = createHost(), control = new AbortController(), lines = [];
  t.after(async () => {
    control.abort();
    await jobHost.last?.catch?.(() => {});
  });
  let url;
  const child = 'require("node:http").createServer().listen(0,"127.0.0.1",function(){console.log("Open http://127.0.0.1:"+this.address().port+"/ now")})';
  // The server is a grandchild, as it is behind make and cmd.
  const nested = `require("node:child_process").spawn(process.execPath,["-e",${JSON.stringify(child)}],{stdio:"inherit"})`;
  const served = new Promise((done) => {
    const session = jobHost(host, { signal: control.signal, log: (line) => lines.push(line), serving: (at) => done(url = at) });
    session.finished = session.run({ file: process.execPath, args: ['-e', nested], cwd: host.root });
    jobHost.last = session.finished;
  });
  await served;
  assert.equal(await listening(url, control.signal), true);
  control.abort();
  assert.equal((await jobHost.last).interrupted, true);
  assert(lines.some((line) => line.startsWith('Open http')));
  // The port is free again, so the grandchild is gone.
  const port = Number(new URL(url).port);
  for (let tries = 0; ; ++tries) {
    const free = await new Promise((done) => {
      const probe = createServer().once('error', () => done(false)).listen(port, '127.0.0.1', () => probe.close(() => done(true)));
    });
    if (free) break;
    assert(tries < 100, 'The server is still running');
    await new Promise((done) => setTimeout(done, 50));
  }
});

test('only local pages reach the browser, as one argument', () => {
  const calls = [];
  const start = (...args) => (calls.push(args), Object.assign(new EventEmitter(), { unref() {} }));
  openBrowser('http://127.0.0.1:8080/?hearth&water', process.env, start);
  assert.equal(calls[0][1].at(-1), 'http://127.0.0.1:8080/?hearth&water');
  for (const url of ['https://example.com/', 'file:///etc/passwd', 'http://127.0.0.1:80@example.com/', 'http://127.0.0.1:8080/ & calc'])
    assert.throws(() => openBrowser(url, process.env, start), /Only pages/);
});

test('the menu opens, runs a tool, returns and restores the terminal', { timeout: 60000 }, async (t) => {
  const host = bare([], true);
  const input = new PassThrough(), output = new PassThrough();
  const control = new AbortController();
  t.after(() => control.abort());
  const raw = [];
  input.setRawMode = (on) => raw.push(on);
  Object.assign(output, { columns: 100, rows: 30 });
  // Only changed cells are sent, so keep the screen as a terminal would.
  const screen = Array.from({ length: 30 }, () => Array(100).fill(' '));
  let written = '', x = 0, y = 0;
  output.on('data', (data) => {
    written += data;
    for (const [, row, column, other, letter] of String(data).matchAll(/\x1b\[(\d+);(\d+)H|(\x1b\[[?\d;]*[A-Za-z])|([^])/gu))
      if (row) [y, x] = [row - 1, column - 1];
      else if (letter && !other) screen[y][x++] = letter;
  });
  const until = async (pattern) => {
    const shown = () => screen.map((row) => row.join('')).join('\n');
    for (let tries = 0; !pattern.test(shown()); ++tries) {
      assert(tries < 1000, `${pattern} never appeared in\n${shown()}`);
      await new Promise((done) => setTimeout(done, 10));
    }
  };
  const closed = open(host, { input, output, signal: control.signal });
  await until(/Night Shift/);
  input.write('2');
  await until(/Check this computer/);
  input.write('\r');
  await until(/Completed/);
  input.write('\r');
  await until(/Enter Run/);
  input.write('q');
  assert.equal(await closed, 0);
  assert.deepEqual(raw, [true, false]);
  assert.match(written, /\x1b\[\?25h\x1b\[\?1049l/);
});

test('without a terminal start prints the list and exits', async () => {
  const host = bare(), lines = [];
  host.interactive = false;
  host.out = host.err = (line) => lines.push(line);
  assert.equal(await main(['start'], host), 0);
  assert.match(lines.join('\n'), /Tidal Relay[^]*interactive terminal/);
});
