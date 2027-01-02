// SPDX-License-Identifier: MIT
// Import one GLB for a game. The model import itself is the renderer's, shared with the
// viewer. See raysynapse/animation/model.mjs. This file adds the game's own rules.
//   node import.mjs model.glb model.pack [--project folder]    or .gltf .vrm .fbx .obj .stl .ply .usdz .usd
//   node import.mjs --level levels/yard.glb yard.level     a level, see raysynapse/animation/level.mjs
//   node import.mjs --player-key project player-key.sha256  content-stable player/actions stamp
// Detailed models get the clusters of docs/virtual-geometry.md. --virtual-geometry makes them for every
// model and --no-virtual-geometry for none. --stream leaves their detail in a .pages file beside them.
// With --project the game's game.json decides whether this model is the player and which
// clips its actions need. A missing clip stops the import.
import { createHash } from 'node:crypto';
import { mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { ImportError, failure, importModel, report } from '../../raysynapse/animation/model.mjs';
import { importLevel, levelArguments, levelFailure, levelReport } from '../../raysynapse/animation/level.mjs';
import { pagesBeside } from '../../raysynapse/assets/cluster-pack.mjs';
import { coded } from './errors.mjs';
import { GAME_RULES } from './game-schema.mjs';

export * from '../../raysynapse/animation/model.mjs';
export { levelReport } from '../../raysynapse/animation/level.mjs';
export { pagesBeside };

// game.json describes the game without code. Everything but the player is optional.
//   "player"     the model you play and the clip each action plays
//   "level"      a .glb in levels/ with scenery, lights, cameras and where the player starts
//   "scene"      sky colour, sun, and where scenery stands
//   "materials"  values that replace those in a model's file
//   "text"       lines on screen
// A running game started with ./dev takes a change to this file when it is saved.
const number = (x, low = -Infinity, high = Infinity) => typeof x === 'number' && Number.isFinite(x) && x >= low && x <= high;
const numbers = (x, count, low, high) => Array.isArray(x) && x.length === count && x.every((v) => number(v, low, high));
const model = (x) => typeof x === 'string' && new RegExp(GAME_RULES.modelPattern).test(x);
const level = (x) => typeof x === 'string' && new RegExp(GAME_RULES.levelPattern).test(x);

export function readGame(project, rules = GAME_RULES) {
  const example = 'For example { "player": { "model": "robot.glb", "actions": { "idle": "Idle", "walk": "Walk" } } }';
  const gameFile = resolve(project, 'game.json');
  const fail = (code, ...args) => { throw coded(new ImportError(...args), code, { stage: 'import', file: gameFile }); };
  let text;
  try {
    text = readFileSync(gameFile, 'utf8');
  } catch {
    fail('RS-IMPORT-GAME-MISSING', 'game.json is missing. It names the player model and its actions.', example);
  }
  let game;
  try {
    game = JSON.parse(text);
  } catch (error) {
    fail('RS-IMPORT-GAME-JSON', `game.json is not valid JSON. ${error.message}`);
  }
  // Report a misspelt key instead of ignoring it.
  const only = (value, where, keys) => {
    if (typeof value !== 'object' || value === null || Array.isArray(value)) fail('RS-IMPORT-GAME-VALUE', `In game.json ${where} must be a { } group.`);
    const extra = Object.keys(value).find((key) => !keys.includes(key));
    if (extra !== undefined) fail('RS-IMPORT-GAME-KEY', `In game.json ${where} has no setting named "${extra}".`, `It can hold ${keys.map((key) => `"${key}"`).join(', ')}.`);
    return value;
  };
  const need = (ok, where, what) => {
    if (!ok) fail('RS-IMPORT-GAME-VALUE', `In game.json ${where} must be ${what}.`);
  };
  const R = rules;
  only(game, 'the file', R.topKeys);
  need(game.$schema === undefined || typeof game.$schema === 'string', '"$schema"', 'a schema path or URL');
  const player = game.player, actions = player?.actions === undefined ? {} : player.actions;
  if (!model(player?.model)) fail('RS-IMPORT-GAME-VALUE', 'game.json needs "player.model", the file name of a model in models/.', example);
  only(player, '"player"', R.playerKeys);
  if (typeof actions !== 'object' || actions === null || Array.isArray(actions) || Object.entries(actions).some(([action, clip]) => !/^[\w-]{1,32}$/.test(action) || typeof clip !== 'string' || !clip))
    fail('RS-IMPORT-GAME-VALUE', 'In game.json "player.actions" pairs an action with a clip name. Actions use letters, digits, - and _.', example);
  need(game.level === undefined || level(game.level), '"level"', 'the file name of a .glb level in levels/, for example "yard.glb"');
  const size = (value, where) => {
    need(value === undefined || number(value, R.size.min, R.size.max), where, `a length in metres from ${R.size.min} to ${R.size.max}`);
    return value ?? R.size.default;
  };
  const scene = only(game.scene === undefined ? {} : game.scene, '"scene"', R.sceneKeys);
  const sun = only(scene.sun === undefined ? {} : scene.sun, '"scene.sun"', R.sunKeys);
  need(scene.sky === undefined || numbers(scene.sky, 3, R.sky.min, R.sky.max), '"scene.sky"', 'three numbers from 0 to 1, red, green and blue');
  need(sun.toward === undefined || (numbers(sun.toward, 3) && Math.hypot(...sun.toward) > 1e-3 && sun.toward[1] > 0), '"scene.sun.toward"',
    'three numbers that point from the ground up to the sun, for example [0.5, 1, 0.45]');
  need(sun.light === undefined || numbers(sun.light, 3, R.sunLight.min, R.sunLight.max), '"scene.sun.light"', 'three numbers from 0 to 1000, red, green and blue');
  need(scene.objects === undefined || Array.isArray(scene.objects), '"scene.objects"', 'a [ ] list');
  const objects = (scene.objects ?? []).map((entry, i) => {
    const where = `"scene.objects" entry ${i + 1}`;
    only(entry, where, R.objectKeys);
    need(model(entry.model), where + ' "model"', 'the file name of a model in models/');
    need(entry.at === undefined || numbers(entry.at, 3, R.at.min, R.at.max), where + ' "at"', 'three numbers in metres, right, up and toward the camera');
    need(entry.turn === undefined || number(entry.turn, R.turn.min, R.turn.max), where + ' "turn"', 'an angle in degrees');
    return { model: entry.model, at: entry.at ?? [...R.at.default], turn: entry.turn ?? R.turn.default, size: size(entry.size, where + ' "size"') };
  });
  const materials = [];
  const rawMaterials = game.materials === undefined ? {} : game.materials;
  for (const [file, group] of Object.entries(only(rawMaterials, '"materials"', Object.keys(rawMaterials && typeof rawMaterials === 'object' ? rawMaterials : {})))) {
    need(model(file), `"materials" key "${file}"`, 'the file name of a model in models/');
    for (const [name, values] of Object.entries(only(group, `"materials" for ${file}`, Object.keys(group && typeof group === 'object' ? group : {})))) {
      const where = `the material "${name}" of ${file}`;
      only(values, where, R.materialKeys);
      need(!/[\t\r\n]/.test(name) && name, where, 'named as in the model');
      need(values.colour === undefined || numbers(values.colour, 3, R.colour.min, R.colour.max) || numbers(values.colour, 4, R.colour.min, R.colour.max), where + ' "colour"', 'three or four numbers from 0 to 1');
      need(values.roughness === undefined || number(values.roughness, R.roughness.min, R.roughness.max), where + ' "roughness"', 'a number from 0 to 1');
      need(values.metallic === undefined || number(values.metallic, R.metallic.min, R.metallic.max), where + ' "metallic"', 'a number from 0 to 1');
      need(values.glow === undefined || numbers(values.glow, 3, R.glow.min, R.glow.max), where + ' "glow"', 'three numbers from 0 to 65504');
      need(values.wetting === undefined || R.wetting.includes(values.wetting), where + ' "wetting"', '"automatic", "sealed", "porous" or "foliage"');
      materials.push({ model: file, name, ...values });
    }
  }
  need(game.text === undefined || Array.isArray(game.text), '"text"', 'a [ ] list');
  const lines = (game.text ?? []).map((entry, i) => {
    const where = `"text" entry ${i + 1}`;
    only(entry, where, R.textKeys);
    need(typeof entry.words === 'string' && entry.words && !/[\t\r\n]/.test(entry.words), where + ' "words"', 'one line of text');
    need(numbers(entry.at, 2, R.textAt.min, R.textAt.max), where + ' "at"', 'two numbers, right and down from the top left corner of a window 720 units tall');
    need(entry.size === undefined || number(entry.size, R.textSize.min, R.textSize.max), where + ' "size"', 'a number from 4 to 400');
    need(entry.when === undefined || R.textWhen.includes(entry.when), where + ' "when"', '"always", "wide" or "narrow"');
    return { words: entry.words, at: entry.at, size: entry.size ?? R.textSize.default, when: entry.when ?? R.textWhenDefault };
  });
  return { player: { model: player.model, actions, size: size(player.size, '"player.size"') }, ...(game.level ? { level: game.level } : {}),
    scene: { sky: scene.sky ?? [...R.sky.default], sun: { toward: sun.toward ?? [...R.sunToward.default], light: sun.light ?? [...R.sunLight.default] }, objects },
    materials, text: lines };
}

export const PLAYER_KEY_FILE = 'player-key.sha256';

// Content-stable SHA-256 of the fields in game.json that affect model sidecars
// (player.model and ordered player.actions). Always validates the whole game.json.
export function playerKey(project, rules = GAME_RULES) {
  const { player } = readGame(project, rules);
  const payload = JSON.stringify({ model: player.model, actions: Object.entries(player.actions) });
  return createHash('sha256').update(payload).digest('hex');
}

// Write the player-key stamp only when its bytes change so Ninja restat skips model re-imports
// on non-player game.json edits. Never touches output when game.json is invalid.
export function writePlayerKey(project, output, rules = GAME_RULES) {
  const key = playerKey(project, rules);
  const next = Buffer.from(key + '\n', 'utf8');
  let existing = null;
  try {
    existing = readFileSync(output);
  } catch (error) {
    if (error?.code !== 'ENOENT') throw error;
  }
  if (existing && existing.equals(next)) return { key, changed: false };
  mkdirSync(dirname(resolve(output)), { recursive: true });
  writeFileSync(output, next);
  return { key, changed: true };
}

// The clip number of each action, or an ImportError that names what is missing and what the file offers.
export function bindActions(name, actions, clips, frozen) {
  const wanted = Object.entries(actions);
  if (!wanted.length) return {};
  const fix = 'Fix the action name in Blender and export again, or change "player.actions" in game.json.';
  if (!clips.length)
    throw coded(new ImportError(`${name} has no animation the game can play, but game.json asks for ${wanted.map(([, clip]) => `"${clip}"`).join(' and ')}.`,
      frozen ? `Its animation was rejected. ${frozen}` : 'Export it with its actions. In Blender tick Animation in the glTF export.',
      'Or set "actions": {} in game.json to let it stand still.'), 'RS-IMPORT-CLIP-MISSING', { stage: 'import', file: name });
  const missing = wanted.filter(([, clip]) => !clips.includes(clip));
  if (missing.length) {
    const near = (clip) => clips.find((have) => have.toLowerCase() === clip.toLowerCase());
    throw coded(new ImportError(
      missing.map(([action, clip]) => `${name} has no clip named "${clip}" for the action "${action}".${near(clip) ? ` Names are case sensitive. It has "${near(clip)}".` : ''}`).join('\n'),
      `Its clips are ${clips.map((clip) => `"${clip}"`).join(', ')}.`, fix), 'RS-IMPORT-CLIP-MISSING', { stage: 'import', file: name });
  }
  return Object.fromEntries(wanted.map(([action, clip]) => [action, clips.indexOf(clip)]));
}

// Import for a game. Checks the player's actions and writes model.pack.json beside the pack
// for the step that installs the complete set.
export async function importForGame(input, output, project, options = {}) {
  const game = readGame(project), player = basename(input) === game.player.model;
  const name = 'models/' + basename(input);
  rmSync(output + '.json', { force: true });
  rmSync(pagesBeside(output), { force: true });
  const result = await importModel(input, output, options);
  try {
    const actions = player ? bindActions(name, game.player.actions, result.clips, result.frozen) : undefined;
    writeFileSync(output + '.json', JSON.stringify({ clips: result.clips, actions: actions ?? null, materials: result.materials }) + '\n');
    return { ...result, actions };
  } catch (error) {
    rmSync(output, { force: true }); // The build must not install a model the game cannot drive.
    rmSync(pagesBeside(output), { force: true });
    throw error;
  }
}

// Import a level for a game. The level import is the renderer's. A refusal names the file
// under levels/ and carries RS-LEVEL-INVALID. Writes nothing unless the whole level imports.
export async function importLevelForGame(input, output, options = {}) {
  const name = 'levels/' + basename(input);
  rmSync(pagesBeside(output), { force: true });
  try {
    return await importLevel(input, output, { ...options, name });
  } catch (error) {
    if (error.code === 'ENOENT') throw error;
    const [message, ...steps] = levelFailure(name, error);
    throw coded(new ImportError(message.replace(/^\S+ (?:was not|could not be) imported\. /, ''), ...steps), 'RS-LEVEL-INVALID', { stage: 'import', file: name });
  }
}

async function levelMain(args) {
  const { files: [input, output, ...extra], ...settings } = levelArguments(args);
  const name = 'levels/' + basename(input ?? '');
  if (!input || !output || extra.length) {
    console.error('Usage: node import.mjs --level levels/yard.glb yard.level [--textures fast|compressed] [--virtual-geometry|--no-virtual-geometry] [--stream]');
    process.exit(2);
  }
  try {
    for (const line of levelReport(name, await importLevelForGame(input, output, settings))) console.log(line);
  } catch (error) {
    console.error('\n' + [`${name} was not imported. ${error.message}`, ...(error.steps ?? [])].join('\n') + '\n');
    console.error('RS_PROBLEM ' + JSON.stringify({ code: error.code ?? 'RS-LEVEL-INVALID', stage: 'import', file: resolve(input), message: error.message,
      ...(error.steps?.length ? { fix: error.steps.join(' ') } : {}) }));
    process.exitCode = 1;
  }
}

function reportGameError(error, project) {
  console.error('\n' + [`game.json cannot be used. ${error.message}`, ...(error.steps ?? [])].join('\n') + '\n');
  console.error('RS_PROBLEM ' + JSON.stringify({
    code: error.code ?? 'RS-IMPORT-GAME-VALUE',
    stage: 'import',
    file: error.file ?? resolve(project, 'game.json'),
    message: error.message,
    ...(error.steps?.length ? { fix: error.steps.join(' ') } : {}),
  }));
}

function playerKeyMain(args) {
  const [project, output, ...extra] = args;
  if (!project || !output || extra.length || project.startsWith('--') || output.startsWith('--')) {
    console.error('Usage: node import.mjs --player-key <project> <output>');
    process.exit(2);
  }
  try {
    writePlayerKey(project, output);
  } catch (error) {
    if (!(error instanceof ImportError)) throw error;
    reportGameError(error, project);
    process.exitCode = 1;
  }
}

const isMain = Boolean(process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href);

if (isMain && process.argv[2] === '--level') {
  await levelMain(process.argv.slice(3));
} else if (isMain && process.argv[2] === '--player-key') {
  playerKeyMain(process.argv.slice(3));
} else if (isMain) {
  const args = process.argv.slice(2);
  let project = null, textures = 'fast', virtualGeometry = 'auto', stream = false, animated = false;
  const positional = [];
  for (let i = 0; i < args.length; ++i) {
    if (args[i] === '--project') project = args[++i] ?? null;
    else if (args[i] === '--textures') textures = args[++i];
    else if (args[i].startsWith('--textures=')) textures = args[i].slice('--textures='.length);
    else if (args[i] === '--virtual-geometry') virtualGeometry = true;
    else if (args[i] === '--no-virtual-geometry') virtualGeometry = false;
    else if (args[i] === '--stream') stream = true;
    else if (args[i] === '--animated') animated = true;
    else positional.push(args[i]);
  }
  const [input, output] = positional;
  const name = 'models/' + basename(input ?? '');
  try {
    // A mistake in game.json is not the model's fault. Say so before any import starts.
    if (project) readGame(project);
  } catch (error) {
    reportGameError(error, project);
    process.exit(1);
  }
  try {
    const settings = { textures, virtualGeometry, stream, animated };
    const result = project ? await importForGame(input, output, project, settings) : await importModel(input, output, settings);
    for (const line of report(name, result)) console.log(line);
  } catch (error) {
    const lines = failure(name, error);
    if (!(error instanceof ImportError)) lines.push('Or move the file out of models/ to build without it.');
    console.error('\n' + lines.join('\n') + '\n');
    const isNotGlb = !(error instanceof ImportError) && /damaged or is not a GLB/i.test(lines[1] ?? '');
    const message = error instanceof ImportError
      ? error.message
      : isNotGlb
        ? `${name} is damaged or is not a valid glTF Binary (.glb) file.`
        : lines[0];
    const fix = error instanceof ImportError
      ? (error.steps ?? []).join(' ')
      : lines.slice(1).join(' ');
    console.error('RS_PROBLEM ' + JSON.stringify({
      code: error.code ?? 'RS-IMPORT-MODEL-INVALID',
      stage: 'import',
      file: error.file ?? (input ? resolve(input) : name),
      message,
      ...(fix ? { fix } : {}),
    }));
    process.exitCode = 1;
  }
}
