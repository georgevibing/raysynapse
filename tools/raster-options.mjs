// SPDX-License-Identifier: MIT
// The declarations used for the C++ validator are also the source of the guide.
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { resolve } from 'node:path';

const read = path => readFileSync(new URL('../' + path, import.meta.url), 'utf8').replaceAll('\r\n', '\n');
export const rules = read('raysynapse/device/raster-options.def');
export const pipeline = read('raysynapse/device/pipeline.hpp');

function fields(header, owner) {
  const block = header.split('struct ' + owner + ' {')[1]?.split('\n};')[0];
  if (!block) throw Error('Cannot find ' + owner + ' declarations');
  // Data members before the first method. Ignore comments, preprocessor lines
  // nested initializers and template arguments. Keep every comma-separated declarator.
  return block.replace(/\/\/[^\n]*|^\s*#[^\n]*/gm, '').split('bool operator==')[0]
    .replace(/\{[^{}]*\}/g, '').replace(/<[^<>;]*>/g, '').split(';').flatMap(line => {
      if (!line.trim()) return [];
      return line.split(',').map(part => {
        const name = part.split('=')[0].trim().match(/\b(\w+)$/)?.[1];
        if (!name) throw Error('Cannot read ' + owner + ' member ' + part.trim());
        return owner + '_' + name;
      });
    });
}

const code = text => String.fromCharCode(96) + text + String.fromCharCode(96);
export function table(source = rules, header = pipeline) {
  const rows = new Map();
  for (const [, owner, field, use] of source.matchAll(/^RS_OPTION\((\w+), (\w+), .+, "([^"]+)"\)$/gm)) {
    const key = owner + '_' + field;
    if (rows.has(key)) throw Error('Duplicate option ' + key);
    rows.set(key, { name: owner + '::' + field, use, required: [], recovery: [], excluded: [] });
  }
  for (const owner of ['Quality', 'Effects']) {
    const members = new Set(fields(header, owner));
    for (const key of members) if (!rows.has(key)) throw Error('Missing option ' + key);
    for (const key of rows.keys())
      if (key.startsWith(owner + '_') && !members.has(key)) throw Error('Obsolete option ' + key);
  }
  for (const [, a, b] of source.matchAll(/^RS_CONFLICT\((\w+), (\w+)\)$/gm)) {
    if (!rows.has(a) || !rows.has(b)) throw Error('Unknown option in ' + a + ' / ' + b);
    rows.get(a).excluded.push(rows.get(b).name);
    rows.get(b).excluded.push(rows.get(a).name);
  }
  for (const [, option, needed, reason] of source.matchAll(/^RS_REQUIRES\((\w+), (\w+), "([^"]+)"\)$/gm)) {
    if (!rows.has(option) || !rows.has(needed)) throw Error('Unknown requirement in ' + option + ' / ' + needed);
    rows.get(option).required.push(rows.get(needed).name);
    rows.get(option).recovery.push(reason);
  }
  const lines = ['| Option or call | Use | Direct exclusions |', '|---|---|---|'];
  for (const { name, use, required, recovery, excluded } of rows.values()) {
    const guidance = required.length ? 'Requires ' + required.map(code).join(' and ') + '. ' + recovery.join('. ') : use;
    lines.push('| ' + code(name) + ' | ' + guidance + ' | ' + (excluded.map(code).join(', ') || '—') + ' |');
  }
  return lines.join('\n');
}

export function guide() {
  const doc = read('docs/game-api.md');
  const start = '<!-- raster-options -->', end = '<!-- /raster-options -->';
  if (!doc.includes(start) || !doc.includes(end)) throw Error('Missing raster options table markers');
  return { doc, updated: doc.slice(0, doc.indexOf(start)) + start + '\n' + table() + '\n' + doc.slice(doc.indexOf(end)) };
}
if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const { doc, updated } = guide();
  if (process.argv[2] === '--write') writeFileSync(new URL('../docs/game-api.md', import.meta.url), updated);
  else if (doc !== updated) throw Error('Update the option table with node tools/raster-options.mjs --write');
}
