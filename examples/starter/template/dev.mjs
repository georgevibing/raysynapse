// Build, play and package this game. Run ./dev help for the commands.
//
// raysynapse.json names the exact RaySynapse revision this game is built with. This file
// downloads that revision once into .raysynapse/ and hands over to its tools. Change the
// revision only with ./dev upgrade. It needs Node.js 24, and git or a GitHub address.
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { cpSync, existsSync, mkdirSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, relative, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const project = import.meta.dirname;
const cache = join(project, '.raysynapse');
const entry = 'examples/starter/run.mjs';

const MANAGED_START = '<!-- raysynapse:managed:start -->';
const MANAGED_END = '<!-- raysynapse:managed:end -->';

class Stop extends Error {
  constructor(code, message, fix) {
    super(fix ? `${message}\n  ${fix}` : message);
    this.code = code;
    this.summary = message;
    this.fix = fix;
  }
}
const stop = (code, message, ...hints) => {
  throw new Stop(code, message, hints.filter(Boolean).join(' ') || undefined);
};

function read(name) {
  let text;
  try {
    text = readFileSync(join(project, name), 'utf8');
  } catch {
    return null;
  }
  try {
    return JSON.parse(text);
  } catch (error) {
    stop('RS-SETUP-CONFIG', `${name} is not valid JSON. ${error.message}`, `Fix the JSON syntax in ${name}.`);
  }
}

const git = (args, options = {}) => spawnSync('git', args, { encoding: 'utf8', windowsHide: true, ...options });
const haveGit = () => git(['--version']).status === 0;
const full = (text) => /^[0-9a-f]{40}$/.test(text ?? '');
const folderOf = (revision) => join(cache, 'renderer-' + revision.slice(0, 12));
// A relative repository is a folder beside this project. Anything else is an address.
const address = (repository) => (/^[a-z+]+:\/\/|^[^/\\]+@/i.test(repository) ? repository : resolve(project, repository));
const github = (repository) => /^https:\/\/github\.com\/([\w.-]+)\/([\w.-]+?)(?:\.git)?\/?$/.exec(repository);
const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');

// Fetch one exact commit. git checks every byte against the commit name.
async function restore({ repository, revision }, log = console.log) {
  if (!full(revision)) stop('RS-SETUP-PIN-INVALID', 'raysynapse.json needs "renderer.revision" as a full 40-character commit.', 'Set one with ./dev upgrade');
  const folder = folderOf(revision), marker = join(folder, '.revision');
  if (existsSync(marker) && readFileSync(marker, 'utf8').trim() === revision) return folder;
  log(`Restoring RaySynapse ${revision.slice(0, 12)} from ${repository}`);
  const partial = folder + '.partial';
  rmSync(partial, { recursive: true, force: true });
  mkdirSync(partial, { recursive: true });
  const from = address(repository);
  if (haveGit()) {
    const run = (...args) => git(['-C', partial, '-c', 'core.autocrlf=false', '-c', 'advice.detachedHead=false', ...args]);
    const steps = [['init', '-q'], ['fetch', '-q', '--depth', '1', from, revision], ['checkout', '-q', 'FETCH_HEAD']];
    for (const step of steps) {
      const result = run(...step);
      if (result.status !== 0)
        stop('RS-SETUP-PIN-FETCH', `The renderer revision ${revision} could not be fetched from ${repository}.`,
          (result.stderr || '').trim().split('\n').pop(),
          'Check the connection, the address and that the commit was pushed.');
    }
    if (run('rev-parse', 'HEAD').stdout.trim() !== revision)
      stop('RS-SETUP-PIN-FETCH', 'The fetched renderer does not match the pinned revision. It was not used.');
    rmSync(join(partial, '.git'), { recursive: true, force: true });
  } else {
    const match = github(repository);
    if (!match) stop('RS-SETUP-GIT', 'git was not found.', 'Install git from https://git-scm.com/ and run this again.');
    const url = `https://codeload.github.com/${match[1]}/${match[2]}/tar.gz/${revision}`;
    const reply = await fetch(url).catch((error) => stop('RS-SETUP-PIN-FETCH', `The renderer could not be downloaded. ${error.cause?.code ?? error.message}`, url));
    if (!reply.ok) stop('RS-SETUP-PIN-FETCH', `The renderer could not be downloaded, HTTP ${reply.status}.`, url);
    const archive = join(cache, revision + '.tar.gz');
    writeFileSync(archive, Buffer.from(await reply.arrayBuffer()));
    const tar = process.platform === 'win32' ? join(process.env.SystemRoot ?? 'C:\\Windows', 'System32/tar.exe') : 'tar';
    const unpacked = spawnSync(tar, ['-xzf', archive, '--strip-components=1', '-C', partial], { stdio: 'ignore', windowsHide: true });
    rmSync(archive, { force: true });
    if (unpacked.status !== 0) stop('RS-SETUP-PIN-FETCH', 'The renderer archive could not be unpacked.', 'Install git from https://git-scm.com/ and run this again.');
  }
  if (!existsSync(join(partial, entry))) stop('RS-SETUP-PIN-FETCH', `Revision ${revision} has no ${entry}.`, 'Choose a newer revision with ./dev upgrade');
  writeFileSync(join(partial, '.revision'), revision + '\n');
  rmSync(folder, { recursive: true, force: true });
  renameSync(partial, folder);
  return folder;
}

// Read previous template files either from the cached renderer folder or from git at the old commit.
function previousTemplateSource(old, repository) {
  const cached = full(old) && folderOf(old);
  if (cached && existsSync(join(cached, 'examples/starter/template'))) {
    const base = join(cached, 'examples/starter/template');
    return {
      read(name) {
        const file = join(base, name);
        return existsSync(file) ? readFileSync(file) : null;
      },
      list() {
        const out = new Map();
        for (const item of readdirSync(base, { recursive: true, withFileTypes: true }))
          if (item.isFile()) {
            const file = join(item.parentPath, item.name);
            out.set(relative(base, file).replaceAll('\\', '/'), sha256(readFileSync(file)));
          }
        return out;
      },
    };
  }
  if (!full(old) || !haveGit()) return null;
  const local = read('raysynapse.local.json')?.renderer;
  const candidates = [local ? resolve(project, local) : null, address(repository)];
  const gitRepo = candidates.find((dir) => dir && existsSync(join(dir, '.git')) && git(['-C', dir, 'cat-file', '-e', `${old}^{commit}`]).status === 0);
  if (!gitRepo) return null;
  const readGit = (name) => {
    const res = spawnSync('git', ['-C', gitRepo, 'show', `${old}:examples/starter/template/${name}`], { windowsHide: true, maxBuffer: 16 * 1024 * 1024 });
    return res.status === 0 ? res.stdout : null;
  };
  return {
    read: readGit,
    list() {
      const out = new Map();
      const listed = git(['-C', gitRepo, 'ls-tree', '-r', '--name-only', old, 'examples/starter/template']);
      if (listed.status !== 0) return out;
      for (const line of listed.stdout.split(/\r?\n/).filter(Boolean)) {
        const rel = line.replace(/^examples\/starter\/template\//, '');
        const bytes = readGit(rel);
        if (bytes) out.set(rel, sha256(bytes));
      }
      return out;
    },
  };
}

// Template files that differ between two renderer revisions, for the upgrade report.
function templateChanges(prevSource, after) {
  if (!prevSource) return [];
  const base = join(after, 'examples/starter/template'), now = new Map();
  if (existsSync(base)) {
    for (const item of readdirSync(base, { recursive: true, withFileTypes: true }))
      if (item.isFile()) {
        const file = join(item.parentPath, item.name);
        now.set(relative(base, file).replaceAll('\\', '/'), sha256(readFileSync(file)));
      }
  }
  const old = prevSource.list();
  return [...new Set([...old.keys(), ...now.keys()])].sort().filter((name) => old.get(name) !== now.get(name))
    .map((name) => ({
      status: !old.has(name) ? 'new' : !now.has(name) ? 'removed' : 'changed',
      file: /^git(?:ignore|attributes)$/.test(name) ? '.' + name : name,
    }));
}

// Safely update managed agent/schema files without clobbering developer additions:
// - AGENTS.md: replace only between raysynapse:managed:start and raysynapse:managed:end.
// - CLAUDE.md and game.schema.json: replace only when absent or unmodified from the previous template.
function updateAgentFiles(prevSource, nextRoot) {
  const results = [];
  const nextBase = join(nextRoot, 'examples/starter/template');
  const sameText = (a, b) => a.equals(b) || a.toString('utf8').replaceAll('\r\n', '\n') === b.toString('utf8').replaceAll('\r\n', '\n');

  const nextAgentsPath = join(nextBase, 'AGENTS.md');
  if (existsSync(nextAgentsPath)) {
    const nextText = readFileSync(nextAgentsPath, 'utf8');
    const localPath = join(project, 'AGENTS.md');
    if (!existsSync(localPath)) {
      writeFileSync(localPath, nextText);
      results.push({ file: 'AGENTS.md', status: 'new', updated: true });
    } else {
      const localText = readFileSync(localPath, 'utf8');
      const ls = localText.indexOf(MANAGED_START), le = localText.indexOf(MANAGED_END);
      const ns = nextText.indexOf(MANAGED_START), ne = nextText.indexOf(MANAGED_END);
      if (ls >= 0 && le > ls && ns >= 0 && ne > ns) {
        const nextBlock = nextText.slice(ns, ne + MANAGED_END.length);
        const curBlock = localText.slice(ls, le + MANAGED_END.length);
        if (nextBlock !== curBlock) {
          writeFileSync(localPath, localText.slice(0, ls) + nextBlock + localText.slice(le + MANAGED_END.length));
          results.push({ file: 'AGENTS.md', status: 'changed', updated: true });
        }
      } else if (localText !== nextText) {
        results.push({ file: 'AGENTS.md', status: 'changed', updated: false });
      }
    }
  }

  for (const name of ['CLAUDE.md', 'game.schema.json']) {
    const nextFile = join(nextBase, name);
    if (!existsSync(nextFile)) continue;
    const nextBytes = readFileSync(nextFile);
    const localFile = join(project, name);
    if (!existsSync(localFile)) {
      writeFileSync(localFile, nextBytes);
      results.push({ file: name, status: 'new', updated: true });
      continue;
    }
    const localBytes = readFileSync(localFile);
    if (sameText(localBytes, nextBytes)) continue;
    const prevBytes = prevSource?.read(name);
    const unmodified = Boolean(prevBytes && sameText(localBytes, prevBytes));
    if (unmodified) {
      writeFileSync(localFile, nextBytes);
      results.push({ file: name, status: 'changed', updated: true });
    } else {
      results.push({ file: name, status: 'changed', updated: false });
    }
  }

  // Keep the offline API digest and recipes in .raysynapse/ aligned with the upgraded revision.
  for (const [srcRel, dstRel] of [['docs/api', '.raysynapse/api'], ['docs/recipes', '.raysynapse/recipes']]) {
    const src = join(nextRoot, srcRel);
    if (!existsSync(src)) continue;
    const dst = join(project, dstRel);
    const existed = existsSync(dst);
    rmSync(dst, { recursive: true, force: true });
    mkdirSync(dst, { recursive: true });
    cpSync(src, dst, { recursive: true });
    results.push({ file: dstRel, status: existed ? 'changed' : 'new', updated: true });
  }
  return results;
}

function findOfflineDocs(settings, pinned) {
  const local = pinned ? null : read('raysynapse.local.json')?.renderer;
  const cachedRenderer = full(settings.renderer?.revision) ? folderOf(settings.renderer.revision) : null;
  // When linked to a local checkout via raysynapse.local.json, prefer its live docs/api
  // and docs/recipes so renderer edits never serve a stale copy from .raysynapse/.
  const roots = [
    ...(local ? [[join(resolve(project, local), 'docs/api'), join(resolve(project, local), 'docs/recipes')]] : []),
    [join(cache, 'api'), join(cache, 'recipes')],
    ...(cachedRenderer ? [[join(cachedRenderer, 'docs/api'), join(cachedRenderer, 'docs/recipes')]] : []),
  ];
  const apiDir = roots.map(([a]) => a).find((dir) => existsSync(join(dir, 'index.md'))) ?? null;
  const recipesDir = roots.map(([, r]) => r).find((dir) => existsSync(join(dir, 'index.md'))) ?? null;
  return { apiDir, recipesDir };
}

const DOCS_USAGE = `Usage: ./dev docs [topic] [--json] [--help]

  ./dev docs                  Print the API digest module table and recipe index
  ./dev docs <module>         Print one API module digest (e.g. stage, pipeline, host)
  ./dev docs <recipe>         Print one compiled starter recipe (e.g. animation-graph)
  ./dev docs <symbol>         Look up a C++ type, function or qualified member (e.g. Pipeline::draw, Stage::spawn)
  --json                      Print structured JSON on stdout
  --help, -h                  Print this help message`;

const CLI_COMMAND_WORDS = new Set(['run', 'build', 'check', 'shot', 'compare', 'package', 'serve', 'upgrade', 'doctor', 'docs', 'list', 'help', 'new']);

// Read canonical module order from api/index.md (with starter core modules prioritized).
function moduleOrderFromIndex(apiDir, modules) {
  const order = [];
  if (apiDir && existsSync(join(apiDir, 'index.md'))) {
    const idxText = readFileSync(join(apiDir, 'index.md'), 'utf8');
    for (const m of idxText.matchAll(/\|\s*\[([a-z0-9_-]+)\]\(\1\.md\)/gi)) {
      if (modules.includes(m[1]) && !order.includes(m[1])) order.push(m[1]);
    }
  }
  for (const m of modules) if (!order.includes(m)) order.push(m);
  return order;
}

// Extract the declared C++ identifier from a digest line (ignoring comments after '—' and parameter names).
function digestDecls(line) { // One line can name several handles.
  const several = /^\s*-\s+`using\s+([\w:]+(?:,\s*[\w:]+)*)\s*=/.exec(line);
  if (several) return several[1].split(/,\s*/).map((name) => ({ kind: 'alias', name: name.split('::').pop(), qualified: name }));
  const one = extractDigestDeclName(line);
  return one ? [one] : [];
}
function extractDigestDeclName(line) {
  const hm = /^###\s+`([^`]+)`/.exec(line);
  if (hm) {
    const full = hm[1].trim();
    return { kind: 'type', name: full.split('::').pop(), qualified: full };
  }
  const bm = /^\s*-\s+(?:\*\*)?`([^`]+)`/.exec(line);
  if (!bm) return null;
  let sig = bm[1].trim();
  const enumM = /^enum(?:\s+(?:class|struct))?\s+([A-Za-z_][\w:]*)/.exec(sig);
  if (enumM) return { kind: 'enum', name: enumM[1].split('::').pop(), qualified: enumM[1] };
  const structM = /^(?:template\s*<[^>]*>\s+)?(?:struct|class)\s+([A-Za-z_]\w*)/.exec(sig);
  if (structM) return { kind: 'type', name: structM[1], qualified: structM[1] };
  // Strip leading template<...> / requires(...)
  if (sig.startsWith('template')) {
    let d = 0;
    const lt = sig.indexOf('<');
    if (lt >= 0) {
      for (let i = lt; i < sig.length; ++i) {
        if (sig[i] === '<') ++d;
        else if (sig[i] === '>') { --d; if (d === 0) { sig = sig.slice(i + 1).trim(); break; } }
      }
    }
  }
  if (/^requires\b/.test(sig)) {
    sig = sig.replace(/^requires\s*\([^)]*\)\s*/, '').trim();
  }
  const paren = sig.indexOf('(');
  const eq = sig.indexOf('=');
  const brace = sig.indexOf('{');
  if (paren > 0 && (eq < 0 || paren < eq) && (brace < 0 || paren < brace)) {
    const head = sig.slice(0, paren).trim();
    const fn = /([~A-Za-z_][\w:]*)$/.exec(head);
    if (fn) return { kind: 'func', name: fn[1].split('::').pop(), qualified: fn[1] };
  }
  const beforeInit = sig.split(/[={[]/)[0].trim();
  const id = /([A-Za-z_][\w:]*)$/.exec(beforeInit);
  return id ? { kind: 'var', name: id[1].split('::').pop(), qualified: id[1] } : null;
}

// Symbols directly invoked by the starter template get top priority on ambiguous bare names.
const STARTER_CALLED = new Set([
  'raysynapse::gpu::Pipeline::draw',
  'raysynapse::gpu::Pipeline::setLights',
  'raysynapse::gpu::Pipeline::setHud',
  'raysynapse::gpu::Pipeline::setSunCascades',
  'raysynapse::gpu::Pipeline::setOutput',
  'raysynapse::gpu::Pipeline::setTargets',
  'raysynapse::gpu::Pipeline::renderTo',
  'raysynapse::gpu::Pipeline::present',
  'raysynapse::stage::Stage::load',
  'raysynapse::stage::Stage::spawn',
  'raysynapse::stage::Stage::move',
  'raysynapse::stage::Stage::remove',
  'raysynapse::stage::Stage::unload',
  'raysynapse::stage::Stage::update',
  'raysynapse::stage::Stage::sync',
  'raysynapse::stage::Stage::tint',
  'raysynapse::stage::Stage::retexture',
  'host::Input',
  'host::Game',
  'host::Game::update',
  'host::World',
  'host::Overlay',
  'host::StateWriter',
]);

// ./dev docs [topic] [--json] — offline API digest, module, recipe or symbol lookup.
function docs(settings, rest, pinned) {
  const json = rest.includes('--json');
  if (rest.includes('--help') || rest.includes('-h')) {
    if (json) {
      process.stdout.write(JSON.stringify({ ok: true, command: 'help', usage: DOCS_USAGE, problems: [] }, null, 2) + '\n');
    } else {
      console.log(DOCS_USAGE);
    }
    return 0;
  }
  const badFlag = rest.find((arg) => arg.startsWith('-') && arg !== '--json');
  if (badFlag) {
    stop('RS-CLI-OPTION', `Unknown option ${badFlag} for ./dev docs.`, 'Run ./dev docs --help for supported options.');
  }
  const topic = rest.find((arg) => !arg.startsWith('-')) ?? null;
  const { apiDir, recipesDir } = findOfflineDocs(settings, pinned);
  if (!apiDir && !recipesDir) {
    stop('RS-DOCS-NOT-FOUND', 'Offline API digest and recipes are not present in .raysynapse/.',
      'Run ./dev upgrade to populate .raysynapse/api and .raysynapse/recipes.');
  }
  const listMd = (dir) => (dir && existsSync(dir)
    ? readdirSync(dir).filter((f) => f.endsWith('.md') && f !== 'index.md').map((f) => f.slice(0, -3)).sort()
    : []);
  const modules = moduleOrderFromIndex(apiDir, listMd(apiDir));
  const recipes = listMd(recipesDir);

  const emit = (payload, textOut = null) => {
    if (json) process.stdout.write(JSON.stringify({ ok: true, command: 'docs', ...payload, problems: [] }, null, 2) + '\n');
    else {
      const text = textOut ?? payload.content;
      process.stdout.write(text.endsWith('\n') ? text : text + '\n');
    }
    return 0;
  };

  if (!topic || topic.toLowerCase() === 'index') {
    const parts = [];
    if (apiDir && existsSync(join(apiDir, 'index.md'))) parts.push(readFileSync(join(apiDir, 'index.md'), 'utf8').trimEnd());
    if (recipesDir && existsSync(join(recipesDir, 'index.md'))) parts.push(readFileSync(join(recipesDir, 'index.md'), 'utf8').trimEnd());
    const content = parts.join('\n\n') + '\n';
    return emit({
      kind: 'index',
      topic: null,
      file: apiDir ? resolve(apiDir, 'index.md') : resolve(recipesDir, 'index.md'),
      lines: content.trimEnd().split('\n').length,
      modules,
      recipes,
      content,
    });
  }

  const key = topic.trim().toLowerCase().replace(/\.md$/, '');
  if (key === 'recipes' && recipesDir && existsSync(join(recipesDir, 'index.md'))) {
    const file = resolve(recipesDir, 'index.md');
    const content = readFileSync(file, 'utf8');
    return emit({ kind: 'recipes', topic, file, lines: content.trimEnd().split('\n').length, recipes, content });
  }
  const modMatch = modules.find((m) => m.toLowerCase() === key);
  if (modMatch) {
    const file = resolve(apiDir, `${modMatch}.md`);
    const content = readFileSync(file, 'utf8');
    return emit({ kind: 'module', topic: modMatch, file, lines: content.trimEnd().split('\n').length, content });
  }
  const recMatch = recipes.find((r) => r.toLowerCase() === key);
  if (recMatch) {
    const file = resolve(recipesDir, `${recMatch}.md`);
    const content = readFileSync(file, 'utf8');
    return emit({ kind: 'recipe', topic: recMatch, file, lines: content.trimEnd().split('\n').length, content });
  }

  // Never answer a CLI subcommand word like "shot" with an unrelated API module (I3).
  if (CLI_COMMAND_WORDS.has(key)) {
    stop('RS-DOCS-NOT-FOUND', `"${topic}" is a ./dev CLI command, not a C++ API symbol.`,
      `Run ./dev help or read AGENTS.md for ./dev ${key} syntax and options.`);
  }

  // Symbol search across declared C++ names only (never inside comment prose or parameter names).
  const rawQuery = topic.trim();
  const qParts = rawQuery.split('::').filter(Boolean);
  const tail = qParts.at(-1) ?? rawQuery;
  const tailLc = tail.toLowerCase();
  const parentQuery = qParts.length > 1 ? qParts.slice(0, -1).join('::').toLowerCase() : null;

  const hits = [];
  for (let modRank = 0; modRank < modules.length; ++modRank) {
    const mod = modules[modRank];
    const file = resolve(apiDir, `${mod}.md`);
    const lines = readFileSync(file, 'utf8').replace(/\r\n/g, '\n').split('\n');
    let currentType = '';
    for (let i = 0; i < lines.length; ++i) {
      const line = lines[i];
      if (/^##\s+/.test(line)) { currentType = ''; continue; }
      const hm = /^###\s+`([^`]+)`/.exec(line);
      if (hm) currentType = hm[1].trim();
      for (const decl of digestDecls(line)) {
        const qualName = decl.kind === 'type' && line.startsWith('### ')
          ? decl.qualified
          : (currentType ? `${currentType}::${decl.name}` : decl.qualified);
        const declLc = decl.name.toLowerCase();
        const qualLc = qualName.toLowerCase();
        const exactCaseName = decl.name === tail;
        const exactFoldName = declLc === tailLc;
        let matchTier = 0;
        if (parentQuery) {
          const parentLc = currentType.toLowerCase();
          const fullMatches = qualLc === rawQuery.toLowerCase() || qualLc.endsWith('::' + rawQuery.toLowerCase());
          const parentMatches = parentLc === parentQuery || parentLc.endsWith('::' + parentQuery);
          if (fullMatches) matchTier = 100;
          else if (parentMatches && exactFoldName) matchTier = 90;
        } else if (exactFoldName) {
          const isStarter = STARTER_CALLED.has(qualName);
          matchTier = (isStarter ? 70 : 40) + (decl.kind === 'type' ? 12 : decl.kind === 'func' ? 6 : 0) + (exactCaseName ? 3 : 0);
        }
        if (!matchTier) continue;
        const shortQual = qualName.includes('::') ? qualName.split('::').slice(-2).join('::') : null;
        let entryText = line.trim();
        if (line.startsWith('### ')) {
          const section = [line];
          for (let j = i + 1; j < lines.length && !/^##[#]?\s+/.test(lines[j]); ++j) section.push(lines[j]);
          entryText = section.join('\n').trimEnd();
        }
        hits.push({
          name: decl.name,
          qualifiedName: qualName,
          module: mod,
          modRank,
          file,
          line: i + 1,
          command: shortQual ? `./dev docs ${shortQual}` : `./dev docs ${mod}`,
          text: line.trim(),
          entryText,
          score: matchTier,
        });
      }
    }
  }
  if (hits.length) {
    hits.sort((a, b) => b.score - a.score || a.modRank - b.modRank || a.line - b.line);
    const primary = hits[0];
    const seenOther = new Set([`${primary.module}:${primary.qualifiedName}`]);
    const otherMatches = [];
    for (const h of hits.slice(1)) {
      const k = `${h.module}:${h.qualifiedName}`;
      if (seenOther.has(k)) continue;
      seenOther.add(k);
      otherMatches.push({
        name: h.name,
        qualifiedName: h.qualifiedName,
        module: h.module,
        file: h.file,
        line: h.line,
        command: h.command,
        text: h.text,
      });
    }
    const content = readFileSync(primary.file, 'utf8');
    const uniqueMods = [...new Set(hits.map((h) => h.module))];
    const textParts = [
      `Best match: ${primary.qualifiedName} (${primary.module}.md:${primary.line})`,
      primary.entryText,
    ];
    if (otherMatches.length) {
      textParts.push('', `Other matches (${otherMatches.length}):`);
      for (const o of otherMatches) {
        textParts.push(`  ${o.qualifiedName} (${o.module}) — ${o.command}`);
      }
    }
    textParts.push('', `--- ${primary.module}.md ---`, content.trimEnd());
    return emit({
      kind: 'symbol',
      topic: rawQuery,
      file: primary.file,
      lines: content.trimEnd().split('\n').length,
      modules: uniqueMods,
      matches: [
        { name: primary.name, qualifiedName: primary.qualifiedName, module: primary.module, file: primary.file, line: primary.line, command: primary.command, text: primary.text },
        ...otherMatches,
      ],
      content,
    }, textParts.join('\n') + '\n');
  }

  // Fallback: substring match on recipe names.
  const fuzzyRecipe = recipes.find((r) => r.toLowerCase().includes(key));
  if (fuzzyRecipe) {
    const file = resolve(recipesDir, `${fuzzyRecipe}.md`);
    const content = readFileSync(file, 'utf8');
    return emit({ kind: 'recipe', topic: fuzzyRecipe, file, lines: content.trimEnd().split('\n').length, content });
  }

  stop('RS-DOCS-NOT-FOUND', `No API module, recipe or symbol matched "${topic}".`,
    `Available modules: ${modules.join(', ')}. Run ./dev docs for the full index.`);
}

// ./dev upgrade [revision, branch or tag] [--json]. Nothing changes until the new revision is on disk.
async function upgrade(settings, rest) {
  const json = rest.includes('--json');
  const wanted = rest.find((arg) => !arg.startsWith('-')) ?? 'HEAD';
  const log = json ? (...a) => console.error(...a) : console.log;
  const { repository, revision: old } = settings.renderer;
  let revision = wanted;
  if (!full(wanted)) {
    if (!haveGit()) stop('RS-SETUP-GIT', 'Name a full 40-character commit, or install git to look up a branch or tag.');
    const found = git(['ls-remote', address(repository), wanted, wanted + '^{}']);
    const lines = found.stdout.trim().split('\n').filter(Boolean).map((line) => line.split('\t'));
    // An annotated tag lists its commit on the ^{} line.
    revision = (lines.find(([, name]) => name.endsWith('^{}')) ?? lines.find(([, name]) => name === wanted || name.endsWith('/' + wanted)) ?? lines[0])?.[0];
    if (found.status !== 0 || !full(revision))
      stop('RS-SETUP-PIN-INVALID', `${wanted} was not found in ${repository}.`, (found.stderr || '').trim().split('\n').pop());
  }
  const configPath = resolve(project, 'raysynapse.json');
  if (revision === old) {
    if (json) {
      process.stdout.write(JSON.stringify({
        ok: true, command: 'upgrade', changed: false, from: old, to: revision, config: configPath,
        templateChanges: [], agentFiles: [], rollback: null, problems: [],
      }, null, 2) + '\n');
    } else {
      console.log(`Already at ${old}. Nothing changed.`);
    }
    return 0;
  }
  const folder = await restore({ repository, revision }, log);
  const text = readFileSync(configPath, 'utf8');
  const next = full(old) && text.includes(old) ? text.replace(old, revision) // Preserves the formatting of the file.
    : JSON.stringify({ ...settings, renderer: { ...settings.renderer, revision } }, null, 2) + '\n';
  writeFileSync(configPath, next);
  const prevSource = previousTemplateSource(old, repository);
  const changes = templateChanges(prevSource, folder);
  const agentFiles = updateAgentFiles(prevSource, folder);
  const rollback = `./dev upgrade ${full(old) ? old : '<revision>'}`;
  if (json) {
    process.stdout.write(JSON.stringify({
      ok: true,
      command: 'upgrade',
      changed: true,
      from: full(old) ? old : null,
      to: revision,
      config: configPath,
      templateChanges: changes,
      agentFiles,
      rollback,
      problems: [],
    }, null, 2) + '\n');
    return 0;
  }
  console.log(`\nRenderer ${full(old) ? old.slice(0, 12) : 'unset'} -> ${revision.slice(0, 12)}. raysynapse.json was updated. Commit it with your game.`);
  const match = github(repository);
  if (match && full(old)) console.log(`What changed: https://github.com/${match[1]}/${match[2]}/compare/${old.slice(0, 12)}...${revision.slice(0, 12)}`);
  if (agentFiles.some((f) => f.updated)) {
    console.log('\nUpdated managed files (your own additions were preserved):');
    for (const f of agentFiles.filter((item) => item.updated)) console.log(`  ${f.status.padEnd(7)}  ${f.file}`);
  }
  if (changes.length) {
    console.log('\nThe starter template changed in these files. Your copies were not touched.\nCompare them with ' +
      relative(project, join(folder, 'examples/starter/template')) + ' and take what you need.');
    for (const change of changes) console.log(`  ${change.status.padEnd(7)}  ${change.file}`);
  }
  console.log(`\nBuild and play to check it. To go back: ${rollback}`);
  return 0;
}

async function start(args) {
  const json = args.includes('--json');
  const settings = read('raysynapse.json') ?? stop('RS-SETUP-CONFIG', 'raysynapse.json is missing. Run this from the game folder.');
  if (typeof settings.renderer?.repository !== 'string')
    stop('RS-SETUP-CONFIG', 'raysynapse.json needs "renderer": { "repository": "...", "revision": "..." }.');
  const pinned = args.includes('--pinned');
  const rest = args.filter((arg) => arg !== '--pinned');
  if (rest[0] === 'upgrade') return upgrade(settings, rest.slice(1));
  if (rest[0] === 'docs') return docs(settings, rest.slice(1), pinned);
  // raysynapse.local.json points at a renderer folder on this computer. It is not committed.
  const local = pinned ? null : read('raysynapse.local.json')?.renderer;
  let root;
  if (local) {
    root = resolve(project, local);
    if (!existsSync(join(root, entry)))
      stop('RS-SETUP-LOCAL-MISSING', `No RaySynapse renderer at ${root}.`,
        'Correct "renderer" in raysynapse.local.json, or delete that file to use the revision pinned in raysynapse.json.');
  } else {
    root = await restore(settings.renderer, json ? (...a) => console.error(...a) : console.log);
  }
  const { main } = await import(pathToFileURL(join(root, entry)));
  // Downloaded tools stay with the game, or with the local renderer when one is named.
  return main(project, rest, { root, pinned: !local, revision: settings.renderer.revision, tools: local ? undefined : join(cache, 'tools') });
}

const rawArgs = process.argv.slice(2);
const wantJson = rawArgs.includes('--json');
try {
  process.exitCode = await start(rawArgs);
} catch (error) {
  const command = rawArgs.find((a) => !a.startsWith('-')) ?? 'run';
  if (error instanceof Stop) {
    if (wantJson) {
      process.stdout.write(JSON.stringify({
        ok: false,
        command,
        stage: 'setup',
        problems: [{ code: error.code, stage: 'setup', message: error.summary, ...(error.fix ? { fix: error.fix } : {}) }],
      }, null, 2) + '\n');
    } else {
      console.error(`\n[${error.code}] ${error.message}`);
    }
    process.exitCode = 1;
  } else if (wantJson) {
    const stack = error?.stack ? String(error.stack) : String(error);
    let logFile = null;
    try {
      const dir = join(project, 'out');
      mkdirSync(dir, { recursive: true });
      logFile = resolve(dir, `raysynapse-error-${process.pid}-${Date.now()}.log`);
      writeFileSync(logFile, stack + '\n', 'utf8');
    } catch {
      try {
        logFile = resolve(tmpdir(), `raysynapse-error-${process.pid}-${Date.now()}.log`);
        writeFileSync(logFile, stack + '\n', 'utf8');
      } catch { logFile = null; }
    }
    process.stderr.write(stack + '\n');
    process.stdout.write(JSON.stringify({
      ok: false,
      command,
      stage: 'setup',
      ...(logFile ? { log: logFile } : {}),
      problems: [{
        code: 'RS-INTERNAL',
        stage: 'setup',
        message: String(error?.message ?? error).slice(0, 400),
        ...(logFile ? { fix: `Inspect the full trace in ${logFile} and fix the reported error.` } : {}),
      }],
    }, null, 2) + '\n');
    process.exitCode = 1;
  } else {
    throw error;
  }
}
