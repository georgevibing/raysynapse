// SPDX-License-Identifier: MIT
// The command line of the package without a browser: steps, hints, guides, new projects. recipes.page.test.mjs plays pages with it.
//   node --test packages/raysynapse/cli.test.mjs
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test, { after } from 'node:test';
import { pathToFileURL } from 'node:url';
import { compile } from './build.mjs';
import { guides, writeGuides } from './docs.mjs';

// A package as somebody installs it, without what a compiler makes.
const root = mkdtempSync(join(tmpdir(), 'raysynapse-cli-')), own = join(root, 'node_modules/raysynapse'), dist = join(root, 'dist');
after(() => rmSync(root, { recursive: true, force: true }));
mkdirSync(join(own, 'template'), { recursive: true });
for (const name of ['cli', 'template', 'AGENTS.md']) cpSync(join(import.meta.dirname, name), join(own, name), { recursive: true });
writeFileSync(join(own, 'package.json'), '{ "name": "raysynapse", "version": "1.2.3", "type": "module" }');
compile(dist);
writeGuides(dist, join(own, 'docs'));
const part = (name) => import(pathToFileURL(join(own, 'cli', name)).href); // Windows takes no plain path here.
const { parseSteps, keyOf, describe } = await part('shot.mjs'), { judge, lightOf } = await part('judge.mjs'), { read, find, also } = await part('docs.mjs');
const run = (args, cwd = root) => { const { status, stdout, stderr } = spawnSync(process.execPath, [join(own, 'cli/raysynapse.mjs'), ...args], { cwd, encoding: 'utf8' }); return { status, text: stdout + stderr }; };

test('steps are read, and a wrong one is named', () => {
  assert.deepEqual(parseSteps(['shot:start', 'hold:w+shift:2', 'top', 'view:0,5,9:0,1,0', 'until:game.won', 'drag:200,0']).map((step) => step.do), ['shot', 'hold', 'shot', 'shot', 'until', 'drag']);
  assert.deepEqual(keyOf('w'), { code: 'KeyW', key: 'w', windowsVirtualKeyCode: 87 });
  assert.equal(keyOf('space').code, 'Space');
  for (const wrong of ['jump:w', 'hold:w', 'hold:w:-1', 'click:3', 'view:1,2:3', 'press:hyper']) assert.throws(() => parseSteps([wrong]), /needs|No step|No key|take/, wrong);
});

test('a picture is judged by its numbers', () => {
  const half = lightOf(Uint8Array.from({ length: 4000 }, (_, i) => (i % 4 === 3 || i >= 2000 ? 255 : 0)));
  assert.deepEqual([half.mean, half.dark, half.bright, half.black, half.white, half.colour], [0.5, 0, 1, 50, 50, 0]);
  const fine = { mean: 0.45, dark: 0.1, middle: 0.4, bright: 0.85, black: 0, white: 0.2, colour: 0.2 };
  assert.deepEqual(judge(fine), []);
  assert.match(judge({ ...fine, bright: 0.01, dark: 0 })[0], /black/);
  assert.match(judge({ ...fine, dark: 0.5, bright: 0.52 })[0], /one flat colour/);
  assert.match(judge({ ...fine, white: 20 })[0], /pure white/);
  assert.match(judge({ ...fine, dark: 0.4, bright: 0.55 })[0], /Little contrast/);
  assert.match(describe({ errors: ['boom (src/main.ts:3)'], pictures: [], notes: [], answers: [], console: [], scene: null }), /^FAILED: 1 error\n {2}error: boom \(src\/main\.ts:3\)/);
});

test('the guides answer everyday questions with the right piece', () => {
  const pages = read(), titles = new Set(pages.flatMap(({ sections }) => sections.map(({ title }) => title)));
  for (const title of Object.keys(also)) assert.ok(titles.has(title), `No section is called ${title} any more`);
  for (const [words, title] of [['glowing sign', 'Make signs, windows and screens glow'], ['wet street', 'Wet ground, puddles and mirrors'], ['enemy chases player', 'Find the way'], ['first person camera', "See through the player's eyes"], ['health bar', 'Put words, menus and labels over the picture'], ['collision with walls', 'Let things fall, collide and break'], ['save game', 'Save and keep settings'], ['instancing', 'Place many copies'], ['smoke', 'Add fire, rain and sparks'], ['sunset', 'Looks to start from'], ['load glb model', 'Load models and place copies']])
    assert.equal(find(pages, words.split(' ')).pieces[0].title, title, words);
  assert.equal(find(pages, ['Exposure']).pieces[0].title, 'Exposure');
  assert.match(find(pages, ['renderer.addLight']).pieces[0].text, /^- `addLight\(/);
  assert.match(find(pages, ['physics']).pieces[0].text, /Too long to print whole/);
  assert.deepEqual(find(pages, ['zzyzx']).pieces, []);
});

test('an answer is short, names its file and links to pages that exist', () => {
  for (const words of [[], ['light'], ['physics'], ['how', 'do', 'I', 'move', 'the', 'camera'], ['Renderer'], ['recipes']]) {
    const { status, text } = run(['docs', ...words]);
    assert.equal(status, 0, text);
    assert.ok(text.length < 8500, `${words}: ${text.length}`);
    if (words.length) assert.match(text, /node_modules\/raysynapse\/docs\//);
  }
  const missing = run(['docs', 'zzyzx']);
  assert.equal(missing.status, 1);
  assert.match(missing.text, /^FAILED: Nothing here is about zzyzx\.\nTo fix it: /);
  const map = new Set([...guides(dist).keys()]);
  for (const [name, text] of guides(dist)) for (const [, target] of text.matchAll(/\]\(([^)\s]+)\)/g)) if (!/^(https:|#)/.test(target)) assert.ok(map.has(target.split('#')[0]), `${name} links to ${target}`);
});

test('new makes a project, and leaves what is there', () => {
  assert.equal(run(['new', 'My Game']).status, 0);
  const game = join(root, 'My Game'), made = JSON.parse(readFileSync(join(game, 'package.json'), 'utf8'));
  assert.equal(made.name, 'my-game');
  assert.equal(made.dependencies.raysynapse, '1.2.3');
  assert.ok(made.scripts.dev && made.devDependencies.vite);
  for (const file of ['.gitignore', 'index.html', 'src/main.ts', 'src/look.ts', 'tsconfig.json', 'CLAUDE.md']) assert.ok(existsSync(join(game, file)), file);
  const notes = readFileSync(join(game, 'AGENTS.md'), 'utf8');
  assert.match(notes, /^# This game/);
  assert.match(notes, /node_modules\/raysynapse\/AGENTS\.md/);
  assert.match(run(['new', 'My Game']).text, /^FAILED: My Game already has /);
  assert.match(run(['new']).text, /^FAILED: new needs a folder/);

  // Into a project where npm install came first.
  const there = join(root, 'there');
  mkdirSync(there);
  writeFileSync(join(there, 'package.json'), JSON.stringify({ name: 'mine', version: '3.0.0', scripts: { test: 'echo "Error: no test specified" && exit 1', lint: 'eslint' }, dependencies: { raysynapse: 'file:../x.tgz' } }));
  assert.equal(run(['new', '.'], there).status, 0);
  const kept = JSON.parse(readFileSync(join(there, 'package.json'), 'utf8'));
  assert.deepEqual([kept.name, kept.version, kept.dependencies.raysynapse, kept.scripts.lint, kept.scripts.test, kept.type], ['mine', '3.0.0', 'file:../x.tgz', 'eslint', undefined, 'module']);
});

test('init adds its lines once and keeps the rest', () => {
  const project = join(root, 'project'), file = join(project, 'AGENTS.md');
  mkdirSync(project);
  writeFileSync(file, '# Rules\n\nUse tabs.\n');
  writeFileSync(join(project, 'CLAUDE.md'), 'Be brief.\n');
  assert.match(run(['init'], project).text, /Changed AGENTS\.md\nCLAUDE\.md does not name AGENTS\.md/);
  const once = readFileSync(file, 'utf8');
  assert.match(once, /^# Rules\n\nUse tabs\.\n\n<!-- raysynapse:start -->/);
  run(['init'], project);
  assert.equal(readFileSync(file, 'utf8'), once);
  writeFileSync(file, once.replace('It changes often', 'Old words') + '\nMore of mine.\n');
  run(['init'], project);
  assert.equal(readFileSync(file, 'utf8'), once + '\nMore of mine.\n');
  assert.equal(readFileSync(join(project, 'CLAUDE.md'), 'utf8'), 'Be brief.\n');
  writeFileSync(file, once.replace('<!-- raysynapse:end -->', ''));
  assert.match(run(['init'], project).text, /^FAILED: AGENTS\.md has only one of the two/);
});

test('mistakes on the command line are answered, also as data', () => {
  assert.match(run(['shoot']).text, /^FAILED: No command is called shoot\.\nTo fix it: Commands are shot, docs/);
  assert.match(run(['shot', '--sise', '3']).text, /^FAILED: Unknown option '--sise'/);
  assert.match(run(['shot', 'nowhere/index.html']).text, /^FAILED: nowhere\/index\.html does not exist/);
  assert.deepEqual(Object.keys(JSON.parse(run(['model', 'none.glb', '--json']).text)), ['ok', 'error']);
  assert.match(run([]).text, /^npx raysynapse <command>/);
});

test('the notes for agents stay short and name commands and files that exist', () => {
  const notes = readFileSync(join(own, 'AGENTS.md'), 'utf8'), help = run(['help']).text;
  assert.ok(notes.split('\n').length < 80 && notes.length < 6000, 'Agents read this file in every session');
  for (const [, command] of notes.matchAll(/npx raysynapse (\w+)/g)) assert.ok(help.includes(`\n  ${command} `) || command === 'help', command);
  for (const [, path] of notes.matchAll(/`((?:docs|template)\/[\w/]+\.(?:md|ts))`/g)) assert.ok(existsSync(join(own, path)), path);
});
