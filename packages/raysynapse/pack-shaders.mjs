// SPDX-License-Identifier: MIT
// Pack the compiled shader programs of the npm package.
//   node packages/raysynapse/pack-shaders.mjs <folder of lists> <output folder> <file for the names>
// Each list names the programs of one group. The programs of a group share most of their text, so a
// group stores every top-level declaration once, on a line of its own, and which programs use it. WGSL
// takes declarations in any order. A group can also use lines of the base group, which the library
// always loads. A biased camera group also uses its ordinary camera group, named by parent.
// unpack in src/shaders.ts reads this.
//
// The compiler numbers names through a whole program, so the same function has other names in every
// program. Here each function counts its own, which makes most declarations equal. Then every name
// that the compiler made gets a short one, the same in all programs of the package.
//
// `npx raysynapse shaders` packs the surface shaders of a game the same way, with the same names, so that they share
// their lines with the base group too. See cli/shaders.mjs.
//
// Nothing here is trusted: every program is taken out of its pack again and compared with its source.
import { mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { basename, join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

export const FORMAT = 2;

// The base programs that a pipeline with other settings than the usual ones draws with. groupsFor in
// src/shaders.ts knows when. `rest` has those that nothing in the package asks for.
export const parts = {
  sky: ['sky-vs', 'sky-ps'],
  plain: ['physical-scene-ps'],
  direct: ['physical-resolve-ps', 'physical-linear-resolve-ps'],
  samples: ['physical-resolve4-ps', 'physical-linear-resolve4-ps', 'physical-temporal-resolve4-ps', 'physical-temporal-linear-resolve4-ps'],
  rest: ['light-ps', 'scene-ps', 'resolve-ps', 'thin-1', 'thin-linear-1', 'thin-4', 'thin-linear-4', 'physical-thin-vs', 'physical-thin-motion-vs', 'physical-thin-pages-vs',
    'atmosphere-linear-resolve-ps', 'atmosphere-linear-resolve4-ps', 'atmosphere-temporal-linear-resolve-ps', 'atmosphere-temporal-linear-resolve4-ps'],
};

const words = /\/\/.*|\/\*[\s\S]*?\*\/|[A-Za-z_]\w*|\d[\w.]*|\s+|[^]/g, isName = (word) => /^[A-Za-z_]/.test(word), isSpace = (word) => /^(\s|\/[/*])/.test(word);
const isPlain = (word) => /^\w/.test(word), isMark = (word) => !isPlain(word) && !isSpace(word) && !'(){}[],;:.@'.includes(word);

/**
 * The words of a program without spaces. `fn` is the number of the function that a word is in, or -1. A member
 * follows a point. `joined` tells `a--b` from `a - -b`: this mark touches the one before.
 */
function read(text) {
  const all = text.match(words) ?? [], out = [];
  let depth = 0, fn = -1, count = 0, open = false;
  all.forEach((word, at) => {
    if (isSpace(word)) return;
    if (depth === 0 && word === 'fn') { fn = count++; open = false; }
    out.push({ word, at, fn, member: out.at(-1)?.word === '.', joined: at > 0 && isMark(word) && isMark(all[at - 1]) });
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

/** The same program with private names that repeat from function to function. */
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
  return all.join('');
}

/** Whether two programs differ in nothing but the names of what their functions declare, one name for one. */
export function sameProgram(a, b) {
  const [x, y] = [read(a).out, read(b).out], own = [locals(x), locals(y)], there = new Map(), back = new Map();
  return x.length === y.length && x.every(({ word, fn, member, joined }, i) => {
    const other = y[i];
    if (other.fn !== fn || other.member !== member || other.joined !== joined) return false;
    const mine = fn >= 0 && !member && own[0].get(fn)?.names.has(word), its = fn >= 0 && !member && own[1].get(fn)?.names.has(other.word);
    if (!mine || !its) return Boolean(mine) === Boolean(its) && word === other.word;
    const [one, two] = [`${fn} ${word}`, `${fn} ${other.word}`];
    if (!there.has(one) && !back.has(two)) { there.set(one, two); back.set(two, one); }
    return there.get(one) === two && back.get(two) === one;
  });
}

/** The top-level declarations of a program, each as its text. */
export function declarations(text) {
  const { all, out } = read(text), found = [];
  let from = 0, depth = 0;
  out.forEach(({ word, at }, i) => {
    if ('({['.includes(word)) depth++;
    if (')}]'.includes(word)) depth--;
    if (depth || !(word === ';' || (word === '}' && out[i + 1]?.word !== ';'))) return;
    found.push(all.slice(from, at + 1).join('').trim());
    from = at + 1;
  });
  if (from <= (out.at(-1)?.at ?? -1)) throw Error('Text is left after the last declaration');
  const odd = found.find((one) => /^(enable|requires|diagnostic)\b/.test(one));
  if (odd) throw Error(`${odd} has to stay the first line, which packing does not do`);
  return found;
}

/** The text without the spaces that nothing needs, on one line. */
export function squeeze(text) {
  const all = text.match(words) ?? [];
  let out = '', last = '', gap = false;
  for (const word of all) {
    if (isSpace(word)) { gap = true; continue; }
    if (gap && last && ((isPlain(last) && isPlain(word)) || (isMark(last) && isMark(word)))) out += ' ';
    out += word;
    last = word;
    gap = false;
  }
  return out;
}

// Generated names end in such a number. No keyword of WGSL does.
const made = /^[A-Za-z_]\w*(?:_|q)\d+$/, letters = 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ';
// Short reserved words of WGSL.
const kept = 'as asm do fn for get if let mod mut new nil of pub ref set std try use var'.split(' ');
const nth = (i) => (i < 52 ? '' : nth(Math.floor(i / 52) - 1)) + letters[i % 52];

/** One short name for each name that the compiler made. The most frequent ones in the first texts get the shortest. Names in `known` stay. */
export function shortNames(texts, known = new Map()) {
  const counts = new Map(), taken = new Set([...kept, ...known.values()]);
  texts.forEach((text, rank) => {
    for (const word of text.match(words) ?? []) {
      if (made.test(word)) {
        const count = counts.get(word) ?? counts.set(word, texts.map(() => 0)).get(word);
        count[rank]++;
      } else if (isName(word)) taken.add(word);
    }
  });
  const order = [...counts].sort(([, a], [, b]) => { for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return b[i] - a[i]; return 0; });
  const names = new Map(known);
  let next = 0;
  for (const [name] of order) {
    if (known.has(name)) continue;
    let short;
    do short = nth(next++); while (taken.has(short));
    names.set(name, short);
  }
  return names;
}
export const rename = (text, names) => (text.match(words) ?? []).map((word) => names.get(word) ?? word).join('');

// Structs, then variables, then functions, and those of one name together. They are often alike, and gzip only sees the last 32 kB.
const kind = (line) => (/^(@\w+(\([^)]*\))?\s*)*fn\b/.test(line) ? 2 : /^struct\b/.test(line) ? 0 : 1);
const title = (line) => line.match(/\b(?:fn|struct|override|alias|(?:var|const)(?:<[^>]*>)?)\s+(\w+?)(?:_\d+)?\b/)?.[1] ?? '';

/**
 * Programs are [name, declarations], and `base` has the lines of the base group. In the result `sets` lists programs,
 * `of` names the set that uses each line of `text`, and `shared` has [set, first line, number of lines] of the base group.
 */
export function packGroup(programs, base = [], write = (line) => line) {
  const own = new Map(), shared = new Map(), there = new Map(base.map((line, i) => [line, i])), sets = [], ids = new Map();
  programs.forEach(([name, lines], program) => {
    const texts = lines.map(write);
    if (new Set(texts).size !== texts.length) throw Error(name + ' declares something twice');
    texts.forEach((text, i) => {
      const at = there.get(text);
      if (at !== undefined) (shared.get(at) ?? shared.set(at, []).get(at)).push(program);
      else (own.get(text) ?? own.set(text, { line: lines[i], users: [] }).get(text)).users.push(program);
    });
  });
  const set = (users) => ids.get(users.join()) ?? (ids.set(users.join(), sets.push(users) - 1), sets.length - 1);
  const first = new Map(), rows = [...own].map(([text, { line, users }], i) => {
    if (!first.has(title(line))) first.set(title(line), i);
    return { text, users, kind: kind(line), first: first.get(title(line)) };
  }).sort((a, b) => a.kind - b.kind || a.first - b.first);
  const of = rows.map(({ users }) => set(users)), runs = [];
  for (const [at, users] of [...shared].sort(([a], [b]) => a - b)) {
    const run = runs.findLast(([id]) => id === set(users));
    if (run && run[1] + run[2] === at) run[2]++;
    else runs.push([set(users), at, 1]);
  }
  return { format: FORMAT, files: programs.map(([name]) => name), sets, of, shared: runs, text: rows.map(({ text }) => text).join('\n') };
}

export const linesOf = (group) => (group.text ? group.text.split(/\r?\n/) : []);
export function unpackGroup(group, base = []) {
  const out = group.files.map(() => []), give = (set, lines) => group.sets[set].forEach((file) => out[file].push(...lines));
  linesOf(group).forEach((line, i) => give(group.of[i], [line]));
  for (const [set, from, count] of group.shared) give(set, base.slice(from, from + count));
  return group.files.map((name, i) => [name, out[i].join('\n')]);
}

/** Whether a program from a pack is its source with other names and another order of declarations. */
export function sameAfterPacking(source, packed, names) {
  const back = new Map([...names].map(([long, short]) => [short, long]));
  if (back.size !== names.size) return false;
  const plain = (one) => read(one).out.map(({ word, joined }) => (joined ? '+' : ' ') + word).join('');
  const mine = tidy(source), theirs = declarations(packed).map((one) => plain(rename(one, back))).sort(), own = declarations(mine).map(plain).sort();
  return sameProgram(source, mine) && own.length === theirs.length && own.every((one, i) => one === theirs[i]);
}

/** One program as declarations for packPrograms, which mean the same as its text. A note beside a surface program is one line. */
export function cutProgram(name, text) {
  if (!name.endsWith('.wgsl')) return [name, [text.trim()]];
  // The engine marks the first position that it finds, so there may be only one.
  if (/@vertex\b/.test(text) && text.split('@builtin(position)').length > 2) throw Error(name + ' names @builtin(position) twice');
  const tidied = tidy(text);
  if (!sameProgram(text, tidied)) throw Error(name + ' is another program with tidy names');
  return [name, declarations(tidied)];
}
/** packGroup with short names. Throws unless each program comes out as sameAfterPacking asks, and looks at a line that many programs share once. */
export function packPrograms(programs, base, names) {
  const back = new Map([...names].map(([long, short]) => [short, long])), plain = (line) => read(line).out.map(({ word, joined }) => (joined ? '+' : ' ') + word).join(''), done = new Map();
  if (back.size !== names.size) throw Error('Two names became the same short one');
  for (const [name, lines] of programs) if (!name.endsWith('.wgsl')) for (const line of lines) done.set(line, line); // A note is no code.
  const write = (line) => {
    if (!done.has(line)) {
      const short = squeeze(rename(line, names));
      if (plain(rename(short, back)) !== plain(line)) throw Error(`This line is another one after packing: ${line.slice(0, 200)}`);
      done.set(line, short);
    }
    return done.get(line);
  };
  const packed = packGroup(programs, base, write), again = unpackGroup(packed, base);
  programs.forEach(([name, lines], i) => { if (again[i][0] !== name || again[i][1].split('\n').sort().join('\n') !== lines.map(write).sort().join('\n')) throw Error(name + ' is another program after packing'); });
  return packed;
}

export function packShaders(lists, output, namesFile) {
  const groups = new Map(readdirSync(lists).filter((name) => name.endsWith('.txt')).sort().map((name) =>
    [name.slice(0, -4), readFileSync(join(lists, name), 'utf8').split(/\r?\n/).filter(Boolean).map((path) => [basename(path), readFileSync(path, 'utf8')])]));
  if (!groups.has('base')) throw Error('The base group is missing from ' + lists);
  for (const [part, names] of Object.entries(parts)) {
    const base = groups.get('base'), some = names.map((name) => base.find(([file]) => file === name + '.wgsl') ?? name), gone = some.find((one) => typeof one === 'string');
    if (gone) throw Error(`${gone} is not a base program any more. Change parts in packages/raysynapse/pack-shaders.mjs`);
    groups.set('base', base.filter((one) => !some.includes(one)));
    groups.set(part, some);
  }
  // A biased camera shares declarations with the ordinary group already selected by the game.
  // Ordinary groups must be packed first; their own lines follow base in the shared index space.
  const ordinary = [...groups.keys()].filter((name) => name !== 'base' && !name.startsWith('upscale-')).sort();
  const biased = [...groups.keys()].filter((name) => name.startsWith('upscale-')).sort();
  const order = ['base', ...ordinary, ...biased];
  const cut = new Map(order.map((group) => [group, groups.get(group).map(([name, text]) => cutProgram(name, text))]));
  const unique = (some) => [...new Set(some.flatMap((group) => cut.get(group).flatMap(([, lines]) => lines)))].join('\n');
  const names = shortNames([unique(['base']), unique(order)]);
  rmSync(output, { recursive: true, force: true });
  mkdirSync(output, { recursive: true });
  if (namesFile) writeFileSync(namesFile, JSON.stringify(Object.fromEntries(names)));
  let base = [];
  const packedGroups = new Map();
  return order.map((group) => {
    const parent = group.startsWith('upscale-') ? group.slice('upscale-'.length) : undefined;
    if (parent && !packedGroups.has(parent)) throw Error(`${group} has no ordinary camera group ${parent}`);
    const shared = parent && parent !== 'base' ? [...base, ...linesOf(packedGroups.get(parent))] : base;
    const packed = packPrograms(cut.get(group), shared, names), sources = groups.get(group);
    if (parent && parent !== 'base') packed.parent = parent;
    packedGroups.set(group, packed);
    if (group === 'base') base = linesOf(packed);
    const json = JSON.stringify(packed);
    writeFileSync(join(output, group + '.json'), json);
    return { group, programs: sources.length, source: sources.reduce((sum, [, text]) => sum + text.length, 0), packed: json.length };
  });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const [lists, output, names, ...extra] = process.argv.slice(2);
  if (!lists || !output || extra.length) {
    console.error('Usage: node packages/raysynapse/pack-shaders.mjs <folder of lists> <output folder> [file for the names]');
    process.exit(2);
  }
  for (const row of packShaders(resolve(lists), resolve(output), names && resolve(names)))
    console.log(`${row.group.padEnd(20)} ${String(row.programs).padStart(4)} programs ${String(row.source).padStart(9)} -> ${row.packed} bytes`);
}
