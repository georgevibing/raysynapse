// Build, play and package this game. Run ./dev help for the commands.
//
// raysynapse.json names the exact RaySynapse revision this game is built with. This file
// downloads that revision once into .raysynapse/ and hands over to its tools. Change the
// revision only with ./dev upgrade. It needs Node.js 24, and git or a GitHub address.
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { join, relative, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const project = import.meta.dirname;
const cache = join(project, '.raysynapse');
const entry = 'examples/starter/run.mjs';

class Stop extends Error {}
const stop = (...lines) => { throw new Stop(lines.join('\n  ')); };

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
    stop(`${name} is not valid JSON. ${error.message}`);
  }
}

const git = (args, options = {}) => spawnSync('git', args, { encoding: 'utf8', windowsHide: true, ...options });
const haveGit = () => git(['--version']).status === 0;
const full = (text) => /^[0-9a-f]{40}$/.test(text ?? '');
const folderOf = (revision) => join(cache, 'renderer-' + revision.slice(0, 12));
// A relative repository is a folder beside this project. Anything else is an address.
const address = (repository) => (/^[a-z+]+:\/\/|^[^/\\]+@/i.test(repository) ? repository : resolve(project, repository));
const github = (repository) => /^https:\/\/github\.com\/([\w.-]+)\/([\w.-]+?)(?:\.git)?\/?$/.exec(repository);

// Fetch one exact commit. git checks every byte against the commit name.
async function restore({ repository, revision }, log = console.log) {
  if (!full(revision)) stop('raysynapse.json needs "renderer.revision" as a full 40-character commit.', 'Set one with ./dev upgrade');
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
        stop(`The renderer revision ${revision} could not be fetched from ${repository}.`, (result.stderr || '').trim().split('\n').pop(),
          'Check the connection, the address and that the commit was pushed.');
    }
    if (run('rev-parse', 'HEAD').stdout.trim() !== revision) stop('The fetched renderer does not match the pinned revision. It was not used.');
    rmSync(join(partial, '.git'), { recursive: true, force: true });
  } else {
    const match = github(repository);
    if (!match) stop('git was not found.', 'Install git from https://git-scm.com/ and run this again.');
    const url = `https://codeload.github.com/${match[1]}/${match[2]}/tar.gz/${revision}`;
    const reply = await fetch(url).catch((error) => stop(`The renderer could not be downloaded. ${error.cause?.code ?? error.message}`, url));
    if (!reply.ok) stop(`The renderer could not be downloaded, HTTP ${reply.status}.`, url);
    const archive = join(cache, revision + '.tar.gz');
    writeFileSync(archive, Buffer.from(await reply.arrayBuffer()));
    const tar = process.platform === 'win32' ? join(process.env.SystemRoot ?? 'C:\\Windows', 'System32/tar.exe') : 'tar';
    const unpacked = spawnSync(tar, ['-xzf', archive, '--strip-components=1', '-C', partial], { stdio: 'ignore', windowsHide: true });
    rmSync(archive, { force: true });
    if (unpacked.status !== 0) stop('The renderer archive could not be unpacked.', 'Install git from https://git-scm.com/ and run this again.');
  }
  if (!existsSync(join(partial, entry))) stop(`Revision ${revision} has no ${entry}. Choose a newer revision with ./dev upgrade`);
  writeFileSync(join(partial, '.revision'), revision + '\n');
  rmSync(folder, { recursive: true, force: true });
  renameSync(partial, folder);
  return folder;
}

// Template files that differ between two renderer revisions, for the upgrade report.
function templateChanges(before, after) {
  const list = (root) => {
    const base = join(root, 'examples/starter/template'), out = new Map();
    if (!existsSync(base)) return out;
    for (const item of readdirSync(base, { recursive: true, withFileTypes: true }))
      if (item.isFile()) {
        const file = join(item.parentPath, item.name);
        out.set(relative(base, file).replaceAll('\\', '/'), createHash('sha256').update(readFileSync(file)).digest('hex'));
      }
    return out;
  };
  const old = list(before), now = list(after);
  return [...new Set([...old.keys(), ...now.keys()])].sort().filter((name) => old.get(name) !== now.get(name))
    .map((name) => `${!old.has(name) ? 'new    ' : !now.has(name) ? 'removed' : 'changed'}  ${/^git(?:ignore|attributes)$/.test(name) ? '.' + name : name}`);
}

// ./dev upgrade [revision, branch or tag]. Nothing changes until the new revision is on disk.
async function upgrade(settings, wanted = 'HEAD') {
  const { repository, revision: old } = settings.renderer;
  let revision = wanted;
  if (!full(wanted)) {
    if (!haveGit()) stop('Name a full 40-character commit, or install git to look up a branch or tag.');
    const found = git(['ls-remote', address(repository), wanted, wanted + '^{}']);
    const lines = found.stdout.trim().split('\n').filter(Boolean).map((line) => line.split('\t'));
    // An annotated tag lists its commit on the ^{} line.
    revision = (lines.find(([, name]) => name.endsWith('^{}')) ?? lines.find(([, name]) => name === wanted || name.endsWith('/' + wanted)) ?? lines[0])?.[0];
    if (found.status !== 0 || !full(revision)) stop(`${wanted} was not found in ${repository}.`, (found.stderr || '').trim().split('\n').pop());
  }
  if (revision === old) {
    console.log(`Already at ${old}. Nothing changed.`);
    return 0;
  }
  const folder = await restore({ repository, revision });
  const text = readFileSync(join(project, 'raysynapse.json'), 'utf8');
  const next = full(old) && text.includes(old) ? text.replace(old, revision) // Keeps your formatting.
    : JSON.stringify({ ...settings, renderer: { ...settings.renderer, revision } }, null, 2) + '\n';
  writeFileSync(join(project, 'raysynapse.json'), next);
  console.log(`\nRenderer ${full(old) ? old.slice(0, 12) : 'unset'} -> ${revision.slice(0, 12)}. raysynapse.json was updated. Commit it with your game.`);
  const match = github(repository);
  if (match && full(old)) console.log(`What changed: https://github.com/${match[1]}/${match[2]}/compare/${old.slice(0, 12)}...${revision.slice(0, 12)}`);
  const previous = full(old) && folderOf(old);
  const changes = previous && existsSync(previous) ? templateChanges(previous, folder) : [];
  if (changes.length) {
    console.log('\nThe starter template changed in these files. Your copies were not touched.\nCompare them with ' +
      relative(project, join(folder, 'examples/starter/template')) + ' and take what you need.');
    for (const line of changes) console.log('  ' + line);
  }
  console.log(`\nBuild and play to check it. To go back: ./dev upgrade ${full(old) ? old : '<revision>'}`);
  return 0;
}

async function start(args) {
  const settings = read('raysynapse.json') ?? stop('raysynapse.json is missing. Run this from the game folder.');
  if (typeof settings.renderer?.repository !== 'string') stop('raysynapse.json needs "renderer": { "repository": "...", "revision": "..." }.');
  const pinned = args.includes('--pinned');
  const rest = args.filter((arg) => arg !== '--pinned');
  if (rest[0] === 'upgrade') return upgrade(settings, rest[1]);
  // raysynapse.local.json points at a renderer folder on this computer. It is not committed.
  const local = pinned ? null : read('raysynapse.local.json')?.renderer;
  let root;
  if (local) {
    root = resolve(project, local);
    if (!existsSync(join(root, entry)))
      stop(`No RaySynapse renderer at ${root}.`, 'Correct "renderer" in raysynapse.local.json,', 'or delete that file to use the revision pinned in raysynapse.json.');
  } else {
    root = await restore(settings.renderer);
  }
  const { main } = await import(pathToFileURL(join(root, entry)));
  // Downloaded tools stay with the game, or with the local renderer when one is named.
  return main(project, rest, { root, pinned: !local, revision: settings.renderer.revision, tools: local ? undefined : join(cache, 'tools') });
}

try {
  process.exitCode = await start(process.argv.slice(2));
} catch (error) {
  if (!(error instanceof Stop)) throw error;
  console.error('\n' + error.message);
  process.exitCode = 1;
}
