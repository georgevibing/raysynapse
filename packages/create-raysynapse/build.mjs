// SPDX-License-Identifier: MIT
// Assemble the create-raysynapse package from this checkout.
//   node packages/create-raysynapse/build.mjs out/create-raysynapse [--pack] [--revision COMMIT]
// The package pins the commit it was assembled from. Publish only from a commit that is on
// the public repository, or nobody can fetch it.
//
// The output folder is new, empty or an earlier assembly. Anything else is refused and left
// alone. The package is built beside it and swapped in whole, so a failure keeps the last one.
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { cpSync, existsSync, lstatSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, realpathSync, renameSync, rmdirSync, rmSync, writeFileSync } from 'node:fs';
import { basename, dirname, isAbsolute, join, relative, resolve, sep } from 'node:path';
import { pathToFileURL } from 'node:url';
import { checkout, starterCredits } from '../../examples/starter/create.mjs';

class Refused extends Error {}
const refuse = (...lines) => { throw new Refused(lines.join('\n  ')); };

// Follow links in the part of the path that exists.
const real = (path) => (existsSync(path) ? realpathSync.native(path) : join(real(dirname(path)), basename(path)));
const within = (parent, child) => {
  const path = relative(parent, child);
  return !isAbsolute(path) && path.split(sep)[0] !== '..';
};

// This receipt stays in the build folder, outside npm's files list. Check the entire
// tree before replacing it, including empty directories and the last packed archive.
const receipt = '.raysynapse-assembly.json';
function inventory(folder, prefix = '', files = Object.create(null)) {
  for (const entry of readdirSync(folder, { withFileTypes: true })) {
    const path = join(folder, entry.name), key = prefix + entry.name;
    if (entry.isDirectory()) {
      files[key + '/'] = null;
      inventory(path, key + '/', files);
    } else if (!entry.isFile() || lstatSync(path).nlink !== 1) {
      refuse(`${path} is a link or special file. Nothing was changed.`, 'Choose a new folder for the package.');
    } else if (key !== receipt) files[key] = createHash('sha256').update(readFileSync(path)).digest('hex');
  }
  return files;
}
const record = (folder) => writeFileSync(join(folder, receipt), JSON.stringify(inventory(folder)) + '\n');

// Throws unless output may be replaced. Returns true when an earlier assembly is there.
function checkOutput(folder, root) {
  const example = join(root, 'out', 'create-raysynapse');
  const at = real(folder), source = real(root);
  if (within(at, source)) refuse(`${folder} holds this checkout and is never replaced.`, `Choose a folder for the package, for example ${example}`);
  if (within(source, at) && !(within(join(source, 'out'), at) && at !== join(source, 'out')))
    refuse(`${folder} is part of the source of this checkout.`, `Inside the checkout the package goes below out/, for example ${example}`);
  const info = lstatSync(folder, { throwIfNoEntry: false });
  if (!info) return false;
  if (info.isSymbolicLink() || !info.isDirectory()) refuse(`${folder} is a file or a link. Choose a folder for the package.`);
  const entries = readdirSync(folder);
  if (!entries.length) return false;
  const marker = join(folder, receipt);
  let saved;
  try {
    if (lstatSync(marker).isFile()) saved = JSON.parse(readFileSync(marker, 'utf8'));
  } catch { /* A missing or unreadable receipt never grants permission to replace a folder. */ }
  const files = saved ? inventory(folder) : {};
  const other = Object.keys(files).find((key) => files[key] !== saved[key]);
  if (!saved?.['package.json'] || !saved['pin.json'] || other || Object.keys(saved).length !== Object.keys(files).length)
    refuse(`${folder} already holds ${other ?? entries[0]}, which this tool did not write or cannot verify. Nothing was changed.`, 'Choose a new or empty folder, or move those files away first.');
  return true;
}

// What ships beside the code: the fonts and the sample model of the template. The text is
// the starter section of the checkout's NOTICES.md, so the two cannot drift apart.
function noticesFor(root) {
  const section = starterCredits(root);
  return ['# Notices', '', 'create-raysynapse and the files it copies into a new project are under the MIT license in [LICENSE](LICENSE), except where a line below says otherwise.',
    'The renderer is fetched on the first run of a project and carries its own `LICENSE` and `NOTICES.md`. `./dev package` adds a `licenses/` folder to each game it writes.',
    '', '## Starter template', '', section.replaceAll('`examples/starter/author.mjs`', '`examples/starter/author.mjs` of the renderer'), ''].join('\n');
}

export function assemble(output, options = {}) {
  const here = import.meta.dirname, from = checkout(), folder = resolve(output);
  const revision = options.revision ?? from.revision;
  if (!/^[0-9a-f]{40}$/.test(revision ?? '')) throw Error('The commit of this checkout is unknown. Pass --revision with 40 characters.');
  checkOutput(folder, from.root);
  const root = JSON.parse(readFileSync(join(from.root, 'package.json'), 'utf8'));
  const manifest = { ...JSON.parse(readFileSync(join(here, 'package.json'), 'utf8')), version: options.version ?? root.version };
  mkdirSync(dirname(folder), { recursive: true });
  // A name of our own beside the output. Only this run writes there, and only it is removed.
  const staging = mkdtempSync(folder + '.staging-');
  let archive;
  try {
    writeFileSync(join(staging, 'package.json'), JSON.stringify(manifest, null, 2) + '\n');
    writeFileSync(join(staging, 'pin.json'), JSON.stringify({ repository: from.repository, revision }, null, 2) + '\n');
    writeFileSync(join(staging, 'NOTICES.md'), noticesFor(from.root));
    for (const [source, name] of [[join(here, 'index.mjs'), 'index.mjs'], [join(here, 'README.md'), 'README.md'], [join(from.root, 'LICENSE'), 'LICENSE'],
      [join(from.root, 'examples/starter/create.mjs'), 'create.mjs']]) cpSync(source, join(staging, name));
    cpSync(join(from.root, 'examples/starter/template'), join(staging, 'template'), { recursive: true });
    if (existsSync(join(from.root, 'docs/api')))
      cpSync(join(from.root, 'docs/api'), join(staging, 'api'), { recursive: true });
    if (existsSync(join(from.root, 'docs/recipes')))
      cpSync(join(from.root, 'docs/recipes'), join(staging, 'recipes'), { recursive: true });
    options.beforeSwap?.(staging); // For the tests: a failure here is a failure while assembling.
    if (options.pack) archive = join(folder, basename(pack(staging)));
    record(staging);
    const replaces = checkOutput(folder, from.root);
    if (replaces && !archive && readdirSync(folder).some((name) => name.endsWith('.tgz')))
      refuse(`${folder} holds a packaged archive. Use --pack to replace it, or choose a new folder.`);
    const previous = staging + '.previous';
    if (replaces) renameSync(folder, previous);
    else if (existsSync(folder)) rmdirSync(folder); // Empty. This call cannot remove a folder with files.
    try {
      renameSync(staging, folder);
    } catch (error) {
      if (replaces) renameSync(previous, folder);
      throw error;
    }
    if (replaces) rmSync(previous, { recursive: true, force: true, maxRetries: 5 }); // The assembly checked above.
  } finally {
    rmSync(staging, { recursive: true, force: true, maxRetries: 5 });
  }
  return { folder, revision, version: manifest.version, archive };
}

// Returns the path of the .tgz that npm publish and npm create accept.
export function pack(folder) {
  const assembled = existsSync(join(folder, receipt));
  if (assembled) checkOutput(folder, checkout().root);
  // npm is a script on Windows, so it runs through the shell. The command has no outside text.
  const result = spawnSync('npm pack --json --pack-destination .', { cwd: folder, encoding: 'utf8', shell: true });
  if (result.status !== 0) throw Error('npm pack failed. ' + result.stderr);
  if (assembled) record(folder);
  return join(folder, JSON.parse(result.stdout)[0].filename);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  try {
    const args = process.argv.slice(2), at = args.indexOf('--revision');
    const output = args.find((arg, i) => !arg.startsWith('-') && (at < 0 || i !== at + 1));
    if (!output) refuse('Name an output folder, for example out/create-raysynapse');
    const made = assemble(output, { revision: at < 0 ? undefined : args[at + 1], pack: args.includes('--pack') });
    console.log(`Assembled create-raysynapse ${made.version} for renderer ${made.revision} in ${made.folder}`);
    if (made.archive) console.log(made.archive);
  } catch (error) {
    if (!(error instanceof Refused)) throw error;
    console.error('\n' + error.message);
    process.exitCode = 1;
  }
}
