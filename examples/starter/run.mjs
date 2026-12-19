// SPDX-License-Identifier: MIT
// Build and start a project made by ./dev new. The project's run.mjs calls main().
// Finds Visual Studio or Emscripten, fetches the pinned Slang compiler once and
// installs the model importer once. Nothing is installed outside the checkout.
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { SLANG, ToolError as Stop, bundledTools, fetchSlang, findEmscripten, findVisualStudio, studioEnvironment, which } from '../../tools/toolchain.mjs';

export { SLANG };
const root = resolve(import.meta.dirname, '../..');
const windows = process.platform === 'win32';

export const usage = `node run.mjs [options] [-- player options]

  (no option)   Build and open the Windows player. Other systems use the browser
  --web         Build the browser player and serve it on this computer
  --port N      Port for --web. Default 8080, 0 picks a free one
  --build       Build without starting
  --help        Show this text

Windows player options follow --, for example -- --smoke 180 --capture frame.png`;

export function parse(args, platform = process.platform) {
  const split = args.indexOf('--');
  const own = split < 0 ? args : args.slice(0, split);
  const out = { web: platform !== 'win32', port: 8080, build: false, help: false, extra: split < 0 ? [] : args.slice(split + 1) };
  for (let i = 0; i < own.length; ++i) {
    if (own[i] === '--web') out.web = true;
    else if (own[i] === '--build') out.build = true;
    else if (own[i] === '--help' || own[i] === '-h') out.help = true;
    else if (own[i] === '--port') {
      const value = own[++i] ?? '';
      if (!/^\d{1,5}$/.test(value) || Number(value) > 65535) throw new Stop('Use --port with a number from 0 to 65535.');
      out.web = true;
      out.port = Number(value);
    } else throw new Stop(`Unknown option ${own[i]}.`, 'Run node run.mjs --help');
  }
  if (out.web && out.extra.length) throw new Stop('Options after -- belong to the Windows player.', 'For the browser add ?smoke=180 to the address.');
  return out;
}

// ---------- tools ----------

async function tools(web, env) {
  const studio = windows ? findVisualStudio(env) : null;
  if (!web && !studio)
    throw new Stop('Visual Studio with C++ was not found.', 'Install Visual Studio 2022 or newer and tick Desktop development with C++.',
      'https://visualstudio.microsoft.com/downloads/', 'Or run node run.mjs --web, which needs Emscripten instead.');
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
      ...(windows ? ['  cd emsdk', '  ./emsdk.bat install 7.0.5', '  ./emsdk.bat activate 7.0.5', 'Then in each new terminal: ./emsdk_env.bat (PowerShell: ./emsdk_env.ps1)']
        : ['  cd emsdk && ./emsdk install 7.0.5 && ./emsdk activate 7.0.5', 'Then in each new terminal: source ./emsdk_env.sh']));
  return { cmake, ninja, toolchain, env: building };
}

function installImporter(env) {
  if (existsSync(join(root, 'node_modules/@gltf-transform/core/package.json'))) return;
  const { packageManager } = JSON.parse(readFileSync(join(root, 'package.json'), 'utf8'));
  console.log('Installing the model importer once in the RaySynapse checkout');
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

async function run(project, options) {
  const tool = await tools(options.web, process.env);
  const slangc = await fetchSlang(tool.env);
  if (readdirSync(join(project, 'models')).some((name) => /\.glb$/i.test(name))) installImporter(process.env);
  const build = join(project, 'out', options.web ? 'web' : 'windows');
  const environment = { env: tool.env, cwd: project };
  step(tool.cmake, ['-S', project, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', `-DCMAKE_MAKE_PROGRAM=${tool.ninja}`,
    `-DSLANGC=${slangc}`, `-DNODE_EXECUTABLE=${process.execPath}`, ...(tool.toolchain ? [`-DCMAKE_TOOLCHAIN_FILE=${tool.toolchain}`] : [])],
  environment, new Stop('The project could not be configured. Read the first error above.', `If tools moved or changed, delete ${build} and run again.`));
  step(tool.cmake, ['--build', build], environment, new Stop('The build failed. Fix the first error above and run again.'));
  const player = join(build, 'player');
  if (options.build) {
    console.log(`Built ${player}`);
    return 0;
  }
  if (!options.web) return wait(spawn(join(player, 'game.exe'), options.extra, { cwd: project, stdio: 'inherit' }));
  let port;
  try {
    port = await freePort(options.port);
  } catch {
    throw new Stop(`Port ${options.port} is in use.`, `Run node run.mjs --web --port ${options.port + 1}`);
  }
  console.log(`\nOpen http://127.0.0.1:${port}/ in desktop Chrome or Edge. Press Ctrl+C to stop.`);
  process.once('SIGINT', () => {}); // The server shares the terminal and stops itself.
  return wait(spawn(process.execPath, [join(root, 'website/serve.mjs'), String(port), player], { stdio: 'inherit' }));
}

export async function main(project, args) {
  try {
    const options = parse(args);
    if (options.help) {
      console.log(usage);
      return 0;
    }
    return await run(project, options);
  } catch (error) {
    if (!(error instanceof Stop)) throw error;
    console.error('\n' + error.message);
    return 1;
  }
}
