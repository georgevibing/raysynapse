// The public types: every change shows in api.d.ts, and strict projects compile against them.
//   node --test packages/raysynapse/types.test.mjs
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { cpSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test, { after } from 'node:test';
import { api, apiPage, compile } from './build.mjs';
import { recipes } from './recipes.mjs';

const root = resolve(import.meta.dirname, '../..'), folder = mkdtempSync(join(tmpdir(), 'raysynapse-types-')), dist = join(folder, 'dist');
after(() => rmSync(folder, { recursive: true, force: true }));
compile(dist);

const check = (files, options = {}) => {
  const config = join(folder, 'tsconfig.json');
  writeFileSync(config, JSON.stringify({
    compilerOptions: {
      target: 'ES2022', module: 'ESNext', moduleResolution: 'Bundler', lib: ['ES2022', 'DOM', 'DOM.Iterable'], types: [], strict: true, noEmit: true,
      exactOptionalPropertyTypes: true, noUncheckedIndexedAccess: true, skipLibCheck: false, paths: { raysynapse: [join(dist, 'index.d.ts')], 'raysynapse/sound': [join(dist, 'sound.d.ts')], 'raysynapse/input': [join(dist, 'input.d.ts')], 'raysynapse/save': [join(dist, 'save.d.ts')], 'raysynapse/navigation': [join(dist, 'navigation.d.ts')], 'raysynapse/physics': [join(dist, 'physics.d.ts')], 'raysynapse/animation': [join(dist, 'animation.d.ts')], 'raysynapse/particles': [join(dist, 'particles.d.ts')] }, ...options,
    },
    files,
  }));
  const done = spawnSync(process.execPath, [join(root, 'node_modules/typescript/lib/tsc.js'), '-p', config], { encoding: 'utf8' });
  return done.stdout + done.stderr;
};

test('api.d.ts shows the public types as they are', () => {
  const saved = readFileSync(join(import.meta.dirname, 'api.d.ts'), 'utf8').replaceAll('\r\n', '\n');
  assert.ok(saved === api(dist), 'The public types changed. Run node packages/raysynapse/build.mjs --api, review the change and say in CHANGELOG.md what a game has to do');
});

test('the page of the types is current', () => {
  assert.ok(readFileSync(join(root, 'docs/typescript-api.md'), 'utf8').replaceAll('\r\n', '\n') === apiPage(dist), 'docs/typescript-api.md is old. Run node packages/raysynapse/build.mjs --api');
});

test('the example compiles in a strict project', () => {
  assert.equal(check([join(root, 'examples/typescript/main.ts')]), '');
});

test('the code of the guide and the package page compiles', () => {
  for (const guide of ['docs/typescript.md', 'packages/raysynapse/README.md']) {
    const file = join(folder, 'guide.ts');
    writeFileSync(file, [...readFileSync(join(root, guide), 'utf8').replaceAll('\r\n', '\n').matchAll(/```ts\n([\s\S]*?)```/g)].map((m) => m[1]).join('\n'));
    assert.equal(check([file]), '', guide);
  }
});

test('the starter and every recipe compile', () => {
  const starter = join(import.meta.dirname, 'template/src'), own = join(folder, 'recipes');
  cpSync(starter, own, { recursive: true });
  const files = recipes().map(({ title, code }, i) => {
    const file = join(own, `recipe-${i}-${title.replace(/\W+/g, '-')}.ts`);
    writeFileSync(file, `import type { Renderer } from 'raysynapse';\ndeclare const renderer: Renderer, canvas: HTMLCanvasElement;\n${code}`);
    return file;
  });
  assert.ok(files.length > 8);
  assert.equal(check([join(own, 'main.ts'), join(own, 'skies.ts'), ...files]), '');
});

test('mistakes are errors in the editor', () => {
  const file = join(folder, 'mistakes.ts');
  writeFileSync(file, `import { createRenderer, type Renderer } from 'raysynapse';
import { createSounds, groups, type Sounds } from 'raysynapse/sound';
import { createDevices, cross, type Actions } from 'raysynapse/input';
export async function right(canvas: HTMLCanvasElement): Promise<Renderer> {
  const renderer = await createRenderer({ canvas, quality: 'high', effects: { fog: { extinction: 0.01 } } });
  renderer.effects.finish.bloomFilter = 'pyramid';
  renderer.lighting.direction = [1, 2, 3];
  renderer.lighting.direction = { x: 1, y: 2, z: 3 };
  const box = renderer.createShape('box', { size: [1, 2, 3], material: { roughness: 0.4 } });
  renderer.spawn(box, { scale: 2 }).position.x += 1;
  return renderer;
}
export async function heard(renderer: Renderer): Promise<Sounds> {
  const sounds = await createSounds({ voices: 64 }), voice = sounds.play('hum', { at: { x: 1, y: 2, z: 3 }, space: { reach: 20, curve: 'linear' }, group: groups.music });
  sounds.stop(voice, 0.5);
  sounds.stop(groups.all);
  sounds.listen(renderer.camera);
  return sounds;
}
const list = { walk: { type: 'stick', bindings: [cross('KeyW', 'KeyA', 'KeyS', 'KeyD'), 'Pad.leftStick'] }, jump: { bindings: ['Space'] }, accept: { bindings: ['Enter'], set: 'menu' } } as const;
export async function played(canvas: HTMLCanvasElement): Promise<Actions<typeof list>> {
  const devices = await createDevices({ canvas }), player = devices.actions(list, { invertLookY: true }), inline = devices.actions({ fire: { bindings: ['Mouse.left', 'Joystick.button3'], set: 'fight' } });
  devices.poll();
  if (player.pressed('jump') && inline.down('fire')) player.enable('menu', true);
  inline.enable('fight');
  const [x, y] = player.step(1 / 60).stick('walk'), change = player.heard(), any: Actions = player;
  if (change && x + y > 0) player.bind(change);
  any.pressed(change?.action ?? 'jump');
  player.settings = { ...player.settings, stickTurn: { x: 3, y: 2 } };
  return player;
}
export function asked(player: Actions<typeof list>): void {
  // @ts-expect-error
  player.pressed('jmp');
  // @ts-expect-error
  player.pressed('walk');
  // @ts-expect-error
  player.enable('mnu');
  // @ts-expect-error
  player.settings = { mouseTrun: 1 };
  // @ts-expect-error
  player.bind('jump', ['Spcae']);
}
export async function wrong(renderer: Renderer, canvas: HTMLCanvasElement, sounds: Sounds): Promise<void> {
  // @ts-expect-error
  sounds.play('hum', { volum: 1 });
  // @ts-expect-error
  sounds.play('hum', { space: { curve: 'steep' } });
  // @ts-expect-error
  sounds.play('hum', { group: 'music' });
  // @ts-expect-error
  sounds.state.playing = 1;
  // @ts-expect-error
  await createRenderer({ canvas, quality: 'ultra' });
  // @ts-expect-error
  await createRenderer({ canvas, effects: { fog: { density: 1 } } });
  // @ts-expect-error
  renderer.effects.finish.bloomFilter = 'pyramids';
  // @ts-expect-error
  renderer.effects.fog.extinction = '1';
  // @ts-expect-error
  renderer.lighting.direction = [1, 2];
  // @ts-expect-error
  renderer.createShape('box', { radius: 1 });
  // @ts-expect-error
  renderer.stats.scene.draws = 1;
}
`);
  assert.equal(check([file]), '');
});
