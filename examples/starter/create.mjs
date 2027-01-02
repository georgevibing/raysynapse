// SPDX-License-Identifier: MIT
// Create a game project from the template. ./dev new and create-raysynapse call this.
import { execFileSync } from 'node:child_process';
import { chmodSync, cpSync, existsSync, mkdirSync, readdirSync, readFileSync, realpathSync, renameSync, writeFileSync } from 'node:fs';
import { basename, dirname, isAbsolute, join, relative, resolve, sep } from 'node:path';

const here = import.meta.dirname;

// Letters, digits, spaces and common marks. The title reaches C++, CMake, HTML and JSON.
const safeTitle = (name) =>
  name.normalize('NFC').replace(/[-_]+/g, ' ').replace(/[^\p{L}\p{N} .!]/gu, '').replace(/\s+/g, ' ').trim().slice(0, 60) || 'My game';

// Follow links in the part of the path that exists.
const real = (path) => (existsSync(path) ? realpathSync.native(path) : join(real(dirname(path)), basename(path)));

const fail = (message) => { throw Object.assign(new Error(message), { user: true }); };
const full = (text) => (/^[0-9a-f]{40}$/.test(text ?? '') ? text : null);

// github:owner/name and similar short forms become an address git can fetch.
export function repositoryUrl(value) {
  const text = typeof value === 'string' ? value : value?.url ?? '';
  const short = /^github:([\w.-]+\/[\w.-]+)$/.exec(text);
  return short ? `https://github.com/${short[1]}.git` : text.replace(/^git\+/, '');
}

// The commit a renderer folder holds. A source archive carries it in tools/revision.txt,
// a restored pin in .revision, and a clone in git.
export function revisionOf(root) {
  for (const file of ['.revision', 'tools/revision.txt']) {
    try {
      const found = full(readFileSync(join(root, file), 'utf8').trim());
      if (found) return found;
    } catch {
      // Try the next source.
    }
  }
  try {
    const inside = execFileSync('git', ['-C', root, 'rev-parse', '--show-toplevel', 'HEAD'], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'], windowsHide: true }).trim().split(/\r?\n/);
    // A folder unpacked inside another repository is not that repository.
    return real(inside[0]) === real(root) ? full(inside[1]) : null;
  } catch {
    return null;
  }
}

// The renderer this file belongs to, when it runs from a checkout or a source archive.
export function checkout() {
  const root = resolve(here, '../..');
  if (!existsSync(join(root, 'raysynapse/CMakeLists.txt'))) return null;
  const { repository } = JSON.parse(readFileSync(join(root, 'package.json'), 'utf8'));
  return { root, repository: repositoryUrl(repository), revision: revisionOf(root) };
}

// Keep the template credits identical in a checkout, the npm archive and a standalone game.
export function starterCredits(root) {
  const all = readFileSync(join(root, 'NOTICES.md'), 'utf8').replaceAll('\r\n', '\n');
  const section = /^## Starter template\n+([^]*?)(?=^## |(?![^]))/m.exec(all)?.[1].trim();
  if (!section) throw Error('NOTICES.md has no "## Starter template" section.');
  return section.replaceAll('examples/starter/template/', 'template/');
}

function gameCredits(from) {
  const license = readFileSync(join(from?.root ?? here, 'LICENSE'), 'utf8').trim();
  const credits = starterCredits(from?.root ?? here);
  return ['# RaySynapse starter credits', '', credits.replaceAll('template/', '').replace('[`LICENSE`](LICENSE)', 'the MIT license below'),
    '', '## License for the starter code and robot', '', license, ''].join('\n');
}

// options.template  Folder to copy. Default is the template beside this file.
// options.renderer  { repository, revision } to pin. Default is this checkout.
// options.local     Renderer folder to build with on this computer. Default is this checkout.
//                   Pass false to use only the pinned revision.
export function createProject(target, options = {}) {
  const folder = resolve(target);
  const from = checkout();
  const template = options.template ?? join(here, 'template');
  const pin = { repository: options.renderer?.repository ?? from?.repository, revision: options.renderer?.revision ?? from?.revision };
  const local = options.local === false ? null : options.local ?? from?.root ?? null;
  for (const root of [from?.root, local].filter(Boolean)) {
    const inside = relative(real(root), real(folder));
    if (!isAbsolute(inside) && inside.split(sep)[0] !== '..')
      fail(`Choose a folder outside the RaySynapse checkout, for example ${join('..', basename(folder) || 'my-game')}`);
  }
  if (/["$;%\r\n]/.test(folder)) fail('Choose a path without quotes, dollar signs, semicolons or percent signs.');
  if (existsSync(folder) && readdirSync(folder).length) fail(`${folder} is not empty. Choose a new folder.`);
  if (!pin.repository) fail('No renderer repository is known. Pass one with --repository.');
  if (!full(pin.revision) && !local)
    fail('The renderer revision is unknown. Pass --revision with a full 40-character commit, or create the project from a git clone.');
  const credits = gameCredits(from);
  mkdirSync(folder, { recursive: true });
  // One entry at a time. Node 24 ends without a message when it copies a folder to a place like D:\my-game.
  for (const name of readdirSync(template)) cpSync(join(template, name), join(folder, name), { recursive: true });
  // Ship the offline API digest and recipes beside the pinned renderer under .raysynapse/ (git-ignored, excluded from dist/).
  const apiSource = options.api ?? (from?.root ? join(from.root, 'docs/api') : join(here, 'api'));
  const recipesSource = options.recipes ?? (from?.root ? join(from.root, 'docs/recipes') : join(here, 'recipes'));
  if (existsSync(apiSource)) cpSync(apiSource, join(folder, '.raysynapse/api'), { recursive: true });
  if (existsSync(recipesSource)) cpSync(recipesSource, join(folder, '.raysynapse/recipes'), { recursive: true });
  writeFileSync(join(folder, 'RAYSYNAPSE.md'), credits);
  // Stored without the dot, so they do not affect this repository or an npm package.
  for (const name of ['gitignore', 'gitattributes']) renameSync(join(folder, name), join(folder, '.' + name));
  chmodSync(join(folder, 'dev'), 0o755); // Packages and Windows checkouts lose the executable bit.
  const base = basename(folder);
  const title = safeTitle(base.charAt(0).toUpperCase() + base.slice(1));
  const settings = { title, renderer: { repository: pin.repository, revision: full(pin.revision) ?? '' } };
  writeFileSync(join(folder, 'raysynapse.json'), JSON.stringify(settings, null, 2) + '\n');
  if (local) {
    // A relative path keeps working if both folders move together. This file is not committed.
    // Resolve links first: macOS keeps its temporary folder behind one.
    const path = relative(real(folder), real(local));
    writeFileSync(join(folder, 'raysynapse.local.json'), JSON.stringify({ renderer: (isAbsolute(path) ? local : path).replaceAll('\\', '/') }, null, 2) + '\n');
  }
  return { folder, ...settings, local };
}
