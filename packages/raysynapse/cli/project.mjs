// SPDX-License-Identifier: MIT
// npx raysynapse new and init: a game to change, and a few lines that lead an AI agent to the guides.
import { cpSync, existsSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { basename, join, relative, resolve } from 'node:path';
import { Trouble } from './browser.mjs';

const own = resolve(import.meta.dirname, '..'), template = join(own, 'template');
const read = (file) => readFileSync(file, 'utf8').replaceAll('\r\n', '\n');
const begin = '<!-- raysynapse:start -->', end = '<!-- raysynapse:end -->';
const block = `${begin}
## RaySynapse

This project draws with \`raysynapse\` (WebGPU). It changes often, so what you remember of it is probably out of date.
Before you write code for it read \`node_modules/raysynapse/AGENTS.md\`. It has the rules, the units and the commands:

- \`npx raysynapse docs <words>\` finds guides, recipes and every setting of the installed version.
- \`npx raysynapse shot\` plays the page, takes pictures and names what is wrong. Look at the pictures before you say that something works.
${end}`;

/** Create or refresh the block in AGENTS.md. Everything else in the file stays. */
export function tellAgents(folder = '.') {
  const file = join(folder, 'AGENTS.md'), claude = join(folder, 'CLAUDE.md'), before = existsSync(file) ? read(file) : '', done = [];
  const [from, to] = [before.indexOf(begin), before.indexOf(end)];
  if ((from < 0) !== (to < 0) || to < from) throw new Trouble('AGENTS.md has only one of the two raysynapse marks.', `Remove the line ${from < 0 ? end : begin} and run this again.`);
  const after = from >= 0 ? before.slice(0, from) + block + before.slice(to + end.length) : `${before.trimEnd()}${before.trim() ? '\n\n' : ''}${block}\n`;
  if (after !== before) { writeFileSync(file, after); done.push(before ? 'Changed AGENTS.md' : 'Wrote AGENTS.md'); }
  // Claude Code reads CLAUDE.md, which can point to the same file.
  if (!existsSync(claude)) { writeFileSync(claude, '@AGENTS.md\n'); done.push('Wrote CLAUDE.md, which points to it'); }
  else if (!read(claude).includes('AGENTS.md')) done.push('CLAUDE.md does not name AGENTS.md. Add the line @AGENTS.md to it');
  return { ok: true, text: done.length ? done.join('\n') : 'AGENTS.md is up to date', data: { file, done } };
}

/** Copy the starter. An existing package.json keeps what it says. */
export function create(folder) {
  if (!folder) throw new Trouble('new needs a folder.', 'For example npx raysynapse new my-game, or . for this folder.');
  const root = resolve(folder), names = readdirSync(template, { recursive: true, withFileTypes: true }).filter((entry) => entry.isFile()).map((entry) => relative(template, join(entry.parentPath, entry.name)).replaceAll('\\', '/'));
  const files = names.map((name) => [name, name === 'gitignore' ? '.gitignore' : name]).filter(([name]) => name !== 'package.json');
  const taken = files.map(([, name]) => name).filter((name) => !['.gitignore', 'AGENTS.md', 'CLAUDE.md'].includes(name) && existsSync(join(root, name)));
  if (taken.length) throw new Trouble(`${folder} already has ${taken.slice(0, 3).join(', ')}.`, 'Give the name of a new folder.');
  mkdirSync(root, { recursive: true });
  for (const [name, target] of files) if (!existsSync(join(root, target))) cpSync(join(template, name), join(root, target), { recursive: true });
  const { version } = JSON.parse(read(join(own, 'package.json'))), given = JSON.parse(read(join(template, 'package.json'))), at = join(root, 'package.json'), there = existsSync(at) ? JSON.parse(read(at)) : { name: basename(root).toLowerCase().replace(/[^a-z0-9-]+/g, '-').replace(/^-+|-+$/g, '') || 'game', private: true };
  const inside = there.dependencies?.raysynapse ?? there.devDependencies?.raysynapse, scripts = Object.fromEntries(Object.entries(there.scripts ?? {}).filter(([, line]) => !line.startsWith('echo "Error: no test specified"')));
  writeFileSync(at, JSON.stringify({ ...there, type: 'module', scripts: { ...given.scripts, ...scripts }, dependencies: { ...there.dependencies, ...(!inside && { raysynapse: version }) }, devDependencies: { ...given.devDependencies, ...there.devDependencies } }, null, 2) + '\n');
  tellAgents(root);
  const go = root === resolve('.') ? '' : `  cd ${folder}\n`;
  return { ok: true, text: `Made a game in ${folder}. Next:\n${go}  npm install\n  npm run dev              play it\n  npx raysynapse shot      see it without a window\nStart with src/scene.ts and src/look.ts. AGENTS.md says what each file is for.`, data: { folder: root, files: files.map(([, name]) => name) } };
}
