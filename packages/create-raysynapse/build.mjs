// SPDX-License-Identifier: MIT
// Assemble the create-raysynapse package from this checkout.
//   node packages/create-raysynapse/build.mjs out/create-raysynapse [--pack] [--revision COMMIT]
// The package pins the commit it was assembled from. Publish only from a commit that is on
// the public repository, or nobody can fetch it.
import { spawnSync } from 'node:child_process';
import { cpSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { checkout } from '../../examples/starter/create.mjs';

export function assemble(output, options = {}) {
  const here = import.meta.dirname, from = checkout(), folder = resolve(output);
  const revision = options.revision ?? from.revision;
  if (!/^[0-9a-f]{40}$/.test(revision ?? '')) throw Error('The commit of this checkout is unknown. Pass --revision with 40 characters.');
  rmSync(folder, { recursive: true, force: true });
  mkdirSync(folder, { recursive: true });
  const root = JSON.parse(readFileSync(join(from.root, 'package.json'), 'utf8'));
  const manifest = { ...JSON.parse(readFileSync(join(here, 'package.json'), 'utf8')), version: options.version ?? root.version };
  writeFileSync(join(folder, 'package.json'), JSON.stringify(manifest, null, 2) + '\n');
  writeFileSync(join(folder, 'pin.json'), JSON.stringify({ repository: from.repository, revision }, null, 2) + '\n');
  for (const [source, name] of [[join(here, 'index.mjs'), 'index.mjs'], [join(here, 'README.md'), 'README.md'], [join(from.root, 'LICENSE'), 'LICENSE'],
    [join(from.root, 'examples/starter/create.mjs'), 'create.mjs']]) cpSync(source, join(folder, name));
  cpSync(join(from.root, 'examples/starter/template'), join(folder, 'template'), { recursive: true });
  return { folder, revision, version: manifest.version };
}

// Returns the path of the .tgz that npm publish and npm create accept.
export function pack(folder) {
  // npm is a script on Windows, so it runs through the shell. The command has no outside text.
  const result = spawnSync('npm pack --json --pack-destination .', { cwd: folder, encoding: 'utf8', shell: true });
  if (result.status !== 0) throw Error('npm pack failed. ' + result.stderr);
  return join(folder, JSON.parse(result.stdout)[0].filename);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const args = process.argv.slice(2), at = args.indexOf('--revision');
  const output = args.find((arg, i) => !arg.startsWith('-') && (at < 0 || i !== at + 1));
  if (!output) throw Error('Name an output folder, for example out/create-raysynapse');
  const made = assemble(output, at < 0 ? {} : { revision: args[at + 1] });
  console.log(`Assembled create-raysynapse ${made.version} for renderer ${made.revision} in ${made.folder}`);
  if (args.includes('--pack')) console.log(pack(made.folder));
}
