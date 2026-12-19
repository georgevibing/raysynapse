// SPDX-License-Identifier: MIT
// Called by the generated project's build after all model imports succeed.
import { copyFileSync, existsSync, lstatSync, mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

function roster(folder) {
  const names = readFileSync(join(folder, 'list.txt'), 'utf8').split(/\r?\n/).filter(Boolean);
  for (const name of names)
    if (!/^[^/\\:\r\n]+\.pack$/u.test(name)) throw Error(`Invalid model name in ${folder}/list.txt: ${name}`);
  return names;
}

export function publishModels(stage, output) {
  const names = roster(stage);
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
    writeFileSync(join(pending, 'list.txt'), readFileSync(join(stage, 'list.txt')));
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

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href)
  publishModels(process.argv[2], process.argv[3]);
