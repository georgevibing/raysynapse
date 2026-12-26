// SPDX-License-Identifier: MIT
// The code of docs/typescript-recipes.md, one piece for each recipe, and its surface shaders. types.test.mjs compiles it and
// recipes.page.test.mjs plays it.
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

export function recipes(file = join(import.meta.dirname, '../../docs/typescript-recipes.md')) {
  return readFileSync(file, 'utf8').replaceAll('\r\n', '\n').split(/^## /m).slice(1).map((text) => ({
    title: text.slice(0, text.indexOf('\n')), code: [...text.matchAll(/```ts\n([\s\S]*?)```/g)].map((match) => match[1]).join('\n'),
    shaders: [...text.matchAll(/`src\/shaders\/(\w+)\.slang`[^`]*```hlsl\n([\s\S]*?)```/g)].map(([, name, code]) => ({ name, code })),
  })).filter(({ code }) => code);
}
