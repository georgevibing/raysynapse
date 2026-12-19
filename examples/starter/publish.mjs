// SPDX-License-Identifier: MIT
// Called by the generated project's build after all model imports succeed.
import { copyFileSync, existsSync, lstatSync, mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { ImportError, readGame } from './import.mjs';

// Each line names a pack. The installed list can add the player's actions after tabs.
function roster(folder) {
  const names = readFileSync(join(folder, 'list.txt'), 'utf8').split(/\r?\n/).filter(Boolean).map((line) => line.split('\t')[0]);
  for (const name of names)
    if (!/^[^/\\:\r\n\t]+\.pack$/u.test(name)) throw Error(`Invalid model name in ${folder}/list.txt: ${name}`);
  return names;
}

const packOf = (file) => file.replace(/\.glb$/i, '.pack');

// What the game reads at start and again when ./dev sends a change. One line each, with tabs
// between the numbers and the names. The player is the first model.
//   scene 1
//   sky     r g b
//   sun     x y z r g b                      toward the sun, then its light
//   model   size x y z turn | pack | action=clip ...
//   material mask r g b a roughness metallic r g b | pack | name      mask 1 colour, 2 roughness, 4 metallic, 8 glow
//   text    when x y size | words            when 0 always, 1 wide, 2 narrow
export function describeScene(names, stage, game) {
  const have = names.map((name) => name.replace(/\.pack$/, '.glb'));
  const missing = (file, where) => {
    const near = have.find((name) => name.toLowerCase() === file.toLowerCase());
    return new ImportError(`game.json names ${file} ${where}, but models/ ${have.length ? `holds ${have.join(', ')}` : 'is empty'}.`,
      near ? `File names are case sensitive. Use "${near}".` : 'Use one of them, or add the file.');
  };
  const { player, scene, materials, text } = game;
  if (!have.includes(player.model)) throw missing(player.model, 'as the player');
  const sidecar = (file) => JSON.parse(readFileSync(join(stage, packOf(file) + '.json'), 'utf8'));
  const row = (kind, values, ...words) => [kind, values.map((x) => +x.toFixed(6)).join(' '), ...words].join('\t');
  const lines = ['scene 1', row('sky', scene.sky), row('sun', [...scene.sun.toward, ...scene.sun.light]),
    row('model', [player.size, 0, 0, 0, 0], packOf(player.model), ...Object.entries(sidecar(player.model).actions ?? {}).map(([action, clip]) => `${action}=${clip}`))];
  for (const object of scene.objects) {
    if (!have.includes(object.model)) throw missing(object.model, 'in "scene.objects"');
    lines.push(row('model', [object.size, ...object.at, object.turn * Math.PI / 180], packOf(object.model)));
  }
  // A model nobody placed stands behind the player, left and right in turn.
  const placed = new Set([player.model, ...scene.objects.map((object) => object.model)]);
  have.filter((file) => !placed.has(file)).forEach((file, i) =>
    lines.push(row('model', [1.6, Math.ceil((i + 1) / 2) * (i % 2 ? -2.4 : 2.4), 0, -2, 0], packOf(file))));
  for (const material of materials) {
    if (!have.includes(material.model)) throw missing(material.model, 'under "materials"');
    const known = sidecar(material.model).materials ?? [];
    if (!known.includes(material.name)) {
      const near = known.find((name) => name.toLowerCase() === material.name.toLowerCase());
      throw new ImportError(`${material.model} has no material named "${material.name}", which game.json changes.`,
        known.length ? `Its materials are ${known.map((name) => `"${name}"`).join(', ')}.` : 'It has no materials.',
        near ? `Names are case sensitive. Use "${near}".` : 'Use the material name from Blender.');
    }
    const { colour = [1, 1, 1, 1], roughness = 0, metallic = 0, glow = [0, 0, 0] } = material;
    const mask = (material.colour ? 1 : 0) | (material.roughness !== undefined ? 2 : 0) | (material.metallic !== undefined ? 4 : 0) | (material.glow ? 8 : 0);
    lines.push(row('material', [mask, ...colour, ...(colour.length === 3 ? [1] : []), roughness, metallic, ...glow], packOf(material.model), material.name));
  }
  for (const line of text) lines.push(row('text', [['always', 'wide', 'narrow'].indexOf(line.when), ...line.at, line.size], line.words));
  return lines.join('\n') + '\n';
}

// The installed list names every pack, the player first with the clip number of each action,
// for example "robot.pack<tab>idle=0<tab>walk=1".
export function gameList(names, stage, game) {
  const wanted = packOf(game.player.model);
  if (!names.includes(wanted)) describeScene(names, stage, game); // Throws with the files that exist.
  const { actions } = JSON.parse(readFileSync(join(stage, wanted + '.json'), 'utf8'));
  const first = [wanted, ...Object.entries(actions ?? {}).map(([action, clip]) => `${action}=${clip}`)].join('\t');
  return [first, ...names.filter((name) => name !== wanted)].join('\n') + '\n';
}

// project is the game folder. Projects made before game.json pass none and keep name order.
export function publishModels(stage, output, project) {
  const names = roster(stage);
  const game = project && readGame(project);
  const list = game ? gameList(names, stage, game) : readFileSync(join(stage, 'list.txt'));
  const extra = game ? { 'scene.txt': describeScene(names, stage, game) } : {};
  const old = existsSync(join(output, 'list.txt')) ? roster(output) : [];
  mkdirSync(output, { recursive: true });
  const pending = mkdtempSync(join(output, '.pending-'));
  const backup = join(pending, 'previous');
  const moved = [], installed = [];
  let keepBackup = false;
  try {
    // Finish copying before touching the player. A missing pack or a full disk
    // must not install a mix of old and new models. Refresh the link dependency
    // even if only the contents of a model changed.
    for (const name of names) copyFileSync(join(stage, name), join(pending, name));
    writeFileSync(join(pending, 'list.txt'), list);
    for (const [name, text] of Object.entries(extra)) writeFileSync(join(pending, name), text);
    mkdirSync(backup);
    // Keep the last working files until the list is installed. Ignore files
    // outside the old and new sets, including any user-created directories.
    for (const name of new Set([...old, ...names, 'list.txt', 'scene.txt'])) {
      const file = join(output, name);
      const info = lstatSync(file, { throwIfNoEntry: false });
      if (!info) continue;
      if (!info.isFile()) throw Error(`Cannot replace ${file}. Move it outside the model folder.`);
      renameSync(file, join(backup, name));
      moved.push(name);
    }
    for (const name of [...names, ...Object.keys(extra), 'list.txt']) {
      renameSync(join(pending, name), join(output, name));
      installed.push(name);
    }
  } catch (error) {
    try {
      for (const name of installed) renameSync(join(output, name), join(pending, name));
      for (const name of moved) renameSync(join(backup, name), join(output, name));
    } catch (rollback) {
      keepBackup = true;
      throw new AggregateError([error, rollback], `Could not restore every model. Recover remaining files from ${backup}.`);
    }
    throw error;
  } finally {
    if (!keepBackup) rmSync(pending, { recursive: true, force: true });
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  try {
    publishModels(process.argv[2], process.argv[3], process.argv[4]);
  } catch (error) {
    if (!(error instanceof ImportError)) throw error;
    console.error('\n' + [`game.json cannot be used. ${error.message}`, ...error.steps].join('\n') + '\nThe last working player was kept.\n');
    process.exitCode = 1;
  }
}
