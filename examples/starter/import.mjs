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

// game.json names the player model and the clip each action plays.
//   { "player": { "model": "robot.glb", "actions": { "idle": "Idle", "walk": "Walk" } } }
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
  const player = game?.player, actions = player?.actions ?? {};
  if (typeof player?.model !== 'string' || !/^[^/\\:]+\.glb$/i.test(player.model))
    throw new ImportError('game.json needs "player.model", the file name of a model in models/.', example);
  if (typeof actions !== 'object' || Array.isArray(actions) || Object.entries(actions).some(([action, clip]) => !/^[\w-]{1,32}$/.test(action) || typeof clip !== 'string' || !clip))
    throw new ImportError('In game.json "player.actions" pairs an action with a clip name. Actions use letters, digits, - and _.', example);
  return { player: { model: player.model, actions } };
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
export async function importForGame(input, output, project) {
  const game = readGame(project), player = basename(input) === game.player.model;
  const name = 'models/' + basename(input);
  rmSync(output + '.json', { force: true });
  const result = await importModel(input, output);
  try {
    const actions = player ? bindActions(name, game.player.actions, result.clips, result.frozen) : undefined;
    writeFileSync(output + '.json', JSON.stringify({ clips: result.clips, actions: actions ?? null }) + '\n');
    return { ...result, actions };
  } catch (error) {
    rmSync(output, { force: true }); // The build must not install a model the game cannot drive.
    throw error;
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const args = process.argv.slice(2), at = args.indexOf('--project');
  const project = at < 0 ? null : args.splice(at, 2)[1];
  const [input, output] = args;
  const name = 'models/' + basename(input ?? '');
  try {
    const result = project ? await importForGame(input, output, project) : await importModel(input, output);
    for (const line of report(name, result)) console.log(line);
  } catch (error) {
    const lines = failure(name, error);
    if (!(error instanceof ImportError)) lines.push('Or move the file out of models/ to build without it.');
    console.error('\n' + lines.join('\n') + '\n');
    process.exitCode = 1;
  }
}
