// SPDX-License-Identifier: MIT
// Every recipe and the starter, played with the finished package in a browser with a graphics card.
//   make npm
//   RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/recipes.page.test.mjs
// Set RECIPE to a part of a title to play only that one, and SHOTS to a folder to keep the pictures.
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test, { after } from 'node:test';
import { pathToFileURL } from 'node:url';
import { files } from './cli/serve.mjs';
import { shoot } from './cli/shot.mjs';
import { recipes } from './recipes.mjs';

const { RAYSYNAPSE_PACKAGE, RECIPE = '', SHOTS } = process.env, skip = RAYSYNAPSE_PACKAGE ? false : 'Set RAYSYNAPSE_PACKAGE';
const src = join(import.meta.dirname, 'template/src'), out = SHOTS ? resolve(SHOTS) : mkdtempSync(join(tmpdir(), 'raysynapse-recipes-'));
after(() => { if (!SHOTS) rmSync(out, { recursive: true, force: true }); });
const names = ['', '/sound', '/input', '/save', '/navigation', '/physics', '/animation', '/particles'];
const page = (script) => `<!doctype html><meta charset="utf-8"><style>html,body{margin:0;height:100%}canvas{display:block;width:100%;height:100%}</style><canvas></canvas><div id="message"></div>
<script type="importmap">${JSON.stringify({ imports: Object.fromEntries(names.map((name) => ['raysynapse' + name, `/lib/${name.slice(1) || 'index'}.js`])) })}</script><script type="module" src="${script}"></script>`;
// The light and the ground that a game has already when it uses a recipe.
const stage = (own) => `import { createRenderer } from 'raysynapse';
import { looks, settings } from '/look';
const canvas = document.querySelector('canvas'), renderer = await createRenderer({ canvas, quality: 'high',${own ? " shaders: './shaders.json'," : ''} ...settings(looks.afternoon) });
renderer.spawn(renderer.createShape('box', { name: 'ground', size: [80, 0.1, 80], material: { base: [0.3, 0.3, 0.28, 1], roughness: 0.9 } }), { position: [0, -0.06, 0] });
renderer.camera.position = [0, 2, 6];
renderer.camera.target = [0, 1, 0];
renderer.start(() => {});
`;

async function play(name, code, steps, more = {}, own = null) {
  const server = await files(resolve(RAYSYNAPSE_PACKAGE, 'dist'), (path) => {
    if (path === '/') return { text: page(code ? '/recipe.js' : '/main') };
    if (path === '/recipe.js') return { text: code };
    if (own && path === '/shaders.json') return { file: own };
    if (path === '/robot.glb') return { file: join(import.meta.dirname, '../../examples/starter/template/models/robot.glb') };
    // A character with a face, and a line of speech.
    if (path === '/speaker.glb') return { file: join(import.meta.dirname, '../../examples/first-words/speaker.glb') };
    if (path === '/sounds/welcome.mp3') return { file: join(import.meta.dirname, '../../examples/first-words/voice/nobody.mp3') };
    if (path.startsWith('/lib/')) return { file: join(resolve(RAYSYNAPSE_PACKAGE, 'dist'), path.slice(5)) };
    return /^\/[a-z]+$/.test(path) ? { text: stripTypeScriptTypes(readFileSync(join(src, path + '.ts'), 'utf8')), type: 'text/javascript' } : null;
  });
  try {
    const report = await shoot({ target: server.url, steps, out: join(out, name.replace(/\W+/g, '-').toLowerCase()), width: 960, height: 540, timeout: 90, warm: 20, ...more });
    assert.ok(report.scene, [...report.errors, ...report.notes].join('\n'));
    return report;
  } finally {
    await server.close();
  }
}
const shot = { do: 'shot', name: 'picture', view: null };

/** Compile the surface shaders of a recipe with the command of the package. */
async function compiled(shaders) {
  if (!shaders.length) return null;
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-recipe-')), file = join(folder, 'shaders.json');
  after(() => rmSync(folder, { recursive: true, force: true }));
  mkdirSync(join(folder, 'src'));
  for (const { name, code } of shaders) writeFileSync(join(folder, 'src', `${name}.slang`), code);
  const command = await import(pathToFileURL(join(resolve(RAYSYNAPSE_PACKAGE), 'cli/shaders.mjs')));
  await command.shaders([join(folder, 'src')], { out: file, json: true });
  return file;
}

for (const { title, code, shaders } of recipes()) test(title, { skip: skip || !title.toLowerCase().includes(RECIPE.toLowerCase()) }, async () => {
  const own = await compiled(shaders), js = stripTypeScriptTypes(code), imports = js.match(/^import .*;$/gm) ?? [];
  const report = await play(title, `${imports.join('\n').replaceAll("'./", "'/")}\n${stage(own)}\n${js.replace(/^import .*;$/gm, '')}\nglobalThis.done = true;`, [{ do: 'until', code: 'globalThis.done' }, { do: 'wait', seconds: 0.5 }, shot], {}, own);
  assert.deepEqual(report.errors, []);
  assert.ok(report.pictures.length === 1 && report.pictures[0].light.bright > 0.2, JSON.stringify(report.pictures));
});
test('the starter', { skip: skip || !'the starter'.includes(RECIPE.toLowerCase()) }, async () => {
  const at = { do: 'eval', code: "[...renderer.objects].find(({ model }) => model.name === 'robot.glb').position.toArray()" };
  const report = await play('the starter', null, [at, { ...shot, name: 'start' }, { do: 'hold', keys: [{ code: 'KeyW', key: 'w', windowsVirtualKeyCode: 87 }], seconds: 1.5 }, at, { ...shot, name: 'walked' }]);
  assert.deepEqual(report.errors, []);
  const [from, to] = report.answers.map(({ value }) => value);
  assert.ok(to[2] < from[2] - 2, `The hero walks away from the camera: ${from} to ${to}`);
});
