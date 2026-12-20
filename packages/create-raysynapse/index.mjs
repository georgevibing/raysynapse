#!/usr/bin/env node
// SPDX-License-Identifier: MIT
// npm create raysynapse my-game
// Copies the starter template and pins the renderer revision this package was built from.
// create.mjs, pin.json and template/ are added when the package is assembled by build.mjs.
import { readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, relative, resolve } from 'node:path';

const usage = `npm create raysynapse <folder> [-- --revision COMMIT] [-- --repository ADDRESS] [-- --json]

  <folder>       New folder for the game. It must be empty or absent
  --revision     Renderer commit to pin, 40 characters. Default is the one this package was built from
  --repository   Renderer repository to fetch it from. Default is the public one
  --json         Print one JSON object on stdout`;

const wantJson = process.argv.slice(2).includes('--json');

async function main(args) {
  const options = { folder: null, json: false };
  for (let i = 0; i < args.length; ++i) {
    if (args[i] === '--help' || args[i] === '-h') return console.log(usage);
    if (args[i] === '--json') options.json = true;
    else if (args[i] === '--revision' || args[i] === '--repository') options[args[i].slice(2)] = args[++i];
    else if (!args[i].startsWith('-') && !options.folder) options.folder = args[i];
    else throw Object.assign(Error(`Unknown option ${args[i]}.\n\n${usage}`), { user: true, code: 'RS-CLI-OPTION' });
  }
  if (!options.folder) throw Object.assign(Error(`Name a folder for the game.\n\n${usage}`), { user: true, code: 'RS-CLI-ARGUMENT' });
  const here = import.meta.dirname;
  const pin = JSON.parse(readFileSync(join(here, 'pin.json'), 'utf8'));
  const { createProject } = await import('./create.mjs');
  const { folder, title, renderer } = createProject(options.folder, {
    template: join(here, 'template'),
    api: join(here, 'api'),
    recipes: join(here, 'recipes'),
    local: false,
    renderer: { repository: options.repository ?? pin.repository, revision: options.revision ?? pin.revision },
  });
  if (options.json) {
    process.stdout.write(JSON.stringify({
      ok: true,
      command: 'new',
      project: folder,
      title,
      renderer: { repository: renderer.repository, revision: renderer.revision, local: null },
      problems: [],
    }, null, 2) + '\n');
    return;
  }
  const dev = process.platform === 'win32' ? './dev.cmd' : './dev';
  console.log([`Created ${title} in ${folder}`, `It builds with RaySynapse ${renderer.revision.slice(0, 12)}, fetched on the first run.`, '',
    `  cd "${relative(process.cwd(), folder) || '.'}"`, `  ${dev}                  Build and play`, `  ${dev} --web            Play in the browser`,
    `  ${dev} check --json     Build and verify headless`, `  ${dev} package          Write dist/ to share`, '',
    'Edit main.cpp. Put .glb models in models/ and name the player in game.json. See README.md and AGENTS.md there.'].join('\n'));
}

try {
  await main(process.argv.slice(2));
} catch (error) {
  if (error?.user) {
    if (wantJson) {
      const code = error.code ?? 'RS-SETUP-PROJECT-DIR';
      process.stdout.write(JSON.stringify({
        ok: false,
        command: 'new',
        stage: 'setup',
        problems: [{ code, stage: 'setup', message: error.message.split('\n')[0] }],
      }, null, 2) + '\n');
    } else {
      console.error(error.message);
    }
    process.exitCode = 1;
  } else if (wantJson) {
    const stack = error?.stack ? String(error.stack) : String(error);
    let logFile = null;
    try {
      logFile = resolve(tmpdir(), `raysynapse-error-${process.pid}-${Date.now()}.log`);
      writeFileSync(logFile, stack + '\n', 'utf8');
    } catch { logFile = null; }
    process.stderr.write(stack + '\n');
    process.stdout.write(JSON.stringify({
      ok: false,
      command: 'new',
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
