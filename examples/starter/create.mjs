// SPDX-License-Identifier: MIT
// Create a game project from the template. ./dev new calls this.
import { cpSync, existsSync, mkdirSync, readdirSync, realpathSync, renameSync, writeFileSync } from 'node:fs';
import { basename, dirname, isAbsolute, join, relative, resolve, sep } from 'node:path';

const template = join(import.meta.dirname, 'template');
const root = resolve(import.meta.dirname, '../..');

// Letters, digits, spaces and common marks. The title reaches C++, CMake, HTML and JSON.
const safeTitle = (name) =>
  name.normalize('NFC').replace(/[-_]+/g, ' ').replace(/[^\p{L}\p{N} .!]/gu, '').replace(/\s+/g, ' ').trim().slice(0, 60) || 'My game';

// Follow links in the part of the path that exists.
const real = (path) => (existsSync(path) ? realpathSync.native(path) : join(real(dirname(path)), basename(path)));

export function createProject(target) {
  const folder = resolve(target);
  const fail = (message) => { throw Object.assign(new Error(message), { user: true }); };
  const inside = relative(real(root), real(folder));
  if (!isAbsolute(inside) && inside.split(sep)[0] !== '..')
    fail(`Choose a folder outside the RaySynapse checkout, for example ${join('..', basename(folder) || 'my-game')}`);
  if (/["$;%\r\n]/.test(folder)) fail('Choose a path without quotes, dollar signs, semicolons or percent signs.');
  if (existsSync(folder) && readdirSync(folder).length) fail(`${folder} is not empty. Choose a new folder.`);
  mkdirSync(folder, { recursive: true });
  cpSync(template, folder, { recursive: true });
  // Stored without the dot, so it does not affect this repository.
  renameSync(join(folder, 'gitignore'), join(folder, '.gitignore'));
  const base = basename(folder);
  const title = safeTitle(base.charAt(0).toUpperCase() + base.slice(1));
  // A relative path keeps working if both folders move together.
  const path = relative(folder, root);
  const settings = { title, root: (isAbsolute(path) ? root : path).replaceAll('\\', '/') };
  writeFileSync(join(folder, 'raysynapse.json'), JSON.stringify(settings, null, 2) + '\n');
  return { folder, ...settings };
}
