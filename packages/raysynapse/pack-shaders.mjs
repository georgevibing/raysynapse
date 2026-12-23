// SPDX-License-Identifier: MIT
// Pack the compiled shader programs of the npm package.
//   node packages/raysynapse/pack-shaders.mjs <folder of lists> <output folder>
// Each list names the programs of one group. The programs of a group share most of their text,
// so a group stores every top-level block once and each program as a row of block numbers.
// A block that the base group already holds is a negative number: -1 is its first block.
// The library always loads the base group first. unpack in src/shaders.ts reads this.
//
// The compiler numbers temporary names through a whole program, so the same function has other names
// in every program. Here each function counts its own, which makes most of those blocks equal.
import { mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { basename, join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

export const FORMAT = 1;

const words = /\/\/.*|\/\*[\s\S]*?\*\/|[A-Za-z_]\w*|\d[\w.]*|\s+|[^]/g, isName = (word) => /^[A-Za-z_]/.test(word), isSpace = (word) => /^\s/.test(word);

/** The words of a program without spaces. `fn` is the number of the function that a word is in, or -1. A member follows a point. */
function read(text) {
  const all = text.match(words) ?? [], out = [];
  let depth = 0, fn = -1, count = 0, open = false;
  all.forEach((word, at) => {
    if (isSpace(word)) return;
    if (depth === 0 && word === 'fn') { fn = count++; open = false; }
    out.push({ word, at, fn, member: out.at(-1)?.word === '.' });
    if (word === '{') { depth++; open = true; }
    if (word === '}' && --depth === 0 && open) fn = -1;
  });
  if (depth) throw Error('A brace is left open');
  return { all, out };
}

/** The parameters and variables that each function declares, in order. */
function locals(out) {
  const found = new Map();
  out.forEach(({ word, fn, member }, i) => {
    if (fn < 0 || member || !isName(word)) return;
    const names = found.get(fn) ?? found.set(fn, { names: new Set(), body: false }).get(fn);
    if (!names.body && out[i + 1]?.word === ':') names.names.add(word);
    if (['var', 'let', 'const'].includes(word)) {
      let next = i + 1;
      if (out[next].word === '<') while (out[next++].word !== '>');
      names.names.add(out[next].word);
      names.body = true;
    }
  });
  return found;
}

/** The same program with short names that repeat from function to function, and without empty lines. */
export function tidy(text) {
  const { all, out } = read(text), used = new Set(out.map(({ word }) => word)), outside = new Set(out.filter(({ fn, member }) => fn < 0 && !member).map(({ word }) => word)), renamed = new Map();
  for (const [fn, { names }] of locals(out)) {
    const count = new Map(), to = new Map();
    for (const name of names) {
      if (outside.has(name)) continue; // Never touch a name that means something outside too.
      const stem = name.replace(/_?\d+$/, '');
      let made;
      do {
        count.set(stem, (count.get(stem) ?? -1) + 1);
        made = `${stem}q${count.get(stem)}`;
      } while (used.has(made));
      to.set(name, made);
    }
    renamed.set(fn, to);
  }
  for (const { word, at, fn, member } of out) if (fn >= 0 && !member) all[at] = renamed.get(fn)?.get(word) ?? word;
  return all.join('').replace(/\n{2,}/g, '\n');
}

/** Whether two programs differ in nothing but the names of what their functions declare, one name for one. */
export function sameProgram(a, b) {
  const [x, y] = [read(a).out, read(b).out], own = [locals(x), locals(y)], there = new Map(), back = new Map();
  return x.length === y.length && x.every(({ word, fn, member }, i) => {
    const other = y[i];
    if (other.fn !== fn || other.member !== member) return false;
    const mine = fn >= 0 && !member && own[0].get(fn)?.names.has(word), its = fn >= 0 && !member && own[1].get(fn)?.names.has(other.word);
    if (!mine || !its) return Boolean(mine) === Boolean(its) && word === other.word;
    const [one, two] = [`${fn} ${word}`, `${fn} ${other.word}`];
    if (!there.has(one) && !back.has(two)) { there.set(one, two); back.set(two, one); }
    return there.get(one) === two && back.get(two) === one;
  });
}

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
    const sources = paths.map((path) => [basename(path), readFileSync(path, 'utf8')]), programs = sources.map(([name, text]) => [name, tidy(text)]);
    sources.forEach(([name, text], i) => { if (!sameProgram(text, programs[i][1])) throw Error(name + ' is another program with short names'); });
    const packed = packGroup(programs, base);
    const again = new Map(unpackGroup(packed, base));
    for (const [name, text] of programs) if (again.get(name) !== text) throw Error(name + ' does not survive packing');
    if (group === 'base') base = packed.blocks;
    const json = JSON.stringify(packed);
    writeFileSync(join(output, group + '.json'), json);
    report.push({ group, programs: programs.length, source: sources.reduce((sum, [, text]) => sum + text.length, 0), packed: json.length });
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
