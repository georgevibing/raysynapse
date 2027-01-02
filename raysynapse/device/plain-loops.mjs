// Write the counted loops of a compiled WGSL program as `for`, then drop its indents, empty lines and spare spaces.
//
// Slang ends every loop with a break: `loop { if(i < n) { } else { break; } .. i = i + 1; }`. A browser
// cannot see that such a loop ends, so it may add a counter of its own, and GPU compilers then optimize
// it less. A `for` with a counter that nothing else touches needs none. The result is the same.
//
//   node raysynapse/device/plain-loops.mjs <file.wgsl>      rewrites the file in place
import { readFileSync, writeFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

const HEAD = /\bloop\s*\{\s*if\(([^{};]*)\)\s*\{\s*\}\s*else\s*\{\s*break;\s*\}/g;
const word = (name) => new RegExp(`\\b${name}\\b`, 'g');
const count = (text, name) => (text.match(word(name)) ?? []).length;
const blank = (text, from, to) => text.slice(0, from) + ' '.repeat(to - from) + text.slice(to);
function closing(text, open) {
  let depth = 0;
  for (let i = open; i < text.length; ++i)
    if (text[i] === '{') ++depth;
    else if (text[i] === '}' && --depth === 0) return i;
  return -1;
}
// The statements of a function body: { kind, start, end, text?, cond?, blocks? }. Throws on what Slang does not write.
function parse(text, at, stop) {
  const list = [];
  const space = () => { while (/\s/.test(text[at] ?? '')) ++at; };
  const round = () => { // A condition in brackets.
    const start = at;
    for (let depth = 0; at < stop; ++at)
      if (text[at] === '(') ++depth;
      else if (text[at] === ')' && --depth === 0) return text.slice(start, ++at);
    throw Error('Unclosed condition');
  };
  const block = () => {
    space();
    if (text[at] !== '{') throw Error('Expected a block');
    const end = closing(text, at), inner = parse(text, at + 1, end);
    at = end + 1;
    return inner;
  };
  for (space(); at < stop; space()) {
    const start = at, kind = /^(?:if|loop|for|switch|\{)/.exec(text.slice(at, at + 6))?.[0];
    if (kind === '{') list.push({ kind: 'block', start, blocks: [block()], end: at });
    else if (kind && !/\w/.test(text[at + kind.length])) {
      at += kind.length;
      space();
      const cond = kind === 'loop' ? '' : round();
      if (kind === 'switch') { // Not analysed.
        space();
        at = closing(text, at) + 1;
        if (/\bcontinue\b/.test(text.slice(start, at))) throw Error('A switch that continues a loop');
        list.push({ kind: 'simple', start, text: text.slice(start, at), end: at });
        continue;
      }
      const blocks = [block()];
      const other = kind === 'if' && /^\s*else\b/.exec(text.slice(at, stop));
      if (other) {
        at += other[0].length;
        space();
        if (text[at] !== '{') throw Error('Expected a block after else');
        blocks.push(block());
      }
      list.push({ kind, start, cond, blocks, end: at });
    } else {
      const end = text.indexOf(';', at);
      if (end < 0 || end >= stop || /[{}]/.test(text.slice(at, end))) throw Error('Unknown statement');
      at = end + 1;
      list.push({ kind: 'simple', start, text: text.slice(start, end), end: at });
    }
  }
  return list;
}

// Whether the value that `name` has when the loop at `target` ends can still be read.
function readLater(body, name, target) {
  let found = false;
  const uses = (text) => count(text, name) > 0;
  const write = new RegExp(`^(?:${name} = ([^]*)|var ${name} : \\w+(?: = ([^]*))?)$`);
  // Is `name` read before it is written, from here on? `out`, `quit` and `again` say so for what follows.
  const block = (list, out, quit, again) => list.reduceRight((after, s) => statement(s, after, quit, again), out);
  const statement = (s, out, quit, again) => {
    if (s.kind === 'simple') {
      if (/^break\b/.test(s.text)) return quit;
      if (/^continue\b/.test(s.text)) return again;
      const set = write.exec(s.text);
      if (set) return uses(set[1] ?? set[2] ?? '');
      return uses(s.text) || (!/^return\b/.test(s.text) && out); // Execution continues after `discard`.
    }
    if (s.kind === 'block') return block(s.blocks[0], out, quit, again);
    if (s.kind === 'if') return uses(s.cond) || block(s.blocks[0], out, quit, again) || (s.blocks[1] ? block(s.blocks[1], out, quit, again) : out);
    if (s.start === target) found ||= out;
    let head = s.kind === 'for' && (out || uses(s.cond));
    for (let i = 0; i < 2; ++i) head = block(s.blocks[0], head, out, head) || head;
    return head;
  };
  block(body, false, false, false);
  return found;
}

// The loop as a counter, a bound, a step and a body without the step, or null when it is not that simple.
function counted(cond, body) {
  const name = /^\(*(\w+) <=? /.exec(cond)?.[1];
  if (!name || count(cond, name) !== 1) return null;
  const plus = `(${name} \\+ (u32|i32)\\((?:u32\\(|i32\\()?[1-9]\\d*\\)?\\))`;
  const direct = new RegExp(`^${name} = ${plus}$`), copied = new RegExp(`^${name} = (\\w+)$`);
  const steps = [];
  // The step that `list` takes before its statement `stop`. Nothing may read the counter after it.
  // It stands there itself, or goes through a value that nothing else reads:
  // `var next : u32 = i + u32(1); .. i = next;`
  const last = (list, stop) => {
    for (let i = stop - 1; i >= 0; --i) {
      const s = list[i], text = s.text ?? body.slice(s.start, s.end), own = s.kind === 'simple';
      const by = own && direct.exec(text), copy = own && copied.exec(text)?.[1];
      if (by) return { by: by[1], type: by[2], cut: [s] };
      if (!count(text, name)) continue;
      const made = copy && list.slice(0, i).findLast((one) => one.kind === 'simple' && one.text.startsWith(`var ${copy} : `));
      const from = made && new RegExp(`^var ${copy} : (?:u32|i32) = ${plus}$`).exec(made.text);
      if (!from || count(body.slice(made.start, list.at(-1).end), copy) !== 2) return null;
      return { by: from[1], type: from[2], cut: [made, s] };
    }
    return null;
  };
  // A round ends at the end of the body, or at a `continue`. Slang repeats the step before each.
  // One in an inner loop belongs to that loop.
  const rounds = (list) => list.forEach((s, i) => {
    if (s.kind === 'simple' && /^continue\b/.test(s.text)) steps.push(last(list, i));
    else if (s.kind === 'if' || s.kind === 'block') s.blocks.forEach(rounds);
  });
  try {
    const list = parse(body, 0, body.length);
    rounds(list);
    steps.push(last(list, list.length));
  } catch {
    return null;
  }
  const { by, type } = steps[0] ?? {};
  if (steps.some((step) => step?.by !== by) || !by) return null;
  let rest = body;
  for (const { start, end } of steps.flatMap((step) => step.cut)) rest = blank(rest, start, end);
  // Nothing else may write the counter or take its address.
  if (new RegExp(`\\b${name}\\)*\\s*(?:[-+*/%|&^]|<<|>>)?=(?!=)|&\\(*${name}\\b`).test(rest)) return null;
  return { name, type, by, rest };
}

export function plainLoops(code) {
  let made = 0, out = '', at = 0;
  for (const m of code.matchAll(/^fn \w+\(/gm)) {
    const open = code.indexOf('{', m.index), end = open < 0 ? -1 : closing(code, open) + 1;
    if (end <= 0) return code;
    out += code.slice(at, open) + rewrite(code.slice(open, end));
    at = end;
  }
  return out + code.slice(at);

  // One function body, with its brackets.
  function rewrite(whole) {
    const refused = new Set();
    for (let text = whole; ; ) {
      let loop;
      for (const m of text.matchAll(HEAD)) {
        const end = closing(text, m.index), key = `${m[1]} ${text.length - end}`;
        loop = refused.has(key) ? null : counted(m[1], text.slice(m.index + m[0].length, end));
        if (loop) {
          Object.assign(loop, { cond: m[1], start: m.index, end: end + 1, key });
          break;
        }
      }
      if (!loop) return text;
      const { name } = loop;
      let safe = false;
      try {
        // The counter of a `for` is local to it, so its last value must not be read later.
        safe = !readLater(parse(text, 1, text.length - 1), name, loop.start);
      } catch {
        return whole;
      }
      if (!safe) {
        refused.add(loop.key);
        continue;
      }
      let fresh;
      do fresh = `${name}_${made++}`;
      while (code.includes(fresh));
      const swap = (part) => part.replace(word(name), fresh);
      text = text.slice(0, loop.start) + `for(var ${fresh} : ${loop.type} = ${name}; ${swap(loop.cond)}; ${fresh} = ${swap(loop.by)})\n    {` +
        `${swap(loop.rest)}\n    }` + text.slice(loop.end);
    }
  }
}

// Slang indents its output and leaves empty lines, about a fifth of the download size. Each
// statement keeps its own line, so that compiler messages of a browser still have a useful line
// number.
export const withoutIndents = (code) => code.replace(/^[ \t]+|[ \t]+$/gm, '').replace(/(?:\r?\n){2,}/g, '\n').trimStart();
// The spaces beside brackets, commas and colons are another 6%. Spaces between operators stay, because `--` and
// `>=` are separate tokens.
export const withoutSpaces = (code) => code.replace(/ *([,;:{}]) */g, '$1').replace(/\( +/g, '(').replace(/ +\)/g, ')').replace(/([\w)\]]) = /g, '$1=');

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const file = process.argv[2], code = readFileSync(file, 'utf8'), plain = withoutSpaces(withoutIndents(plainLoops(code)));
  if (plain !== code) writeFileSync(file, plain);
}
