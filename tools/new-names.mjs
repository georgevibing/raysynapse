// SPDX-License-Identifier: MIT
// Changes the names of a game from `engine` to `raysynapse`, the name of the library since January 2027.
//   node tools/new-names.mjs <game folder> [--dry-run]
// It changes only names that this checkout has. Files, targets and namespaces that the game has itself stay, and it
// prints the lines that it cannot tell apart. See docs/releases.md.
import { execFileSync } from 'node:child_process';
import { existsSync, readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { basename, dirname, join, posix, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const library = join(dirname(fileURLToPath(import.meta.url)), '..', 'raysynapse');
const isCMake = (file) => /\.cmake(?:\.in)?$|^CMakeLists\.txt$/.test(basename(file));
const isCode = (file) => /\.(?:c|cc|cpp|cppm|cxx|h|hh|hpp|hxx|inl|inc|ixx|m|mm|slang|hlsl)$/.test(file);
const builds = /^(?:\.vs|out|dist|build|cmake-build-.*)$/;
// A name can follow a line break inside a string.
const start = String.raw`(?:(?<![A-Za-z0-9])|(?<=\\[nrt]))`;

// The names that the library has.
function known() {
  const names = { spaces: new Set(), targets: new Set(), words: new Set() };
  for (const path of readdirSync(library, { recursive: true })) {
    if (!isCMake(path) && !isCode(path) && !/\.(?:mjs|md)$/.test(path) || /(?:^|[\\/])(?:tests|third-party|recast)[\\/]/.test(path)) continue;
    const text = readFileSync(join(library, path), 'utf8');
    for (const [, name] of text.matchAll(/\bnamespace raysynapse::(\w+)/g)) names.spaces.add(name);
    for (const [, name] of text.matchAll(/add_library\(RaySynapse::([\w-]+) ALIAS/g)) names.targets.add(name);
    for (const [name] of text.matchAll(/\b(?:RAYSYNAPSE_[A-Z0-9_]+|raysynapse[_-][a-z][\w-]*)/g)) names.words.add(name);
  }
  return names;
}

// The files of the game: what Git lists, or every folder that is not a build.
function list(folder) {
  const unread = [];
  let files = [];
  try { files = execFileSync('git', ['ls-files', '-z', '--cached', '--others', '--exclude-standard'], { cwd: folder, encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'], maxBuffer: 1 << 28 }).split('\0').filter(Boolean); } catch { /* No Git. */ }
  const walk = (at) => {
    for (const entry of readdirSync(join(folder, at), { withFileTypes: true })) {
      const path = posix.join(at, entry.name);
      if (entry.isFile()) files.push(path);
      else if (!entry.isDirectory() || /^(?:\.git|\.raysynapse|node_modules)$/.test(entry.name)) continue;
      else if (builds.test(entry.name)) unread.push(`${path}/: a build folder`);
      else walk(path);
    }
  };
  if (!files.length) walk('');
  files = [...new Set(files)].filter((file) => !/(?:^|\/)(?:\.raysynapse|node_modules)\//.test(file) && existsSync(join(folder, file)));
  // A copy of the library inside the game, a whole checkout or its folder alone. Its next version has the new names.
  const copies = [];
  for (const file of files) {
    if (!file.endsWith('cmake/RaySynapseConfig.cmake.in')) continue;
    const at = file.slice(0, -'cmake/RaySynapseConfig.cmake.in'.length), above = at.replace(/[^/]+\/$/, '');
    copies.push(above && files.includes(above + 'packaging/conan/conanfile.py') ? above : at);
  }
  files = files.filter((file) => {
    if (copies.some((copy) => copy && file.startsWith(copy))) return false;
    if (!statSync(join(folder, file)).isDirectory()) return true;
    if (!['raysynapse', 'engine', '.'].some((name) => existsSync(join(folder, file, name, 'cmake/RaySynapseConfig.cmake.in')))) unread.push(`${file}: a repository of its own`);
    return false;
  });
  return { files, copies, unread };
}

// What the game has itself: paths below a folder engine/, targets and functions of CMake, and namespaces.
function mine(files, texts, names) {
  const own = { paths: new Set(), names: new Set(), spaces: new Set(), space: false };
  for (const file of files) for (const { index } of file.matchAll(/(?<=^|\/)engine\//g))
    for (let path = file.slice(index + 7); ; path = posix.dirname(path)) { own.paths.add(path); if (path === '.') break; }
  for (const [file, text] of texts) {
    if (isCMake(file)) for (const [, name] of text.matchAll(/\b(?:add_library|add_executable|add_custom_target|function|macro)\(\s*"?(engine[\w:-]+)/gi)) own.names.add(name);
    if (!isCode(file)) continue;
    // A game that only adds to a namespace of the library has none of its own.
    const spaces = [...text.matchAll(/(?<!using\s+)\bnamespace engine\s*(?:::\s*(\w+)[\w:\s]*)?[{=]/g)].map(([, inner]) => inner);
    if (!spaces.length) continue;
    if (spaces.some((inner) => !names.spaces.has(inner))) own.space = true;
    for (const inner of spaces) if (inner) own.spaces.add(inner);
    if (spaces.includes(undefined)) for (const [, inner] of text.matchAll(/\bnamespace (\w+)\s*(?:::[\w:\s]*)?\{/g)) own.spaces.add(inner);
  }
  if (!own.space) own.spaces.clear();
  return own;
}

// Calls each(kind, name, whole match) for every name of the library in the text and puts its answer in that place.
function visit(text, file, names, each) {
  const has = (path) => existsSync(join(library, path)), space = [...names.spaces].join('|');
  text = text.replace(new RegExp(String.raw`(\$\{RAYSYNAPSE_\w+\}/)?(?:(?<![\w-])|(?<=\\[nrt]))engine/([\w./-]*[\w-])(?=(.)?)`, 'g'), (all, root, path, after) => {
    const found = after === '*' || after === '$' ? posix.dirname(path) : path;
    return has(found) ? each(root ? 'library' : 'path', found, all, all.replace('engine/', 'raysynapse/')) : all;
  });
  // `engine::render` is a target in CMake and in a text, and a namespace in code.
  if (!isCode(file)) text = text.replace(new RegExp(String.raw`(?<!namespace\s+(?:\w+\s*=\s*)?)${start}engine::(${[...names.targets].join('|')})(?![\w-]|::)`, 'g'), (all, name) => each('name', all, all, 'RaySynapse::' + name));
  return text.replace(new RegExp(String.raw`${start}engine::(${space})\b`, 'g'), (all, name) => each('space', name, all, 'raysynapse::' + name))
    .replace(new RegExp(String.raw`(?:${start}|(?<=(?<![A-Za-z0-9])D))ENGINE_([A-Z0-9_]+)`, 'g'), (all, name) => names.words.has('RAYSYNAPSE_' + name) ? each('library', all, all, 'RAYSYNAPSE_' + name) : all)
    .replace(new RegExp(String.raw`${start}engine([_-][a-z][\w-]*)`, 'g'), (all, name) => names.words.has('raysynapse' + name) ? each('name', all, all, 'raysynapse' + name) : all);
}

const isMine = (own, kind, name) => kind === 'path' ? own.paths.has(name) : kind === 'space' ? own.spaces.has(name) : kind === 'name' && own.names.has(name);

function rename(text, file, names, own, isFolder) {
  text = visit(text, file, names, (kind, name, all, next) => isMine(own, kind, name) ? all : next)
    .replace(/(SOURCE_SUBDIR\s+"?|\$\{RAYSYNAPSE_\w+\}\/)engine\b/g, '$1raysynapse');
  if (!own.space) text = text.replace(/((?:using )?namespace (?:\w+\s*=\s*)?)engine(?=\s*[;{])/g, '$1raysynapse');
  // The folder itself, where a build adds it.
  if (isCMake(file)) text = text.replace(/(add_subdirectory\(\s*"?(?:[^()"]*[/}])?)engine("?(?:\s+"?[^()"]*?"?)?\s*\))/g, (all, before, after) => {
    const path = /add_subdirectory\(\s*"?([^"\s)]*)/.exec(all)[1];
    return isFolder(posix.join(posix.dirname(file), path)) ? all : before + 'raysynapse' + after;
  }).replace(/(?<=[}\w]\/)engine(?="\s+engine\))/g, 'raysynapse').replace(/(add_subdirectory\([^()]*\braysynapse"?\s+)engine\)/g, '$1raysynapse)');
  return text;
}

export function convert(folder, { dry = false } = {}) {
  const names = known(), { files, copies, unread } = list(folder), texts = new Map();
  for (const file of files) {
    const path = join(folder, file);
    // No source is larger. A zero byte is a model, a picture or a sound, unless the file starts with the mark of UTF-16.
    if (statSync(path).size > 1 << 23) continue;
    const bytes = readFileSync(path), wide = bytes[0] + bytes[1] === 0xff + 0xfe;
    if (!wide && bytes.subarray(0, 8000).includes(0)) continue;
    const text = bytes.toString('utf8');
    if (Buffer.from(text).equals(bytes)) texts.set(file, text);
    else if (wide || /engine/i.test(text)) unread.push(`${file}: not UTF-8`);
  }
  const own = mine(files, texts, names), isCopy = (path) => copies.some((copy) => copy === path + '/');
  const isFolder = (path) => !path.includes('$') && !isCopy(path) && existsSync(join(folder, path, 'CMakeLists.txt'));
  const changed = [], look = { both: [], unknown: [], version: [], folder: [] };
  for (const [file, before] of texts) {
    const after = rename(before, file, names, own, isFolder);
    if (after !== before) { changed.push(file); if (!dry) writeFileSync(join(folder, file), after); }
    const was = before.split('\n'), version = /\bFetchContent_Declare\([^()]*SOURCE_SUBDIR\s+"?engine\b[^()]*\)/.exec(before)?.[0];
    after.split('\n').forEach((line, i) => {
      const add = (kind) => look[kind].push(`${file}:${i + 1}: ${line.trim().slice(0, 140)}`);
      let both = own.space && /\busing namespace engine\s*;|\bnamespace \w+\s*=\s*engine\s*;/.test(line);
      const rest = visit(line, file, names, (kind, name) => { if (isMine(own, kind, name)) both = true; return ''; })
        .replace(/(?<![\w-])engine\/([\w./-]*[\w-])/g, (all, path) => own.paths.has(path) ? '' : all).replace(/(?<![A-Za-z0-9])engine[\w:-]+/g, (all) => own.names.has(all) ? '' : all);
      if (both) add('both');
      else if (/\badd_subdirectory\([^()]*\sengine"?\s*(?:EXCLUDE_FROM_ALL\s*)?\)/.test(line)) add('folder');
      else if ((own.space ? /(?<![\w-])engine\// : /(?<![\w-])engine(?:::|\/|[_-][a-z])|[}\w]\/engine["')]|(?:join|resolve)\([^()]*["']engine["']|\bnamespace engine\b|\bENGINE_/).test(rest)) add('unknown');
      if (version?.includes(was[i].trim()) && /\b(?:GIT_TAG|URL)\s/.test(was[i])) add('version');
    });
  }
  return { changed, look, unread, copies: copies.filter((copy) => /(?:^|\/)engine\/$/.test(copy)), own: own.space };
}

const sections = {
  both: 'Your game has these names too, so they stay. Where you mean the library, write the new name',
  unknown: 'The library does not have these names',
  version: 'Name a version here that has the new names',
  folder: 'The folder in your build stays `engine`. That works',
};
if (process.argv[1] && resolve(process.argv[1]) === resolve(fileURLToPath(import.meta.url))) {
  const [folder, ...more] = process.argv.slice(2).filter((a) => a !== '--dry-run');
  if (!folder || more.length || folder.startsWith('-') || !existsSync(folder)) { console.error('Usage: node tools/new-names.mjs <game folder> [--dry-run]'); process.exit(2); }
  const dry = process.argv.includes('--dry-run'), { changed, look, unread, copies, own } = convert(resolve(folder), { dry });
  const print = (title, lines) => { if (lines.length) console.log(`\n${title} (${lines.length}):\n  ${lines.slice(0, 40).join('\n  ')}${lines.length > 40 ? '\n  and more' : ''}`); };
  console.log(changed.length ? `${dry ? 'Would change' : 'Changed'} ${changed.length} files:\n  ${changed.join('\n  ')}` : 'No file has the earlier names.');
  print('Not read', unread);
  print('Copies of the library with the earlier name. Put the folder raysynapse of the new version in their place', copies);
  if (own) console.log('\nYour game has a namespace `engine`, so `namespace engine` stays everywhere. Where it means the library, the compiler tells you.');
  for (const [kind, title] of Object.entries(sections)) print(title, look[kind]);
}
