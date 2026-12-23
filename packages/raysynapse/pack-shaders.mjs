// SPDX-License-Identifier: MIT
// Pack the compiled shader programs of the npm package.
//   node packages/raysynapse/pack-shaders.mjs <folder of lists> <output folder>
// Each list names the programs of one group. The programs of a group share most of their text,
// so a group stores every top-level block once and each program as a row of block numbers.
// A block that the base group already holds is a negative number: -1 is its first block.
// The library always loads the base group first. unpackShaders in src/shaders.ts reads this.
import { mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { basename, join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

export const FORMAT = 1;

// Cut after each top-level declaration. Joining the parts gives the same text again.
export const blocks = (text) => text.split(/(?<=\n)(?=[^\s})\]])/);

export function packGroup(programs, base = []) {
  const shared = new Map(base.map((block, i) => [block, -1 - i])), own = new Map();
  const files = {};
  for (const [name, text] of programs)
    files[name] = blocks(text).map((block) => {
      if (shared.has(block)) return shared.get(block);
      if (!own.has(block)) own.set(block, own.size);
      return own.get(block);
    });
  return { format: FORMAT, blocks: [...own.keys()], files };
}

export const unpackGroup = (group, base = []) =>
  Object.entries(group.files).map(([name, row]) => [name, row.map((i) => (i < 0 ? base[-1 - i] : group.blocks[i])).join('')]);

export function packShaders(lists, output) {
  const groups = readdirSync(lists).filter((name) => name.endsWith('.txt')).map((name) => name.slice(0, -4));
  if (!groups.includes('base')) throw Error('The base group is missing from ' + lists);
  rmSync(output, { recursive: true, force: true });
  mkdirSync(output, { recursive: true });
  const report = [];
  let base = [];
  for (const group of ['base', ...groups.filter((name) => name !== 'base').sort()]) {
    const paths = readFileSync(join(lists, group + '.txt'), 'utf8').split('\n').filter(Boolean);
    const programs = paths.map((path) => [basename(path), readFileSync(path, 'utf8')]);
    const packed = packGroup(programs, base);
    const again = new Map(unpackGroup(packed, base));
    for (const [name, text] of programs) if (again.get(name) !== text) throw Error(name + ' does not survive packing');
    if (group === 'base') base = packed.blocks;
    const json = JSON.stringify(packed);
    writeFileSync(join(output, group + '.json'), json);
    report.push({ group, programs: programs.length, source: programs.reduce((sum, [, text]) => sum + text.length, 0), packed: json.length });
  }
  return report;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const [lists, output, ...extra] = process.argv.slice(2);
  if (!lists || !output || extra.length) {
    console.error('Usage: node packages/raysynapse/pack-shaders.mjs <folder of lists> <output folder>');
    process.exit(2);
  }
  for (const row of packShaders(resolve(lists), resolve(output)))
    console.log(`${row.group.padEnd(20)} ${String(row.programs).padStart(4)} programs ${String(row.source).padStart(9)} -> ${row.packed} bytes`);
}
