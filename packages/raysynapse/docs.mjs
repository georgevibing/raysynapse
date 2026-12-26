// SPDX-License-Identifier: MIT
// The guides inside the package: the TypeScript guide, the recipes, the look guide and one line for every setting. All of them
// come from the files of the site and from the types, so they always belong to the version that somebody installed.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, posix, resolve } from 'node:path';
import { pages as map } from '../../website/docs.mjs';
import { digest, pages } from './digest.mjs';

const root = resolve(import.meta.dirname, '../..'), site = 'https://raysynapse.com/docs/';
const own = new Map([['docs/typescript.md', 'guide.md'], ['docs/typescript-recipes.md', 'recipes.md'], ['docs/look.md', 'look.md'], ['docs/shaders.md', 'shaders.md'], ['docs/typescript-api.md', 'index.md']]);
const text = (file) => readFileSync(join(root, file), 'utf8').replaceAll('\r\n', '\n');

/** Links between the guides lead to the copy in the package where there is one, else to the site. */
export function link(target, from) {
  if (/^(?:https?:|#)/.test(target)) return target;
  const [path, anchor] = target.split('#'), file = posix.normalize(posix.join(posix.dirname(from), path)), hash = anchor ? '#' + anchor : '';
  if (own.has(file)) return own.get(file) + (file === 'docs/typescript-api.md' ? '' : hash);
  const row = map.find(([, , , source]) => source === file);
  if (row) return `${site}${row[1]}/${hash}`;
  return `https://github.com/georgevibing/raysynapse/blob/main/${file}${hash}`;
}
const page = (file) => text(file).replace(/\]\(([^()\s]+)\)/g, (_, target) => `](${link(target, file)})`);
const headings = (body, level) => { let code = false; return body.split('\n').filter((line) => { if (line.startsWith('```')) code = !code; return !code && line.startsWith(level + ' '); }).map((line) => line.slice(level.length + 1)); };

/** The shader guide without the parts that only a C++ game needs. */
const shaderGuide = () => page('docs/shaders.md').replace(/^<!-- C\+\+ -->\n[\s\S]*?^<!-- \/C\+\+ -->\n+/gm, '')
  .replace(/^\[C\+\+\]\(#use-it-in-c\) and .*\n+/m, '').replace(/^\|.*(?:engine_stage_|CMake|computeBend|outside Quality::shaders).*\n/gm, '')
  .replace('`shaders/stripes.slang`', '`src/shaders/stripes.slang`').replace(/^### Use it in TypeScript$/m, '### Compile and use it');

/** Every page by its path below docs/. */
export function guides(dist) {
  const guide = page('docs/typescript.md').replace(/^### Build the package yourself\n[\s\S]*?(?=^## )/m, ''), recipes = page('docs/typescript-recipes.md'), look = page('docs/look.md'), settings = digest(dist);
  const index = `# RaySynapse guides

\`npx raysynapse docs <words>\` prints the best piece about something: a task, a type such as \`Exposure\`, or a name such as \`renderer.addLight\`.

**guide**, how to use each part: ${headings(guide, '###').join(' · ')}

**recipes**, short answers with code: ${headings(recipes, '##').join(' · ')}

**shaders**, surfaces of your own, such as water, stripes, a dissolve or a flag in the wind: ${headings(shaderGuide(), '###').join(' · ')}

**look**, one page: how to make it look good, and which look to start from

**settings**, one line for every setting and method:
${pages.map(([id, title, from]) => `- ${id}: ${title}${from === 'raysynapse' ? '' : `, from \`${from}\``}`).join('\n')}

More about each feature, with its cost and limits: ${site}features/
`;
  return new Map([['index.md', index], ['guide.md', guide], ['recipes.md', recipes], ['look.md', look], ['shaders.md', shaderGuide()], ...[...settings].map(([id, body]) => [`settings/${id}.md`, body])]);
}

export function writeGuides(dist, folder) {
  for (const [name, body] of guides(dist)) {
    mkdirSync(dirname(join(folder, name)), { recursive: true });
    writeFileSync(join(folder, name), body);
  }
}
