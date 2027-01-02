// SPDX-License-Identifier: MIT
// npx raysynapse shaders: compile the surface shaders of a game into one file that its page loads. The compiler, Slang,
// comes on first use and stays on this computer. A player only gets the finished programs.
//
// slang/ holds what this needs, put there by build.mjs: the shaders of the engine that a surface shader is compiled into,
// recipes.txt with every program that the engine asks for (see native/CMakeLists.txt), and the names of the packed ones.
import { spawn } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, renameSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { availableParallelism, homedir, tmpdir } from 'node:os';
import { basename, dirname, join, relative, resolve } from 'node:path';
import { gzipSync } from 'node:zlib';
import { Trouble } from './browser.mjs';

const kit = join(import.meta.dirname, 'slang'), most = 16;
const read = (file) => readFileSync(file, 'utf8').replaceAll('\r\n', '\n');
const hash = (...texts) => { const sum = createHash('sha256'); for (const text of texts) sum.update(text).update('\0'); return sum.digest('hex'); };
const shown = (file) => { const path = relative('.', file).replaceAll('\\', '/'); return path.startsWith('../..') ? file : path; };
const bare = (text) => text.replace(/\/\*[\s\S]*?\*\//g, ' ').replace(/\/\/.*/g, '');
const has = (text, words) => new RegExp(`(?<![A-Za-z0-9_])(?:${words})(?![A-Za-z0-9_])`).test(text);
const defines = (text, type, name) => new RegExp(`${type}\\s+${name}\\s*\\(`).test(text);

// Preserve offsets for rewriting. A comment can separate the directive and
// its operand, and double slashes inside a quoted or angle path are legal.
function references(text, definitions) {
  const code = text.replace(/"(?:\\.|[^"\\\n])*"|<[^<>\n]+>|\/\*[\s\S]*?\*\/|\/\/.*/g,
    token => token.startsWith('/') ? token.replace(/[^\n]/g, ' ') : token);
  const macros = new Map(), paths = new Set();
  for (const match of code.matchAll(/^[ \t]*#[ \t]*(?:define|undef)[ \t]+(\w+)(.*)$/gm)) {
    const [, name, value] = match, literal = value.trim().match(/^["<]([^">\n]+)[">]$/);
    const end = match.index + match[0].trimEnd().length;
    // Rewrite the definition, never replace a conditional use by a constant.
    // Leave redefinitions and computed names for the real preprocessor.
    if (definitions) definitions.set(name, (definitions.get(name) ?? 0) + 1);
    macros.set(name, literal && !macros.has(name) ? { name: literal[1], macro: name, start: end - literal[0].length, end } : undefined);
  }
  const tokens = /"(?:\\.|[^"\\\n])*"|(?:#[ \t]*(include)\b[ \t]*|\b(import|__include)\b\s*)("[^"\n]+"|<[^>\n]+>|[\w.]+|\S)/g;
  for (const match of code.matchAll(tokens)) {
    const [token, include, module, operand] = match;
    if (!operand) continue;
    const literal = /^["<]/.test(operand);
    if (include && !literal) {
      paths.add(macros.get(operand) ?? { start: match.index });
      continue;
    }
    let name = literal ? operand.slice(1, -1) : operand.replaceAll('.', '/');
    if (module && !name.endsWith('.slang')) name += '.slang';
    const end = match.index + token.length;
    paths.add({ name, module, start: end - operand.length, end });
  }
  return [...paths].sort((a, b) => a.start - b.start);
}

/** Follow known local dependencies. Let Slang handle other module lookups and computed names. */
export function gather(file) {
  const files = new Map(), queue = [resolve(file)];
  const definitions = new Map(), used = new Set();
  let strange = false, dynamic = false;
  for (const at of queue) {
    if (files.has(at)) continue;
    const text = read(at);
    files.set(at, text);
    for (const { name, module, macro } of references(text, definitions)) {
      if (!name) { dynamic = true; continue; }
      if (macro) used.add(macro);
      const near = resolve(dirname(at), name);
      if (existsSync(near)) queue.push(near);
      else if (module) dynamic = true;
      else strange = true;
    }
  }
  // A config header can override an importing file's #ifndef default.
  // Only names actually used as include paths affect the cache decision.
  for (const name of used) if (definitions.get(name) !== 1) dynamic = true;
  return { files: [...files.keys()], raw: [...files.values()].join('\n'), strange: strange || dynamic, dynamic, contents: files };
}

// Separate file boundaries and invalidate entries produced by compiling live
// paths. The engine sources and compiler recipes are already covered by id.
function sourceKey(id, { files, contents }) {
  const root = dirname(files[0]);
  return hash('surface-snapshot-3', id, ...files.flatMap(file => [near(root, file), contents.get(file)]));
}

// Every program of this shader must read the same bytes used for its key and
// capabilities, even if an editor saves and restores a file between checks.
function snapshot(folder, { files, contents, dynamic }) {
  mkdirSync(folder);
  // Slang resolves computed include names in the importing file's directory.
  // Only the preprocessor knows their dependencies, so never cache this path.
  if (dynamic) {
    writeFileSync(join(folder, 'host-material.slang'), '#include "' + files[0].replaceAll('\\', '/') + '"\n');
    return message => message;
  }
  // Keep the module basename even for two unrelated files with the same name.
  const copies = new Map(files.map((file, i) => [file, join(folder, String(i), basename(file)).replaceAll('\\', '/')]));
  for (const [file, text] of contents) {
    let output = '', start = 0;
    for (const ref of references(text)) {
      const copy = copies.get(resolve(dirname(file), ref.name));
      if (!copy) continue; // Engine include, resolved from the kit as before.
      output += text.slice(start, ref.start) + '"' + copy + '"';
      start = ref.end;
    }
    mkdirSync(dirname(copies.get(file)));
    writeFileSync(copies.get(file), output + text.slice(start));
  }
  writeFileSync(join(folder, 'host-material.slang'), '#include "' + copies.get(files[0]) + '"\n');
  return message => {
    for (const [file, copy] of copies) message = message.replaceAll(copy, () => file).replaceAll(resolve(copy), () => file);
    return message;
  };
}

/** What a shader can do, read from its text as raysynapse_stage_material of the C++ build does. */
export function abilities({ raw, strange }) {
  const text = bare(raw);
  return {
    // Whether the shader can discard pixels. Assume so when the text is not conclusive.
    discards: strange || has(text, 'discard|clip|import|__include|asm|spirv_asm'),
    behind: /(?<![A-Za-z0-9_])(?:behind|behindAlong)\s*\(/.test(text),
    vertex: defines(text, 'void', 'materialVertex'),
    lobes: /^[ \t]*\/\/[ \t]*raysynapse:[ \t]*lobes[ \t]*$/m.test(raw),
    pictures: has(text, 'hostPicture1') ? 2 : has(text, 'hostPicture0') ? 1 : 0,
  };
}
const words = ({ behind, vertex, lobes, pictures }) => [vertex && 'moves vertices, so give its material a displacement', behind && 'sees behind itself', lobes && 'keeps glass, cloth and lacquer', pictures && `reads ${pictures === 1 ? 'a picture' : 'two pictures'}`].filter(Boolean).join(', ');

/** The folder of the project around `from`: the nearest one with a package.json. */
export function projectAround(from = '.') {
  for (let at = resolve(from); ; at = dirname(at)) {
    if (existsSync(join(at, 'package.json'))) return at;
    if (dirname(at) === at) return resolve(from);
  }
}
/** Where the page finds the result: in the folder of files that a bundler serves as they are, or beside index.html. */
export const outputOf = (project) => join(project, existsSync(join(project, 'public')) || !existsSync(join(project, 'index.html')) || existsSync(join(project, 'node_modules/vite')) ? 'public' : '', 'shaders.json');

/** The surface shaders in files and folders, by name. Other .slang files there are for including. */
export function surfaces(targets) {
  const found = [], others = [], skip = new Set(['node_modules', 'dist', 'out', 'build']);
  const look = (at, asked) => {
    if (statSync(at).isDirectory()) {
      for (const entry of readdirSync(at, { withFileTypes: true }).sort((a, b) => (a.name < b.name ? -1 : 1)))
        if (!entry.name.startsWith('.') && !skip.has(entry.name) && (entry.isDirectory() || entry.name.endsWith('.slang'))) look(join(at, entry.name), false);
      return;
    }
    if (defines(bare(read(at)), 'void', 'materialSurface')) found.push(at);
    else if (asked) throw new Trouble(`${shown(at)} has no materialSurface.`, 'Add void materialSurface(MaterialInput i, inout MaterialSurface s) { … }. See npx raysynapse docs surface shader.');
    else others.push(at);
  };
  for (const target of targets) {
    if (!existsSync(target)) throw new Trouble(`${target} does not exist.`, 'Give .slang files or folders with them.');
    look(resolve(target), true);
  }
  const all = [...new Set(found)].map((file) => ({ file, name: basename(file, '.slang') }));
  for (const { file, name } of all) {
    if (!/^[a-z0-9_]{1,32}$/.test(name)) throw new Trouble(`${shown(file)} cannot name a shader.`, `Call it ${name.replace(/([a-z])([A-Z])/g, '$1_$2').toLowerCase().replace(/[^a-z0-9_]+/g, '_').slice(0, 32) || 'surface'}.slang. The name takes a to z, 0 to 9 and _, up to 32 of them.`);
    if (name === 'terrain_layers') throw new Trouble('terrain_layers is the shader of the ground.', `Give ${shown(file)} another name.`);
    const twin = all.find((other) => other.name === name && other.file !== file);
    if (twin) throw new Trouble(`${shown(file)} and ${shown(twin.file)} have the same name.`, 'Rename one of them.');
    if (!defines(bare(gather(file).raw), 'float3', 'materialColor')) throw new Trouble(`${shown(file)} has no materialColor.`, 'Add float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }');
  }
  if (all.length > most) throw new Trouble(`These are ${all.length} surface shaders. A game has at most ${most}.`, 'Merge looks that are alike and choose between them with a parameter.');
  return { all, others };
}

/** Read recipes.txt: for each mix of abilities the programs to compile and the marks to write. */
export function readRecipes(text) {
  const mixes = new Map();
  for (const line of text.split('\n').filter(Boolean)) {
    const [mix, file, source, entry, stage, options] = line.split('|');
    if (!mixes.has(mix)) mixes.set(mix, []);
    mixes.get(mix).push(entry ? { file, source, entry, stage, options: options.split(' ') } : { file, mark: source });
  }
  return mixes;
}
export const mixOf = (can) => ['discards', 'behind', 'vertex', 'lobes'].filter((name) => can[name]).join('+');

/** Compiler messages without duplicates, with the line in the file of the game. */
export function complaints(said, files) {
  const mine = new Map(files.map((file) => [file.replaceAll('\\', '/'), file])), found = [];
  for (const piece of said.split(/^(?=(?:error|warning|note)(?:\[\w+\])?:)/m)) {
    const [, title] = piece.match(/^error(?:\[\w+\])?: (.+)/) ?? [];
    if (!title) continue;
    const [, path, line, column] = piece.match(/--> (.+):(\d+):(\d+)/) ?? [], detail = piece.match(/^\s*\|\s*[\^~]+ (.+)$/m)?.[1], own = path && mine.get(path.replaceAll('\\', '/'));
    const text = `${own ? `${shown(own)}:${line}:${column}` : path ? `${path}:${line}` : 'the compiler'}: ${(detail ?? title).replace(/\.$/, '')}`;
    if (!found.some((one) => one.text === text)) found.push({ text, own: Boolean(own) });
  }
  // An error in the shader can cause more errors in the engine code after it. Report only the first.
  const own = found.filter((one) => one.own);
  return (own.length ? own : found).map(({ text }) => text);
}

const cacheFolder = () => (process.platform === 'win32' ? join(process.env.LOCALAPPDATA ?? join(homedir(), 'AppData/Local'), 'raysynapse/Cache')
  : process.platform === 'darwin' ? join(homedir(), 'Library/Caches/raysynapse') : join(process.env.XDG_CACHE_HOME || join(homedir(), '.cache'), 'raysynapse'));

let compiler;
async function slangc(log) {
  const { fetchSlang, ToolError } = await import('./slang/toolchain.mjs');
  // One download, shared by all programs that wait for it.
  compiler ??= fetchSlang(process.env, (line) => log(`${line}. This happens once and takes about 60 MB`), cacheFolder());
  try {
    return await compiler;
  } catch (error) {
    if (error instanceof ToolError) throw new Trouble(error.summary, error.hints.join(' '));
    throw error;
  }
}
const run = (file, args) => new Promise((done, failed) => {
  const child = spawn(file, args, { cwd: kit, windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
  let said = '';
  for (const stream of [child.stdout, child.stderr]) stream.on('data', (data) => { said += data; });
  child.once('error', (error) => failed(new Trouble(`The shader compiler did not start: ${error.message}`, `Remove ${dirname(dirname(file))} and run this again.`)));
  child.once('close', (code) => done({ code, said }));
});

// A damaged local entry costs one compile. Keep real filesystem failures visible.
function cachedLines(file) {
  try {
    const lines = JSON.parse(read(file));
    if (Array.isArray(lines) && lines.length && lines.every(line => typeof line === 'string')) return lines;
  } catch (error) {
    if (error.code !== 'ENOENT' && !(error instanceof SyntaxError)) throw error;
  }
}

/** Compile surface shaders and pack them. Programs that did not change come from `node_modules/.cache`. */
export async function compile(all, { log = () => {}, project = projectAround() } = {}) {
  if (!existsSync(join(kit, 'recipes.txt'))) throw new Trouble('This copy of raysynapse has no shader sources.', 'Install the package from npm, or build it with make npm.');
  const [{ plainLoops, withoutIndents }, packer] = await Promise.all([import('./slang/plain-loops.mjs'), import('./slang/pack-shaders.mjs')]);
  const { id, version } = JSON.parse(read(join(kit, 'about.json'))), mixes = readRecipes(read(join(kit, 'recipes.txt')));
  const cache = existsSync(join(project, 'node_modules')) ? join(project, 'node_modules/.cache/raysynapse/shaders') : null, work = mkdtempSync(join(tmpdir(), 'raysynapse-shaders-'));
  try {
    const jobs = [], shaders = all.map(({ name, file }, i) => {
      const source = gather(file), can = abilities(source), folder = join(work, String(i)), key = sourceKey(id, source);
      if (source.dynamic) log(shown(file) + ' needs Slang to resolve a dependency. Compiling from disk without a cache. Rerun after changing that dependency.');
      if (can.pictures && can.lobes) throw new Trouble(`${shown(file)} reads a picture and keeps lobes.`, 'A shader can do one of the two. Remove the line // raysynapse: lobes, or give the material textures of its own.');
      const programs = mixes.get(mixOf(can)).map(({ file: program, mark, ...recipe }) => ({ name: program.replace('material-own-', `material-${name}-`), lines: mark && [mark], ...recipe }));
      if (can.pictures) programs.push({ name: `material-${name}-pictures.txt`, lines: [String(can.pictures)] });
      const own = programs.filter(({ lines }) => !lines);
      own.forEach((job, n) => {
        const kept = cache && !source.dynamic && join(cache, `${hash(key, job.source, job.entry, job.stage, ...job.options).slice(0, 40)}.json`);
        Object.assign(job, { folder, out: join(folder, `${n}.wgsl`), shader: i, kept });
      });
      // Compile the camera program first: it contains all of the surface code, so errors show before the others start.
      own.sort((a, b) => Number(b.entry === 'psScene') - Number(a.entry === 'psScene'));
      jobs.push(own);
      return { name, file, can, key, programs, source };
    });
    const wrong = new Map(), fresh = [];
    const make = async (job) => {
      const cached = job.kept && cachedLines(job.kept);
      if (cached) { job.lines = cached; return; }
      if (wrong.has(job.shader)) return;
      const shader = shaders[job.shader];
      shader.restorePaths ??= snapshot(job.folder, shader.source);
      const { code, said } = await run(await slangc(log), [job.source, '-stage', job.stage, '-entry', job.entry, '-I', '.', ...job.options.map((option) => (option === '<own>' ? job.folder : option)), '-o', job.out]);
      if (code !== 0 || !existsSync(job.out)) {
        const message = shader.restorePaths(said);
        wrong.set(job.shader, complaints(message, shader.source.files).slice(0, 8).join('\n') || message.trim().slice(0, 2000) || `the compiler stopped with ${code}`);
        return;
      }
      [, job.lines] = packer.cutProgram(job.name, withoutIndents(plainLoops(read(job.out))));
      if (job.kept) fresh.push(job);
    };
    const queue = [...jobs.map(([first]) => first), ...jobs.flatMap(([, ...rest]) => rest)];
    await Promise.all(Array.from({ length: Math.min(availableParallelism(), queue.length) }, async () => { for (let job; (job = queue.shift()); ) await make(job); }));

    // Keep successful work for retries, but publish only a complete pack
    // matching the current sources. Never cache a shader that moved.
    const changed = shaders.map(({ file, key }) => !existsSync(file) || sourceKey(id, gather(file)) !== key);
    const stable = fresh.filter(job => !changed[job.shader]);
    if (stable.length) mkdirSync(cache, { recursive: true });
    for (const { kept, lines } of stable) {
      writeFileSync(`${kept}.${process.pid}`, JSON.stringify(lines));
      renameSync(`${kept}.${process.pid}`, kept);
    }
    const moved = changed.indexOf(true);
    if (moved !== -1) throw new Trouble(`${shown(shaders[moved].file)} or an include changed during compilation.`, 'Finish saving and run npx raysynapse shaders again.');
    if (wrong.size) throw new Trouble(`${wrong.size === 1 ? 'A shader does' : `${wrong.size} shaders do`} not compile.\n${[...wrong.values()].join('\n')}`, 'Correct the lines above. npx raysynapse docs surface shader lists what a shader can read and change.');
    const programs = shaders.flatMap((shader) => shader.programs.map(({ name, lines }) => [name, lines]));
    const names = packer.shortNames([[...new Set(programs.flatMap(([, lines]) => lines))].join('\n')], new Map(Object.entries(JSON.parse(read(join(kit, 'names.json')))))), base = packer.linesOf(JSON.parse(read(join(kit, '../../dist/shaders/base.json'))));
    const packed = packer.packPrograms(programs, base, names);
    return { made: 'npx raysynapse shaders', version, id, shaders: shaders.map(({ name, file, can, key }) => ({ name, file: near(project, file), key, behind: can.behind, lobes: can.lobes, vertex: can.vertex, pictures: can.pictures })), ...packed };
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
}

const near = (project, file) => relative(project, file).replaceAll('\\', '/') || '.';
/** Write the file for the page. `from` tells `refresh` where the shaders came from. */
const save = (out, pack, project, from) => { mkdirSync(dirname(out), { recursive: true }); writeFileSync(out, JSON.stringify({ ...pack, from: from.map((path) => near(project, resolve(path))) })); };
const summary = (pack, out) => `${pack.shaders.length === 1 ? '1 surface shader' : `${pack.shaders.length} surface shaders`} in ${shown(out)}, ${Math.round(gzipSync(JSON.stringify(pack)).length / 1000)} kB for the player\n${pack.shaders.map((shader) => `  ${shader.name}${words(shader) && `: ${words(shader)}`}`).join('\n')}`;

/** Compile again what changed since shaders.json was made. For `shot`, so that a picture never shows an old shader. */
export async function refresh(project, log) {
  const out = outputOf(project);
  if (!existsSync(out)) return null;
  let before;
  try { before = JSON.parse(read(out)); } catch { return null; }
  if (!Array.isArray(before.from) || !Array.isArray(before.shaders)) return null; // Not made by this command.
  const { id } = JSON.parse(read(join(kit, 'about.json'))), from = before.from.map((path) => resolve(project, path)).filter((path) => existsSync(path)), { all } = surfaces(from);
  const unchanged = ({ name, file }) => {
    const source = gather(file);
    return !source.dynamic && before.shaders.some(one => one.name === name && one.key === sourceKey(id, source));
  };
  if (!all.length || (before.id === id && all.length === before.shaders.length && all.every(unchanged))) return null;
  const pack = await compile(all, { log, project });
  save(out, pack, project, from);
  return summary(pack, out);
}

export async function shaders(targets, { out, watch = false, json = false } = {}) {
  const project = projectAround(), src = join(project, 'src'), from = targets.length ? targets : [existsSync(src) ? src : project], file = out ? resolve(out) : outputOf(project), log = json ? () => {} : console.error;
  const once = async () => {
    const { all, others } = surfaces(from);
    if (!all.length) throw new Trouble(`No surface shader is in ${from.map(shown).map((path) => path || '.').join(', ')}.`, `Write one as src/shaders/name.slang with the functions materialSurface and materialColor.${others.length ? ` ${shown(others[0])} has no materialSurface.` : ''} See npx raysynapse docs surface shader.`);
    const first = !existsSync(file), pack = await compile(all, { log, project });
    save(file, pack, project, from);
    const use = `Use ${pack.shaders.length === 1 ? 'it' : 'them'}:\n  createRenderer({ canvas, shaders: './${basename(file)}' })\n  material: { shader: '${pack.shaders[0].name}', parameters: [1, 0, 0, 0] }`;
    return { files: all.flatMap((one) => gather(one.file).files), pack, text: summary(pack, file) + (first ? `\n${use}` : '') };
  };
  const answer = ({ pack, text }) => ({ ok: true, text, data: { ok: true, file, bytes: gzipSync(JSON.stringify(pack)).length, shaders: pack.shaders } });
  if (!watch) return answer(await once());
  // Look at the times of the files, which works on every system and disk.
  for (let last = ''; ; await new Promise((done) => setTimeout(done, 300))) {
    let stamp = '';
    try { stamp = surfaces(from).all.flatMap((one) => gather(one.file).files).map((at) => `${at} ${statSync(at).mtimeMs}`).join('\n'); } catch (error) { stamp = error.message; }
    if (stamp === last) continue;
    last = stamp;
    try { console.log((await once()).text + '\nLoad the page again to see it.'); } catch (error) { if (!(error instanceof Trouble)) throw error; console.error(`FAILED: ${error.message}\nTo fix it: ${error.fix}`); }
  }
}
