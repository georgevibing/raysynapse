// SPDX-License-Identifier: MIT
// Build, start and package a project made from the starter. The project's dev.mjs calls
// main(). Finds Visual Studio or Emscripten, fetches the pinned Slang compiler once and
// installs the model importer once. Nothing is installed outside the project and the renderer.
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, readdirSync, readFileSync, rmSync } from 'node:fs';
import { createServer } from 'node:net';
import { delimiter, dirname, join, relative, resolve } from 'node:path';
import { SLANG, ToolError as Stop, bundledTools, fetchSlang, findEmscripten, findSlang, findVisualStudio, studioEnvironment, which } from '../../tools/toolchain.mjs';
import { defaultBasisCacheDir, fetchAllBasis, hasCachedBasis } from '../../engine/assets/basis.mjs';
import { develop } from './live.mjs';
import { describe, fileName, knownToWindows, packageWeb, packageWindows, builtProgram, serveFolder } from './package.mjs';

export { SLANG };
const windows = process.platform === 'win32';

export const usage = `./dev [command] [options] [-- player options]        (PowerShell: ./dev.cmd)

  (no command)    Build and play. The Windows player on Windows, the browser elsewhere
  build           Build without starting
  package         Build and write dist/windows and dist/web, ready to share
  serve           Serve dist/web under a subfolder, the way a plain web host does
  upgrade [REV]   Move to the newest renderer, or to a commit, branch or tag
  doctor          Show the renderer and tools this project uses
  help            Show this text

  --web           Use the browser player
  --windows       With package, write only dist/windows
  --port N        Port for the browser. Default 8080, 0 picks a free one
  --clean         Build from scratch. Use it after restoring files with old dates
  --pinned        Ignore raysynapse.local.json and use the renderer pinned in raysynapse.json

Windows player options follow --, for example -- --smoke 180 --capture frame.png`;

const COMMANDS = ['run', 'build', 'package', 'serve', 'doctor', 'help'];

export function parse(args, platform = process.platform) {
  const split = args.indexOf('--');
  const own = split < 0 ? args : args.slice(0, split);
  const out = { command: 'run', web: platform !== 'win32', windows: false, port: 8080, build: false, clean: false, help: false, extra: split < 0 ? [] : args.slice(split + 1) };
  let chosen = false;
  for (let i = 0; i < own.length; ++i) {
    if (own[i] === '--web') chosen = out.web = true;
    else if (own[i] === '--windows') out.windows = true;
    else if (own[i] === '--clean') out.clean = true;
    else if (own[i] === '--build') out.command = 'build'; // The spelling of earlier projects.
    else if (own[i] === '--help' || own[i] === '-h') out.command = 'help';
    else if (own[i] === '--port') {
      const value = own[++i] ?? '';
      if (!/^\d{1,5}$/.test(value) || Number(value) > 65535) throw new Stop('Use --port with a number from 0 to 65535.');
      chosen = out.web = true;
      out.port = Number(value);
    } else if (i === 0 && COMMANDS.includes(own[i])) out.command = own[i];
    else throw new Stop(`Unknown option ${own[i]}.`, 'Run ./dev help');
  }
  out.build = out.command === 'build';
  out.help = out.command === 'help';
  if (out.windows && chosen) throw new Stop('Choose one of --web and --windows.');
  if (out.windows && platform !== 'win32') throw new Stop('The Windows player is built on Windows.', 'Use --web here.');
  if (out.windows) out.web = false;
  if (out.web && out.extra.length) throw new Stop('Options after -- belong to the Windows player.', 'For the browser add ?smoke=180 to the address.');
  // Without a choice, package writes everything this computer can build.
  if (out.command !== 'package') out.targets = [out.web ? 'web' : 'windows'];
  else if (chosen) out.targets = ['web'];
  else if (out.windows) out.targets = ['windows'];
  else out.targets = platform === 'win32' ? ['windows', 'web'] : ['web'];
  return out;
}

// ---------- tools ----------

async function tools(web, env) {
  const studio = windows ? findVisualStudio(env) : null;
  if (!web && !studio)
    throw new Stop('Visual Studio with C++ was not found.', 'Install Visual Studio 2022 or newer and tick Desktop development with C++.',
      'https://visualstudio.microsoft.com/downloads/', 'Or run ./dev --web, which needs Emscripten instead.');
  const building = web ? { ...env } : await studioEnvironment(studio, env);
  const bundled = studio ? bundledTools(studio) : {};
  const find = (name) => which(name, building) ?? (bundled[name] && existsSync(bundled[name]) ? bundled[name] : null);
  const cmake = find('cmake'), ninja = find('ninja');
  const install = (id, brew) => windows ? `Install it with winget install ${id}, then open a new terminal.`
    : process.platform === 'darwin' ? `Install it with brew install ${brew}` : `Install the ${brew} package for your system.`;
  if (!cmake) throw new Stop('CMake 3.28 or newer was not found.', install('Kitware.CMake', 'cmake'));
  if (!ninja) throw new Stop('Ninja was not found.', install('Ninja-build.Ninja', 'ninja'));
  const emscripten = web ? findEmscripten(env) : null;
  const toolchain = emscripten && join(emscripten, 'cmake/Modules/Platform/Emscripten.cmake');
  if (web && !toolchain)
    throw new Stop('Emscripten was not found.', 'Install it once:', '  git clone https://github.com/emscripten-core/emsdk',
      ...(windows ? ['  cd emsdk', '  ./emsdk.bat install 7.0.5', '  ./emsdk.bat activate 7.0.5', 'Then set EMSDK to that folder, or keep it beside the game or in your home folder.']
        : ['  cd emsdk && ./emsdk install 7.0.5 && ./emsdk activate 7.0.5', 'Then set EMSDK to that folder, or keep it in your home folder.']));
  return { cmake, ninja, toolchain, env: building };
}

function installImporter(root, env) {
  if (existsSync(join(root, 'node_modules/@gltf-transform/core/package.json'))) return;
  const { packageManager } = JSON.parse(readFileSync(join(root, 'package.json'), 'utf8'));
  console.log(`Installing the model importer once in ${root}`);
  const args = ['install', '--frozen-lockfile', '--ignore-scripts'];
  const pnpm = which('pnpm', env), npm = which('npm', env);
  const [file, all] = pnpm ? [pnpm, args] : [npm, ['exec', '--yes', '--', packageManager, ...args]];
  const result = file && (windows && /\.(cmd|bat)$/i.test(file)
    ? spawnSync(env.ComSpec ?? 'cmd.exe', ['/d', '/s', '/c', `""${file}" ${all.join(' ')}"`], { cwd: root, stdio: 'inherit', windowsVerbatimArguments: true })
    : spawnSync(file, all, { cwd: root, stdio: 'inherit' }));
  if (!result || result.status !== 0)
    throw new Stop('The model importer could not be installed.', `Run pnpm install --frozen-lockfile in ${root}`, 'Install pnpm with npm install --global pnpm');
}

// ---------- build and start ----------

function step(file, args, options, failure) {
  const result = spawnSync(file, args, { stdio: 'inherit', ...options });
  if (result.error) throw new Stop(`Could not start ${file}. ${result.error.message}`);
  if (result.status !== 0) throw failure;
}

const freePort = (port) => new Promise((done, fail) => {
  const probe = createServer().once('error', fail).listen(port, '127.0.0.1', () => {
    const { port: chosen } = probe.address();
    probe.close(() => done(chosen));
  });
});
const wait = (child) => new Promise((done, fail) => {
  child.once('error', fail);
  child.once('exit', (code) => done(code ?? 0));
});
const openPort = (port) => freePort(port).catch(() => {
  throw new Stop(`Port ${port} is in use.`, `Add --port ${port + 1}, or --port 0 for a free one.`);
});

// Configure and build one player. Returns its folder.
async function build(project, context, web, clean, { textures = 'fast' } = {}) {
  const tool = await tools(web, process.env);
  const slangc = await fetchSlang(tool.env, console.log, context.tools);
  if (readdirSync(join(project, 'models')).some((name) => /\.glb$/i.test(name))) installImporter(context.root, process.env);
  const folder = join(project, 'out', web ? 'web' : 'windows');
  if (clean) rmSync(folder, { recursive: true, force: true });
  // A downloaded Slang keeps its libraries beside it. Not every system looks there.
  const library = process.platform === 'darwin' ? 'DYLD_LIBRARY_PATH' : 'LD_LIBRARY_PATH';
  const env = windows ? tool.env : { ...tool.env, [library]: [resolve(dirname(slangc), '../lib'), tool.env[library]].filter(Boolean).join(delimiter) };
  const environment = { env, cwd: project };
  const basisDir = process.env.RAYSYNAPSE_BASIS_DIR || defaultBasisCacheDir(context.root);
  const hasCpp = existsSync(join(basisDir, 'transcoder/basisu_transcoder.cpp'));
  if (textures === 'compressed' && !hasCpp) {
    throw new Stop(
      `Cannot build compressed textures: Basis Universal transcoder cache is missing in ${basisDir}.`,
      'Run "node engine/assets/basis.mjs --fetch" while online, or set RAYSYNAPSE_BASIS_DIR to a populated cache.',
    );
  }
  const enableTranscoder = textures === 'compressed' || hasCpp;
  step(tool.cmake, ['-S', project, '-B', folder, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', `-DCMAKE_MAKE_PROGRAM=${tool.ninja}`,
    `-DRAYSYNAPSE_ROOT=${context.root.replaceAll('\\', '/')}`, `-DSLANGC=${slangc}`, `-DNODE_EXECUTABLE=${process.execPath}`,
    `-DGAME_TEXTURES=${textures}`,
    `-DENGINE_BASIS_TRANSCODER=${enableTranscoder ? 'ON' : 'OFF'}`,
    `-DENGINE_BASIS_CACHE_DIR=${hasCpp ? basisDir.replaceAll('\\', '/') : ''}`,
    ...(tool.toolchain ? [`-DCMAKE_TOOLCHAIN_FILE=${tool.toolchain}`] : [])],
  environment, new Stop('The project could not be configured. Read the first error above.', 'If tools or folders moved, run the same command with --clean.'));
  step(tool.cmake, ['--build', folder], environment, new Stop('The build failed. Fix the first error above and run again.',
    'The last working player was kept.'));
  // Later builds for a running game. They show their output and hand it back.
  const make = (targets) => new Promise((done) => {
    const child = spawn(tool.cmake, ['--build', folder, ...(targets.length ? ['--target', ...targets] : [])], { ...environment, stdio: ['ignore', 'pipe', 'pipe'] });
    let output = '';
    for (const stream of [child.stdout, child.stderr])
      stream.on('data', (part) => {
        output += part;
        process.stdout.write(part);
      });
    child.once('error', (error) => done({ ok: false, output: error.message })).once('exit', (code) => done({ ok: code === 0, output }));
  });
  // What a running game can take without a restart: its content and its surface shaders.
  const listed = spawnSync(tool.cmake, ['--build', folder, '--target', 'help'], { ...environment, encoding: 'utf8' }).stdout ?? '';
  const targets = ['content', ...new Set([...listed.matchAll(/^(?:.*[\\/])?(game-material-[\w-]+): phony/gm)].map((match) => match[1]))];
  return { player: join(folder, 'player'), folder, make, targets };
}
const settingsOf = (project) => JSON.parse(readFileSync(join(project, 'raysynapse.json'), 'utf8'));

function origin(project, context) {
  if (context.pinned) return `RaySynapse ${String(context.revision).slice(0, 12)}, pinned in raysynapse.json`;
  return `RaySynapse in ${relative(project, context.root) || context.root} (raysynapse.local.json)`;
}

async function packageGame(project, options, context) {
  const { title } = settingsOf(project);
  // Populate the unified Basis Universal cache once (Wasm encoder/transcoder + C++ transcoder)
  // so every packaged target builds with matched compressed packs + transcoder, never a mismatch.
  const basisDir = process.env.RAYSYNAPSE_BASIS_DIR || defaultBasisCacheDir(context.root);
  if (!hasCachedBasis('all', { cacheDir: basisDir })) {
    try {
      await fetchAllBasis({ cacheDir: basisDir });
    } catch (error) {
      throw new Stop(
        `Cannot package compressed textures: ${error.message}`,
        `Pre-fetch Basis Universal while online with: node engine/assets/basis.mjs --fetch`,
        `Or set RAYSYNAPSE_BASIS_DIR to a folder already populated with Basis Universal files.`,
      );
    }
  }
  const made = [];
  for (const target of options.targets) {
    await build(project, context, target === 'web', options.clean, { textures: 'compressed' });
    try {
      made.push([target, target === 'web' ? packageWeb(project, title) : packageWindows(project, title)]);
    } catch (error) {
      throw new Stop(error.message);
    }
  }
  console.log(`\nPackaged ${title} with ${origin(project, context)}`);
  for (const [target, result] of made) console.log(`\n${target === 'web' ? 'Browser' : 'Windows'}  ${describe(result)}`);
  if (made.some(([target]) => target === 'windows')) {
    console.log(`\nSend the Windows archive. Players unpack it and start ${fileName(title)}.exe.`);
    if (knownToWindows(fileName(title)))
      console.log('  Windows starts its Game Bar for a program called Game.exe, which can hold up the first seconds of play.\n' +
        '  Give the game its own name under "title" in raysynapse.json and package again.');
  }
  if (made.some(([target]) => target === 'web'))
    console.log('\nUpload the contents of dist/web to any static web host. It must be served over HTTPS.\nTry it first with ./dev serve. README.md lists hosts and their settings.');
  if (!context.pinned && context.revision)
    console.log(`\nA teammate who clones this game builds with the pinned ${String(context.revision).slice(0, 12)}.\nCheck that revision yourself with ./dev package --pinned`);
  return 0;
}

async function serve(project, options) {
  const folder = join(project, 'dist/web');
  if (!existsSync(join(folder, 'index.html'))) throw new Stop('dist/web does not exist yet.', 'Run ./dev package first.');
  const prefix = 'games/' + fileName(settingsOf(project).title).toLowerCase();
  const server = await serveFolder(folder, prefix, await openPort(options.port));
  console.log(`\nServing dist/web at http://127.0.0.1:${server.address().port}/${prefix}/\nOpen it in desktop Chrome or Edge. Press Ctrl+C to stop.`);
  return new Promise((done) => process.once('SIGINT', () => server.close(() => done(0))));
}

function doctor(project, context) {
  const env = process.env, studio = windows ? findVisualStudio(env) : null, bundled = studio ? bundledTools(studio) : {};
  const tool = (name) => which(name, env) ?? (bundled[name] && existsSync(bundled[name]) ? bundled[name] : null);
  const emscripten = findEmscripten(env);
  const rows = [
    ['Renderer', origin(project, context)],
    ['', context.root],
    ['Node.js', process.version],
    ['git', which('git', env) ?? 'Not found. Needed to restore or upgrade the renderer'],
    ...(windows ? [['Visual Studio', studio ?? 'Not found. Needed for the Windows player']] : []),
    ['CMake', tool('cmake') ?? 'Not found'],
    ['Ninja', tool('ninja') ?? 'Not found'],
    ['Emscripten', emscripten ?? 'Not found. Needed for the browser player. Set EMSDK to its folder'],
    ['Slang', findSlang(env, context.tools) ?? `Downloaded on the first build, version ${SLANG.version}`],
  ];
  for (const [name, value] of rows) console.log(name.padEnd(14) + value);
  return 0;
}

async function run(project, options, context) {
  if (options.command === 'doctor') return doctor(project, context);
  if (options.command === 'package') return packageGame(project, options, context);
  if (options.command === 'serve') return serve(project, options);
  const built = await build(project, context, options.web, options.clean), { player } = built;
  if (options.build) {
    console.log(`Built ${player}`);
    return 0;
  }
  // A scripted run draws its frames and leaves. Nothing to follow.
  if (!options.web && options.extra.some((arg) => ['--smoke', '--tour', '--capture', '--help', '-h'].includes(arg)))
    return wait(spawn(builtProgram(player), options.extra, { cwd: project, stdio: 'inherit' }));
  // A project made before live editing has no channel to its game. It plays as before.
  if (!existsSync(join(project, 'host/live.hpp'))) {
    if (!options.web) return wait(spawn(builtProgram(player), options.extra, { cwd: project, stdio: 'inherit' }));
    const port = await openPort(options.port);
    console.log(`\nOpen http://127.0.0.1:${port}/ in desktop Chrome or Edge. Press Ctrl+C to stop.`);
    process.once('SIGINT', () => {}); // The server shares the terminal and stops itself.
    return wait(spawn(process.execPath, [join(context.root, 'website/serve.mjs'), String(port), player], { stdio: 'inherit' }));
  }
  return develop({ project, ...built, web: options.web, port: options.web ? await openPort(options.port) : 0, extra: options.extra });
}

// context comes from the project's dev.mjs. Projects made before it existed pass none and
// name this checkout as "root" in raysynapse.json.
export async function main(project, args, context = {}) {
  try {
    const options = parse(args);
    if (options.help) {
      console.log(usage);
      return 0;
    }
    return await run(project, options, { root: resolve(import.meta.dirname, '../..'), pinned: false, ...context });
  } catch (error) {
    if (!(error instanceof Stop)) throw error;
    console.error('\n' + error.message);
    return 1;
  }
}
