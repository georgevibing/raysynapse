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

// With game.json the player comes first and carries the clip number of each action,
// for example "robot.pack<tab>idle=0<tab>walk=1". The game reads this list.
export function gameList(names, stage, game) {
  const wanted = game.player.model.replace(/\.glb$/i, '.pack');
  if (!names.includes(wanted)) {
    const have = names.map((name) => name.replace(/\.pack$/, '.glb'));
    const near = have.find((name) => name.toLowerCase() === game.player.model.toLowerCase());
    throw new ImportError(`game.json names ${game.player.model} as the player, but models/ ${have.length ? `holds ${have.join(', ')}` : 'is empty'}.`,
      near ? `File names are case sensitive. Use "${near}".` : 'Set "player.model" in game.json to one of them, or add the file.');
  }
  const { actions } = JSON.parse(readFileSync(join(stage, wanted + '.json'), 'utf8'));
  const first = [wanted, ...Object.entries(actions ?? {}).map(([action, clip]) => `${action}=${clip}`)].join('\t');
  return [first, ...names.filter((name) => name !== wanted)].join('\n') + '\n';
}

// project is the game folder. Projects made before game.json pass none and keep name order.
export function publishModels(stage, output, project) {
  const names = roster(stage);
  const list = project ? gameList(names, stage, readGame(project)) : readFileSync(join(stage, 'list.txt'));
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
    mkdirSync(backup);
    // Keep the last working files until the list is installed. Ignore files
    // outside the old and new sets, including any user-created directories.
    for (const name of new Set([...old, ...names, 'list.txt'])) {
      const file = join(output, name);
      const info = lstatSync(file, { throwIfNoEntry: false });
      if (!info) continue;
      if (!info.isFile()) throw Error(`Cannot replace ${file}. Move it outside the model folder.`);
      renameSync(file, join(backup, name));
      moved.push(name);
    }
    for (const name of [...names, 'list.txt']) {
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
    console.error('\n' + [`The models were not installed. ${error.message}`, ...error.steps].join('\n') + '\nThe last working player was kept.\n');
    process.exitCode = 1;
  }
}
