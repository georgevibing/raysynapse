// SPDX-License-Identifier: MIT
// Content-stable player-key stamp and Ninja incrementality for game.json-only edits.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { pathToFileURL } from 'node:url';
import { ImportError, PLAYER_KEY_FILE, playerKey, writePlayerKey } from './import.mjs';
import { refreshModels } from './publish.mjs';
import { bundledTools, findVisualStudio, which } from '../../tools/toolchain.mjs';

const here = import.meta.dirname;
const template = join(here, 'template');
const realImporter = join(here, 'import.mjs');
const realPublisher = join(here, 'publish.mjs');
const gltf = await import('@gltf-transform/core').catch(() => null);
const png = await import('pngjs').then((m) => m.default.PNG, () => null);
if (process.env.CI && (!gltf || !png)) throw Error('The model importer is not installed. Run pnpm install --frozen-lockfile before the tests.');
const converter = { skip: (!gltf || !png) && 'Run pnpm install first' };

const temporary = (t) => {
  const folder = mkdtempSync(join(tmpdir(), 'player-key-'));
  t.after(() => rmSync(folder, { recursive: true, force: true, maxRetries: 5 }));
  return folder;
};

const baseGame = () => ({
  $schema: './game.schema.json',
  player: {
    model: 'robot.glb',
    actions: { idle: 'Idle', walk: 'Walk' },
    size: 1.6,
  },
  scene: {
    sky: [0.3, 0.45, 0.7],
    sun: { toward: [0.5, 1, 0.45], light: [3.4, 3.1, 2.7] },
    objects: [],
  },
  materials: {},
  text: [{ words: 'Hello', at: [34, 88], size: 20, when: 'wide' }],
});

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

// Rewrite a file ensuring its mtime strictly advances past reference paths (handles coarse filesystems).
async function writeNewer(file, content, refPaths = []) {
  const floor = Math.max(0, ...refPaths.filter(existsSync).map((p) => statSync(p).mtimeMs));
  for (let attempt = 0; attempt < 25; ++attempt) {
    await sleep(attempt === 0 ? 25 : 50);
    writeFileSync(file, content);
    if (statSync(file).mtimeMs > floor) return;
  }
}

test('playerKey hashes only player.model and ordered player.actions and preserves stamp on non-player edits', async (t) => {
  const project = temporary(t);
  const stamp = join(project, 'imports/player-key.sha256');
  const gameFile = join(project, 'game.json');

  const game = baseGame();
  writeFileSync(gameFile, JSON.stringify(game, null, 2));
  const first = writePlayerKey(project, stamp);
  assert.match(first.key, /^[0-9a-f]{64}$/);
  assert.equal(first.changed, true);
  assert.equal(readFileSync(stamp, 'utf8'), first.key + '\n');
  const beforeStat = statSync(stamp, { bigint: true });

  // Non-player edits: sky, sun, objects, player.size, materials, text, level, schema, formatting.
  const edited = {
    text: [{ words: 'Updated HUD', at: [60, 140], size: 28, when: 'always' }],
    materials: { 'robot.glb': { Shell: { colour: [0.1, 0.6, 0.9], roughness: 0.3 } } },
    scene: {
      sky: [0.55, 0.3, 0.25],
      sun: { toward: [0.2, 0.9, 0.3], light: [4.5, 2.2, 1.2] },
      objects: [{ model: 'prop.glb', at: [2, 0, -1], turn: 45, size: 1.2 }],
    },
    level: 'yard.glb',
    player: { model: 'robot.glb', actions: { idle: 'Idle', walk: 'Walk' }, size: 2.4 },
  };
  await writeNewer(gameFile, JSON.stringify(edited), [stamp]);
  const same = writePlayerKey(project, stamp);
  assert.equal(same.key, first.key);
  assert.equal(same.changed, false);
  const afterStat = statSync(stamp, { bigint: true });
  assert.equal(afterStat.mtimeNs, beforeStat.mtimeNs, 'unchanged player key must not rewrite stamp');

  // Reordering player.actions changes sidecar/list order and must invalidate the key.
  edited.player.actions = { walk: 'Walk', idle: 'Idle' };
  writeFileSync(gameFile, JSON.stringify(edited));
  const reordered = writePlayerKey(project, stamp);
  assert.notEqual(reordered.key, first.key);
  assert.equal(reordered.changed, true);

  // Changing a clip name invalidates.
  edited.player.actions = { idle: 'Idle', walk: 'Run' };
  writeFileSync(gameFile, JSON.stringify(edited));
  const clipChanged = playerKey(project);
  assert.notEqual(clipChanged, first.key);
  assert.notEqual(clipChanged, reordered.key);

  // Changing player.model invalidates.
  edited.player = { model: 'hero.glb', actions: { idle: 'Idle', walk: 'Walk' } };
  writeFileSync(gameFile, JSON.stringify(edited));
  assert.notEqual(playerKey(project), first.key);

  // Omitted actions equals explicit empty actions.
  writeFileSync(gameFile, JSON.stringify({ player: { model: 'hero.glb' } }));
  const omitted = playerKey(project);
  writeFileSync(gameFile, JSON.stringify({ player: { model: 'hero.glb', actions: {} } }));
  assert.equal(playerKey(project), omitted);
});

test('import.mjs --player-key validates game.json with the same error codes and preserves existing stamp on failure', (t) => {
  const project = temporary(t);
  const stamp = join(project, 'stage/player-key.sha256');
  const gameFile = join(project, 'game.json');
  const run = (...args) => spawnSync(process.execPath, [realImporter, ...args], { encoding: 'utf8' });

  writeFileSync(gameFile, JSON.stringify(baseGame()));
  const ok = run('--player-key', project, stamp);
  assert.equal(ok.status, 0, ok.stderr);
  const goodBytes = readFileSync(stamp);
  const goodMtime = statSync(stamp, { bigint: true }).mtimeNs;

  // Bad CLI usage exits 2 (including removed --project form).
  assert.equal(run('--player-key', project).status, 2);
  assert.equal(run('--player-key', '--project', project, stamp).status, 2);

  const cases = [
    ['corrupt JSON', '{ "player": ', 'RS-IMPORT-GAME-JSON'],
    ['unknown key', JSON.stringify({ ...baseGame(), scene: { objekts: [] } }), 'RS-IMPORT-GAME-KEY'],
    ['invalid value', JSON.stringify({ player: { model: 'robot.glb', size: -5 } }), 'RS-IMPORT-GAME-VALUE'],
    ['missing game.json', null, 'RS-IMPORT-GAME-MISSING'],
  ];
  for (const [label, text, expectedCode] of cases) {
    if (text === null) rmSync(gameFile, { force: true });
    else writeFileSync(gameFile, text);
    assert.throws(() => writePlayerKey(project, stamp), (err) => err instanceof ImportError && err.code === expectedCode, label);
    const failed = run('--player-key', project, stamp);
    assert.equal(failed.status, 1, label);
    assert.match(failed.stderr, /game\.json cannot be used\./, label);
    const problemLine = failed.stderr.split(/\r?\n/).find((line) => line.startsWith('RS_PROBLEM '));
    assert(problemLine, `${label}: missing RS_PROBLEM line`);
    const problem = JSON.parse(problemLine.slice('RS_PROBLEM '.length));
    assert.equal(problem.code, expectedCode, label);
    assert.equal(problem.stage, 'import', label);
    assert.deepEqual(readFileSync(stamp), goodBytes, `${label}: stamp bytes must be preserved`);
    assert.equal(statSync(stamp, { bigint: true }).mtimeNs, goodMtime, `${label}: stamp mtime must be preserved`);
  }

  // Bad CLI usage exits 2.
  assert.equal(run('--player-key', project, stamp, 'extra').status, 2);
});

test('Ninja build via extracted template CMake block skips model imports on non-player edits, invalidates on player edits, preserves output on corrupt JSON, and falls back with older tools', async (t) => {
  const studio = process.platform === 'win32' ? findVisualStudio(process.env) : null;
  const bundled = studio ? bundledTools(studio) : {};
  const findTool = (name) => which(name, process.env) ?? (bundled[name] && existsSync(bundled[name]) ? bundled[name] : null);
  const cmake = findTool('cmake');
  const ninja = findTool('ninja');
  if (!cmake || !ninja) return t.skip('CMake and Ninja not found on PATH or Visual Studio');

  // Extract the real content pipeline block verbatim from examples/starter/template/CMakeLists.txt.
  const templateCmake = readFileSync(join(template, 'CMakeLists.txt'), 'utf8');
  const startMarker = 'if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/game.json")';
  const endMarker = 'add_custom_target(content DEPENDS ${files})';
  const startIdx = templateCmake.indexOf(startMarker);
  const endIdx = templateCmake.indexOf(endMarker);
  assert(startIdx >= 0 && endIdx > startIdx, 'Could not extract content pipeline block from template/CMakeLists.txt');
  const contentBlock = templateCmake.slice(startIdx, endIdx + endMarker.length);

  const work = temporary(t);
  const fakeEngine = join(work, 'engine-root');
  mkdirSync(join(fakeEngine, 'examples/starter'), { recursive: true });
  const importLog = join(work, 'imports.log');

  // Mock importer: delegates --player-key to the real import.mjs, and mocks GLB packing while recording every model import.
  const mockImporterSrc = `
import { spawnSync } from 'node:child_process';
import { appendFileSync, mkdirSync, writeFileSync } from 'node:fs';
import { basename, dirname, resolve } from 'node:path';
import { bindActions, readGame } from ${JSON.stringify(pathToFileURL(realImporter).href)};

const args = process.argv.slice(2);
if (args[0] === '--player-key') {
  const r = spawnSync(process.execPath, [${JSON.stringify(realImporter)}, ...args], { stdio: 'inherit' });
  process.exit(r.status ?? 1);
}
let project = null;
const pos = [];
for (let i = 0; i < args.length; ++i) {
  if (args[i] === '--project') project = args[++i];
  else if (args[i] === '--textures') ++i;
  else if (args[i].startsWith('--')) continue;
  else pos.push(args[i]);
}
const [input, output] = pos;
const game = readGame(project);
const clips = ['Idle', 'Walk', 'Turn'];
const actions = basename(input) === game.player.model ? bindActions('models/' + basename(input), game.player.actions, clips) : null;
mkdirSync(dirname(resolve(output)), { recursive: true });
writeFileSync(output, 'PACK:' + basename(input) + ':' + JSON.stringify(actions));
writeFileSync(output + '.json', JSON.stringify({ clips, actions, materials: ['Shell'] }) + '\\n');
appendFileSync(${JSON.stringify(importLog)}, basename(input) + '\\n');
`;
  writeFileSync(join(fakeEngine, 'examples/starter/import.mjs'), mockImporterSrc);
  writeFileSync(
    join(fakeEngine, 'examples/starter/publish.mjs'),
    `import { spawnSync } from 'node:child_process';
const r = spawnSync(process.execPath, [${JSON.stringify(realPublisher)}, ...process.argv.slice(2)], { stdio: 'inherit' });
process.exit(r.status ?? 1);
`,
  );

  const project = join(work, 'game');
  mkdirSync(join(project, 'models'), { recursive: true });
  writeFileSync(join(project, 'models/robot.glb'), 'stub-robot-v1');
  writeFileSync(join(project, 'models/prop.glb'), 'stub-prop-v1');
  const game = baseGame();
  const gameFile = join(project, 'game.json');
  writeFileSync(gameFile, JSON.stringify(game, null, 2));
  writeFileSync(
    join(project, 'CMakeLists.txt'),
    [
      'cmake_minimum_required(VERSION 3.28)',
      'project(PlayerKeyTest LANGUAGES NONE)',
      'set(engine "${RAYSYNAPSE_ROOT}")',
      'set(content "${CMAKE_BINARY_DIR}/player/content")',
      'set(GAME_TEXTURES "fast")',
      'set(import_options)',
      'set(model_options)',
      contentBlock,
      '',
    ].join('\n'),
  );

  const buildDir = join(work, 'build');
  const configure = (rootDir, outDir) => spawnSync(cmake, [
    '-S', project, '-B', outDir, '-G', 'Ninja',
    `-DCMAKE_MAKE_PROGRAM=${ninja.replaceAll('\\', '/')}`,
    `-DRAYSYNAPSE_ROOT=${rootDir.replaceAll('\\', '/')}`,
    `-DNODE_EXECUTABLE=${process.execPath.replaceAll('\\', '/')}`,
  ], { encoding: 'utf8' });
  const build = (outDir = buildDir) => spawnSync(cmake, ['--build', outDir, '--target', 'content'], { encoding: 'utf8' });
  const resetLog = () => writeFileSync(importLog, '');
  const readLog = () => readFileSync(importLog, 'utf8').split(/\r?\n/).filter(Boolean).sort();

  const stampPath = join(buildDir, 'imports/player-key.sha256');
  const scenePath = join(buildDir, 'player/content/models/scene.txt');
  const listPath = join(buildDir, 'player/content/models/list.txt');
  const robotPack = join(buildDir, 'player/content/models/robot.pack');
  const propPack = join(buildDir, 'player/content/models/prop.pack');

  // 1. Cold configure + build imports both models and publishes scene.txt.
  resetLog();
  let r = configure(fakeEngine, buildDir);
  assert.equal(r.status, 0, r.stderr || r.stdout);
  r = build();
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.deepEqual(readLog(), ['prop.glb', 'robot.glb']);
  assert.equal(readFileSync(stampPath, 'utf8'), playerKey(project) + '\n');
  assert.match(readFileSync(scenePath, 'utf8'), /^sky\t0\.3 0\.45 0\.7$/m);
  const stampMtime1 = statSync(stampPath, { bigint: true }).mtimeNs;

  // 2. Non-player game.json edit (sky, sun, size, material, text) -> 0 model imports, settings published.
  resetLog();
  game.scene.sky = [0.6, 0.2, 0.1];
  game.scene.sun.light = [4.5, 2.2, 1.2];
  game.player.size = 2.2;
  game.materials = { 'robot.glb': { Shell: { colour: [0.1, 0.6, 0.9] } } };
  game.text[0].words = 'Fast iterate';
  await writeNewer(gameFile, JSON.stringify(game, null, 2), [stampPath, scenePath]);
  r = build();
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.deepEqual(readLog(), [], 'non-player game.json edit must trigger 0 model imports');
  assert.equal(statSync(stampPath, { bigint: true }).mtimeNs, stampMtime1, 'stamp must remain untouched');
  const sceneAfterNonPlayer = readFileSync(scenePath, 'utf8');
  assert.match(sceneAfterNonPlayer, /^sky\t0\.6 0\.2 0\.1$/m);
  assert.match(sceneAfterNonPlayer, /^model\t2\.2 0 0 0 0\trobot\.pack\tidle=0\twalk=1$/m);
  assert.match(sceneAfterNonPlayer, /^material\t1 0\.1 0\.6 0\.9 1 0 0 0 0 0\trobot\.pack\tShell$/m);
  assert.match(sceneAfterNonPlayer, /^text\t1 34 88 20\tFast iterate$/m);

  // 3. Changing player.actions invalidates models and updates list.txt/scene.txt.
  resetLog();
  game.player.actions = { idle: 'Idle', walk: 'Walk', turn: 'Turn' };
  await writeNewer(gameFile, JSON.stringify(game, null, 2), [stampPath, scenePath]);
  r = build();
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.deepEqual(readLog(), ['prop.glb', 'robot.glb']);
  assert.match(readFileSync(listPath, 'utf8'), /^robot\.pack\tidle=0\twalk=1\tturn=2$/m);

  // 4. Changing player.model invalidates models and promotes prop.glb.
  resetLog();
  game.player.model = 'prop.glb';
  game.materials = {};
  await writeNewer(gameFile, JSON.stringify(game, null, 2), [stampPath, scenePath]);
  r = build();
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.deepEqual(readLog(), ['prop.glb', 'robot.glb']);
  assert.match(readFileSync(listPath, 'utf8'), /^prop\.pack\tidle=0\twalk=1\tturn=2\nrobot\.pack\n$/);

  // 5. Corrupted JSON fails with RS-IMPORT-GAME-JSON, runs 0 model imports, and preserves previous working outputs.
  const goodScene = readFileSync(scenePath);
  const goodList = readFileSync(listPath);
  const goodRobot = readFileSync(robotPack);
  const goodProp = readFileSync(propPack);
  const goodStamp = readFileSync(stampPath);
  resetLog();
  await writeNewer(gameFile, '{ "player": ', [stampPath, scenePath]);
  r = build();
  assert.notEqual(r.status, 0, 'corrupted game.json must fail build');
  assert.match(r.stdout + r.stderr, /RS-IMPORT-GAME-JSON/);
  assert.deepEqual(readLog(), []);
  assert.deepEqual(readFileSync(scenePath), goodScene);
  assert.deepEqual(readFileSync(listPath), goodList);
  assert.deepEqual(readFileSync(robotPack), goodRobot);
  assert.deepEqual(readFileSync(propPack), goodProp);
  assert.deepEqual(readFileSync(stampPath), goodStamp);

  // 6. Invalid schema key fails with RS-IMPORT-GAME-KEY and preserves previous working outputs.
  resetLog();
  await writeNewer(gameFile, JSON.stringify({ ...game, scene: { objekts: [] } }), [stampPath, scenePath]);
  r = build();
  assert.notEqual(r.status, 0, 'invalid game.json key must fail build');
  assert.match(r.stdout + r.stderr, /RS-IMPORT-GAME-KEY/);
  assert.deepEqual(readLog(), []);
  assert.deepEqual(readFileSync(scenePath), goodScene);
  assert.deepEqual(readFileSync(stampPath), goodStamp);

  // 7. Fixing game.json with same player still skips model imports and publishes the new text.
  resetLog();
  game.text[0].words = 'Recovered cleanly';
  await writeNewer(gameFile, JSON.stringify(game, null, 2), [stampPath, scenePath, gameFile]);
  r = build();
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.deepEqual(readLog(), [], 'recovery with unchanged player must still trigger 0 model imports');
  assert.match(readFileSync(scenePath, 'utf8'), /Recovered cleanly/);

  // 8. Editing a model asset still invalidates that model (existing asset invalidation preserved).
  resetLog();
  await writeNewer(join(project, 'models/robot.glb'), 'stub-robot-v2', [stampPath, scenePath, robotPack]);
  r = build();
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.deepEqual(readLog(), ['robot.glb']);

  // 9. In-place tools downgrade in the same build dir triggers automatic CMake reconfigure via CMAKE_CONFIGURE_DEPENDS.
  const ninjaPath = join(buildDir, 'build.ninja');
  assert(readFileSync(ninjaPath, 'utf8').includes('--player-key'), 'active build.ninja must use --player-key before downgrade');
  const downgradedImporterSrc = `
import { appendFileSync, mkdirSync, writeFileSync } from 'node:fs';
import { basename, dirname, resolve } from 'node:path';
import { bindActions, readGame } from ${JSON.stringify(pathToFileURL(realImporter).href)};

const args = process.argv.slice(2);
if (args[0]?.startsWith('--')) {
  console.error('older importer refused flag: ' + args[0]);
  process.exit(99);
}
let project = null;
const pos = [];
for (let i = 0; i < args.length; ++i) {
  if (args[i] === '--project') project = args[++i];
  else if (args[i] === '--textures') ++i;
  else if (args[i].startsWith('--')) continue;
  else pos.push(args[i]);
}
const [input, output] = pos;
const game = readGame(project);
const clips = ['Idle', 'Walk', 'Turn'];
const actions = basename(input) === game.player.model ? bindActions('models/' + basename(input), game.player.actions, clips) : null;
mkdirSync(dirname(resolve(output)), { recursive: true });
writeFileSync(output, 'OLD-PACK:' + basename(input) + ':' + JSON.stringify(actions));
writeFileSync(output + '.json', JSON.stringify({ clips, actions, materials: ['Shell'] }) + '\\n');
appendFileSync(${JSON.stringify(importLog)}, 'old:' + basename(input) + '\\n');
`;
  resetLog();
  await writeNewer(join(fakeEngine, 'examples/starter/import.mjs'), downgradedImporterSrc, [ninjaPath, stampPath, scenePath]);
  // Do not run configure() manually; Ninja must auto-reconfigure and succeed with downgraded tools.
  r = build();
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert(!readFileSync(ninjaPath, 'utf8').includes('--player-key'), 'same build dir must drop --player-key after in-place downgrade');
  assert.deepEqual(readLog(), ['old:prop.glb', 'old:robot.glb']);
  resetLog();
  game.text[0].words = 'After downgrade';
  await writeNewer(gameFile, JSON.stringify(game, null, 2), [ninjaPath, scenePath]);
  r = build();
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.deepEqual(readLog(), ['old:prop.glb', 'old:robot.glb'], 'downgraded fallback must depend directly on game.json');
  assert.match(readFileSync(scenePath, 'utf8'), /After downgrade/);

  // 10. Empty stub importer compatibility (matches starter.test.mjs C-new-1).
  const stubEngine = join(work, 'stub-engine');
  mkdirSync(join(stubEngine, 'examples/starter'), { recursive: true });
  writeFileSync(join(stubEngine, 'examples/starter/import.mjs'), '');
  writeFileSync(join(stubEngine, 'examples/starter/publish.mjs'), '');
  const stubBuild = join(work, 'build-stub');
  r = configure(stubEngine, stubBuild);
  assert.equal(r.status, 0, r.stderr || r.stdout);
  const stubNinja = readFileSync(join(stubBuild, 'build.ninja'), 'utf8');
  assert(!stubNinja.includes('--player-key'), 'stub tools must not generate a --player-key rule');
  assert(stubNinja.includes('game.json'), 'stub tools must fall back to game.json');
});

test('shared-stage refreshModels invalidates player-key stamp so Ninja after offline revert rebuilds instead of publishing stale H2', converter, async (t) => {
  const studio = process.platform === 'win32' ? findVisualStudio(process.env) : null;
  const bundled = studio ? bundledTools(studio) : {};
  const findTool = (name) => which(name, process.env) ?? (bundled[name] && existsSync(bundled[name]) ? bundled[name] : null);
  const cmake = findTool('cmake');
  const ninja = findTool('ninja');
  if (!cmake || !ninja) return t.skip('CMake and Ninja not found on PATH or Visual Studio');

  const templateCmake = readFileSync(join(template, 'CMakeLists.txt'), 'utf8');
  const startMarker = 'if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/game.json")';
  const endMarker = 'add_custom_target(content DEPENDS ${files})';
  const startIdx = templateCmake.indexOf(startMarker);
  const endIdx = templateCmake.indexOf(endMarker);
  assert(startIdx >= 0 && endIdx > startIdx);
  const contentBlock = templateCmake.slice(startIdx, endIdx + endMarker.length);

  const work = temporary(t);
  const fakeEngine = join(work, 'real-wrapper');
  mkdirSync(join(fakeEngine, 'examples/starter'), { recursive: true });
  const importLog = join(work, 'imports.log');
  writeFileSync(
    join(fakeEngine, 'examples/starter/import.mjs'),
    `import { spawnSync } from 'node:child_process';
import { appendFileSync } from 'node:fs';
import { basename } from 'node:path';
const args = process.argv.slice(2);
const r = spawnSync(process.execPath, [${JSON.stringify(realImporter)}, ...args], { stdio: 'inherit' });
if ((r.status ?? 1) === 0 && args[0] !== '--player-key' && args[0] !== '--level') {
  appendFileSync(${JSON.stringify(importLog)}, basename(args[0]) + '\\n');
}
process.exit(r.status ?? 1);
`,
  );
  writeFileSync(
    join(fakeEngine, 'examples/starter/publish.mjs'),
    `import { spawnSync } from 'node:child_process';
const r = spawnSync(process.execPath, [${JSON.stringify(realPublisher)}, ...process.argv.slice(2)], { stdio: 'inherit' });
process.exit(r.status ?? 1);
`,
  );

  const project = join(work, 'game');
  mkdirSync(join(project, 'models'), { recursive: true });
  cpSync(join(template, 'models/robot.glb'), join(project, 'models/robot.glb'));
  const gameH1 = baseGame();
  const gameH2 = { ...baseGame(), player: { ...baseGame().player, actions: { idle: 'Idle', walk: 'Walk', turn: 'Turn' } } };
  const gameFile = join(project, 'game.json');
  writeFileSync(gameFile, JSON.stringify(gameH1, null, 2));
  writeFileSync(
    join(project, 'CMakeLists.txt'),
    [
      'cmake_minimum_required(VERSION 3.28)',
      'project(SharedStageRevert LANGUAGES NONE)',
      'set(engine "${RAYSYNAPSE_ROOT}")',
      'set(content "${CMAKE_BINARY_DIR}/player/content")',
      'set(GAME_TEXTURES "fast")',
      'set(import_options)',
      'set(model_options)',
      contentBlock,
      '',
    ].join('\n'),
  );

  const buildDir = join(work, 'build');
  const stageDir = join(buildDir, 'imports');
  const outputDir = join(buildDir, 'player/content/models');
  const stampPath = join(stageDir, PLAYER_KEY_FILE);
  const sidecarPath = join(stageDir, 'robot.pack.json');
  const stagePackPath = join(stageDir, 'robot.pack');
  const listPath = join(outputDir, 'list.txt');
  const scenePath = join(outputDir, 'scene.txt');

  // 1. Ninja builds H1 actions -> writes H1 stamp + H1 sidecar + H1 list/scene.
  writeFileSync(importLog, '');
  let r = spawnSync(cmake, [
    '-S', project, '-B', buildDir, '-G', 'Ninja',
    `-DCMAKE_MAKE_PROGRAM=${ninja.replaceAll('\\', '/')}`,
    `-DRAYSYNAPSE_ROOT=${fakeEngine.replaceAll('\\', '/')}`,
    `-DNODE_EXECUTABLE=${process.execPath.replaceAll('\\', '/')}`,
  ], { encoding: 'utf8' });
  assert.equal(r.status, 0, r.stderr || r.stdout);
  r = spawnSync(cmake, ['--build', buildDir, '--target', 'content'], { encoding: 'utf8' });
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.equal(readFileSync(stampPath, 'utf8'), playerKey(project) + '\n');
  assert.equal(readFileSync(listPath, 'utf8'), 'robot.pack\tidle=0\twalk=1\n');
  assert.deepEqual(JSON.parse(readFileSync(sidecarPath, 'utf8')).actions, { idle: 0, walk: 1 });

  // 2. Live editor refreshModels updates to H2 in the same stage -> mutates sidecar to H2 and invalidates stamp.
  await writeNewer(gameFile, JSON.stringify(gameH2, null, 2), [stampPath, stagePackPath, scenePath]);
  const liveRes = await refreshModels(project, stageDir, outputDir, 'idle,walk', new Map(), () => {}, new Set(['game.json']));
  assert.equal(liveRes.ok, true, liveRes.output);
  assert.equal(existsSync(stampPath), false, 'refreshModels must invalidate player-key.sha256 before mutating a shared stage');
  assert.deepEqual(JSON.parse(readFileSync(sidecarPath, 'utf8')).actions, { idle: 0, walk: 1, turn: 2 });
  assert.equal(readFileSync(listPath, 'utf8'), 'robot.pack\tidle=0\twalk=1\tturn=2\n');

  // 3. Offline revert back to H1, then Ninja builds -> must re-import robot.glb and publish H1 (never stale H2).
  writeFileSync(importLog, '');
  await writeNewer(gameFile, JSON.stringify(gameH1, null, 2), [stagePackPath, sidecarPath, scenePath]);
  r = spawnSync(cmake, ['--build', buildDir, '--target', 'content'], { encoding: 'utf8' });
  assert.equal(r.status, 0, r.stderr || r.stdout);
  assert.deepEqual(readFileSync(importLog, 'utf8').split(/\r?\n/).filter(Boolean), ['robot.glb']);
  assert.equal(readFileSync(stampPath, 'utf8'), playerKey(project) + '\n');
  assert.deepEqual(JSON.parse(readFileSync(sidecarPath, 'utf8')).actions, { idle: 0, walk: 1 });
  assert.equal(readFileSync(listPath, 'utf8'), 'robot.pack\tidle=0\twalk=1\n');
  assert.doesNotMatch(readFileSync(scenePath, 'utf8'), /turn=/);
});
