// SPDX-License-Identifier: MIT
// Import one GLB for a game. The model import itself is the renderer's, shared with the
// viewer. See engine/animation/model.mjs. This file adds the game's own rules.
//   node import.mjs model.glb model.pack [--project folder]
// With --project the game's game.json decides whether this model is the player and which
// clips its actions need. A missing clip stops the import.
import { readFileSync, rmSync, writeFileSync } from 'node:fs';
import { basename, join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { ImportError, failure, importModel, report } from '../../engine/animation/model.mjs';

export * from '../../engine/animation/model.mjs';

// game.json describes the game without code. Everything but the player is optional.
//   "player"     the model you play and the clip each action plays
//   "scene"      sky colour, sun, and where scenery stands
//   "materials"  values that replace those in a model's file
//   "text"       lines on screen
// A running game started with ./dev takes a change to this file when it is saved.
const number = (x, low = -Infinity, high = Infinity) => typeof x === 'number' && Number.isFinite(x) && x >= low && x <= high;
const numbers = (x, count, low, high) => Array.isArray(x) && x.length === count && x.every((v) => number(v, low, high));
const model = (x) => typeof x === 'string' && /^[^/\\:\t\r\n]+\.glb$/i.test(x);

export function readGame(project) {
  const example = 'For example { "player": { "model": "robot.glb", "actions": { "idle": "Idle", "walk": "Walk" } } }';
  let text;
  try {
    text = readFileSync(join(project, 'game.json'), 'utf8');
  } catch {
    throw new ImportError('game.json is missing. It names the player model and its actions.', example);
  }
  let game;
  try {
    game = JSON.parse(text);
  } catch (error) {
    throw new ImportError(`game.json is not valid JSON. ${error.message}`);
  }
  // A misspelt key would otherwise be ignored without a word.
  const only = (value, where, keys) => {
    if (typeof value !== 'object' || value === null || Array.isArray(value)) throw new ImportError(`In game.json ${where} must be a { } group.`);
    const extra = Object.keys(value).find((key) => !keys.includes(key));
    if (extra !== undefined) throw new ImportError(`In game.json ${where} has no setting named "${extra}".`, `It can hold ${keys.map((key) => `"${key}"`).join(', ')}.`);
    return value;
  };
  const need = (ok, where, what) => {
    if (!ok) throw new ImportError(`In game.json ${where} must be ${what}.`);
  };
  only(game, 'the file', ['player', 'scene', 'materials', 'text']);
  const player = game.player, actions = player?.actions ?? {};
  if (!model(player?.model)) throw new ImportError('game.json needs "player.model", the file name of a model in models/.', example);
  only(player, '"player"', ['model', 'actions', 'size']);
  if (typeof actions !== 'object' || Array.isArray(actions) || Object.entries(actions).some(([action, clip]) => !/^[\w-]{1,32}$/.test(action) || typeof clip !== 'string' || !clip))
    throw new ImportError('In game.json "player.actions" pairs an action with a clip name. Actions use letters, digits, - and _.', example);
  const size = (value, where) => {
    need(value === undefined || number(value, 0.01, 1000), where, 'a length in metres from 0.01 to 1000');
    return value ?? 1.6;
  };
  const scene = only(game.scene ?? {}, '"scene"', ['sky', 'sun', 'objects']);
  const sun = only(scene.sun ?? {}, '"scene.sun"', ['toward', 'light']);
  need(scene.sky === undefined || numbers(scene.sky, 3, 0, 1), '"scene.sky"', 'three numbers from 0 to 1, red, green and blue');
  need(sun.toward === undefined || (numbers(sun.toward, 3) && Math.hypot(...sun.toward) > 1e-3 && sun.toward[1] > 0), '"scene.sun.toward"',
    'three numbers that point from the ground up to the sun, for example [0.5, 1, 0.45]');
  need(sun.light === undefined || numbers(sun.light, 3, 0, 1000), '"scene.sun.light"', 'three numbers from 0 to 1000, red, green and blue');
  need(scene.objects === undefined || Array.isArray(scene.objects), '"scene.objects"', 'a [ ] list');
  const objects = (scene.objects ?? []).map((entry, i) => {
    const where = `"scene.objects" entry ${i + 1}`;
    only(entry, where, ['model', 'at', 'turn', 'size']);
    need(model(entry.model), where + ' "model"', 'the file name of a model in models/');
    need(entry.at === undefined || numbers(entry.at, 3, -10000, 10000), where + ' "at"', 'three numbers in metres, right, up and toward the camera');
    need(entry.turn === undefined || number(entry.turn, -36000, 36000), where + ' "turn"', 'an angle in degrees');
    return { model: entry.model, at: entry.at ?? [0, 0, 0], turn: entry.turn ?? 0, size: size(entry.size, where + ' "size"') };
  });
  const materials = [];
  for (const [file, group] of Object.entries(only(game.materials ?? {}, '"materials"', Object.keys(game.materials ?? {})))) {
    need(model(file), `"materials" key "${file}"`, 'the file name of a model in models/');
    for (const [name, values] of Object.entries(only(group, `"materials" for ${file}`, Object.keys(group ?? {})))) {
      const where = `the material "${name}" of ${file}`;
      only(values, where, ['colour', 'roughness', 'metallic', 'glow']);
      need(!/[\t\r\n]/.test(name) && name, where, 'named as in the model');
      need(values.colour === undefined || numbers(values.colour, 3, 0, 1) || numbers(values.colour, 4, 0, 1), where + ' "colour"', 'three or four numbers from 0 to 1');
      need(values.roughness === undefined || number(values.roughness, 0, 1), where + ' "roughness"', 'a number from 0 to 1');
      need(values.metallic === undefined || number(values.metallic, 0, 1), where + ' "metallic"', 'a number from 0 to 1');
      need(values.glow === undefined || numbers(values.glow, 3, 0, 65504), where + ' "glow"', 'three numbers from 0 to 65504');
      materials.push({ model: file, name, ...values });
    }
  }
  need(game.text === undefined || Array.isArray(game.text), '"text"', 'a [ ] list');
  const lines = (game.text ?? []).map((entry, i) => {
    const where = `"text" entry ${i + 1}`;
    only(entry, where, ['words', 'at', 'size', 'when']);
    need(typeof entry.words === 'string' && entry.words && !/[\t\r\n]/.test(entry.words), where + ' "words"', 'one line of text');
    need(numbers(entry.at, 2, 0, 10000), where + ' "at"', 'two numbers, right and down from the top left corner of a window 720 units tall');
    need(entry.size === undefined || number(entry.size, 4, 400), where + ' "size"', 'a number from 4 to 400');
    need(entry.when === undefined || ['always', 'wide', 'narrow'].includes(entry.when), where + ' "when"', '"always", "wide" or "narrow"');
    return { words: entry.words, at: entry.at, size: entry.size ?? 20, when: entry.when ?? 'always' };
  });
  return { player: { model: player.model, actions, size: size(player.size, '"player.size"') },
    scene: { sky: scene.sky ?? [0.3, 0.45, 0.7], sun: { toward: sun.toward ?? [0.5, 1, 0.45], light: sun.light ?? [3.4, 3.1, 2.7] }, objects },
    materials, text: lines };
}

// The clip number of each action, or an ImportError that names what is missing and what the file offers.
export function bindActions(name, actions, clips, frozen) {
  const wanted = Object.entries(actions);
  if (!wanted.length) return {};
  const fix = 'Fix the action name in Blender and export again, or change "player.actions" in game.json.';
  if (!clips.length)
    throw new ImportError(`${name} has no animation the game can play, but game.json asks for ${wanted.map(([, clip]) => `"${clip}"`).join(' and ')}.`,
      frozen ? `Its animation was rejected. ${frozen}` : 'Export it with its actions. In Blender tick Animation in the glTF export.',
      'Or set "actions": {} in game.json to let it stand still.');
  const missing = wanted.filter(([, clip]) => !clips.includes(clip));
  if (missing.length) {
    const near = (clip) => clips.find((have) => have.toLowerCase() === clip.toLowerCase());
    throw new ImportError(
      missing.map(([action, clip]) => `${name} has no clip named "${clip}" for the action "${action}".${near(clip) ? ` Names are case sensitive. It has "${near(clip)}".` : ''}`).join('\n'),
      `Its clips are ${clips.map((clip) => `"${clip}"`).join(', ')}.`, fix);
  }
  return Object.fromEntries(wanted.map(([action, clip]) => [action, clips.indexOf(clip)]));
}

// Import for a game. Checks the player's actions and writes model.pack.json beside the pack
// for the step that installs the complete set.
export async function importForGame(input, output, project, options = {}) {
  const game = readGame(project), player = basename(input) === game.player.model;
  const name = 'models/' + basename(input);
  rmSync(output + '.json', { force: true });
  const result = await importModel(input, output, options);
  try {
    const actions = player ? bindActions(name, game.player.actions, result.clips, result.frozen) : undefined;
    writeFileSync(output + '.json', JSON.stringify({ clips: result.clips, actions: actions ?? null, materials: result.materials }) + '\n');
    return { ...result, actions };
  } catch (error) {
    rmSync(output, { force: true }); // The build must not install a model the game cannot drive.
    throw error;
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const args = process.argv.slice(2);
  let project = null, textures = 'fast';
  const positional = [];
  for (let i = 0; i < args.length; ++i) {
    if (args[i] === '--project') project = args[++i] ?? null;
    else if (args[i] === '--textures') textures = args[++i];
    else if (args[i].startsWith('--textures=')) textures = args[i].slice('--textures='.length);
    else positional.push(args[i]);
  }
  const [input, output] = positional;
  const name = 'models/' + basename(input ?? '');
  try {
    // A mistake in game.json is not the model's fault. Say so before any import starts.
    if (project) readGame(project);
  } catch (error) {
    console.error('\n' + [`game.json cannot be used. ${error.message}`, ...(error.steps ?? [])].join('\n') + '\n');
    process.exit(1);
  }
  try {
    const result = project ? await importForGame(input, output, project, { textures }) : await importModel(input, output, { textures });
    for (const line of report(name, result)) console.log(line);
  } catch (error) {
    const lines = failure(name, error);
    if (!(error instanceof ImportError)) lines.push('Or move the file out of models/ to build without it.');
    console.error('\n' + lines.join('\n') + '\n');
    process.exitCode = 1;
  }
}
