// SPDX-License-Identifier: MIT
// Build and start a project made by ./dev new. The project's run.mjs calls main().
// Finds Visual Studio or Emscripten, fetches the pinned Slang compiler once and
// installs the model importer once. Nothing is installed outside the checkout.
import { execFileSync, spawn, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { delimiter, dirname, join, resolve } from 'node:path';

const root = resolve(import.meta.dirname, '../..');
const windows = process.platform === 'win32';

export const SLANG = {
  version: '2026.24',
  files: {
    'win32-x64': ['windows-x86_64.zip', '3866878c106ec82fae7cc2f5e000c588358c23f99f4a89032661085653ae2254'],
    'win32-arm64': ['windows-aarch64.zip', '801dd5fcd92fcd48e524632e3fc8c1eda7c9a29eb97c0d1634f52ce6a79c8ad1'],
    'linux-x64': ['linux-x86_64.tar.gz', '3fca796a0b71bee278f1cde48fd8fb4e3d18033dd62cd3e556a2661377dc5b47'],
    'darwin-arm64': ['macos-aarch64.zip', '43547fea11471b7982e2589d1c632b2f055f69416d049bc17c4202f5347d2f0c'],
    'darwin-x64': ['macos-x86_64.zip', '815504bdfe959ca0bda173df2f27bc9088d5377abe91d35da8ff920ddcb3aff4'],
  },
};

export const usage = `node run.mjs [options] [-- player options]

  (no option)   Build and open the Windows player. Other systems use the browser
  --web         Build the browser player and serve it on this computer
  --port N      Port for --web. Default 8080, 0 picks a free one
  --build       Build without starting
  --help        Show this text

Windows player options follow --, for example -- --smoke 180 --capture frame.png`;

class Stop extends Error {
  constructor(message, ...hints) {
    super([message, ...hints.map((hint) => '  ' + hint)].join('\n'));
  }
}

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

function which(name, env) {
  const path = Object.entries(env).find(([key]) => key.toUpperCase() === 'PATH')?.[1] ?? '';
  for (const folder of path.split(delimiter).filter(Boolean))
    for (const suffix of windows ? ['.exe', '.cmd', '.bat'] : ['']) {
      const file = join(folder.replace(/^"|"$/g, ''), name + suffix);
      if (existsSync(file)) return file;
    }
  return null;
}

function findVisualStudio(env) {
  const where = join(env['ProgramFiles(x86)'] ?? 'C:\\Program Files (x86)', 'Microsoft Visual Studio/Installer/vswhere.exe');
  if (!existsSync(where)) return null;
  const found = execFileSync(where, ['-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
    '-property', 'installationPath', '-utf8'], { encoding: 'utf8' }).trim();
  return found || null;
}

// The variables a developer prompt would set, so any terminal works.
function studioEnvironment(studio, env) {
  const script = join(studio, 'VC/Auxiliary/Build/vcvars64.bat').replaceAll('/', '\\');
  const { stdout, status } = spawnSync(env.ComSpec ?? 'cmd.exe', ['/d', '/s', '/c', `""${script}" >nul 2>nul && set"`],
    { encoding: 'utf8', windowsVerbatimArguments: true, env });
  const lines = status === 0 ? stdout.split(/\r?\n/) : [];
  const out = Object.fromEntries(lines.map((line) => /^([^=]+)=(.*)$/.exec(line)?.slice(1)).filter(Boolean));
  if (!out.INCLUDE) throw new Stop('Visual Studio could not set up its C++ tools.', 'Repair the Desktop development with C++ workload in the Visual Studio Installer.');
  return out;
}

function findEmscripten(env) {
  const candidates = [
    env.EMSDK && join(env.EMSDK, 'upstream/emscripten'),
    env.EMSCRIPTEN,
    ...['emcmake', 'emcc'].map((name) => which(name, env)).filter(Boolean).flatMap((file) => [dirname(file), join(dirname(file), '../libexec')]),
  ].filter(Boolean);
  return candidates.map((folder) => resolve(folder, 'cmake/Modules/Platform/Emscripten.cmake')).find(existsSync) ?? null;
}

function tools(web, env) {
  const studio = windows ? findVisualStudio(env) : null;
  if (!web && !studio)
    throw new Stop('Visual Studio with C++ was not found.', 'Install Visual Studio 2022 or newer and tick Desktop development with C++.',
      'https://visualstudio.microsoft.com/downloads/', 'Or run node run.mjs --web, which needs Emscripten instead.');
  const building = web ? { ...env } : studioEnvironment(studio, env);
  const bundled = studio && join(studio, 'Common7/IDE/CommonExtensions/Microsoft/CMake');
  const find = (name, inside) => which(name, building) ?? (bundled && existsSync(join(bundled, inside)) ? join(bundled, inside) : null);
  const cmake = find('cmake', 'CMake/bin/cmake.exe'), ninja = find('ninja', 'Ninja/ninja.exe');
  const install = (id, brew) => windows ? `Install it with winget install ${id}, then open a new terminal.`
    : process.platform === 'darwin' ? `Install it with brew install ${brew}` : `Install the ${brew} package for your system.`;
  if (!cmake) throw new Stop('CMake 3.28 or newer was not found.', install('Kitware.CMake', 'cmake'));
  if (!ninja) throw new Stop('Ninja was not found.', install('Ninja-build.Ninja', 'ninja'));
  const toolchain = web ? findEmscripten(env) : null;
  if (web && !toolchain)
    throw new Stop('Emscripten was not found.', 'Install it once:', '  git clone https://github.com/emscripten-core/emsdk',
      ...(windows ? ['  cd emsdk', '  ./emsdk.bat install 7.0.5', '  ./emsdk.bat activate 7.0.5', 'Then in each new terminal: ./emsdk_env.bat (PowerShell: ./emsdk_env.ps1)']
        : ['  cd emsdk && ./emsdk install 7.0.5 && ./emsdk activate 7.0.5', 'Then in each new terminal: source ./emsdk_env.sh']));
  return { cmake, ninja, toolchain, env: building };
}

async function slang(env) {
  const name = windows ? 'slangc.exe' : 'slangc';
  const matches = (file) => {
    const { stdout, stderr } = spawnSync(file, ['-v'], { encoding: 'utf8' });
    return `${stdout}${stderr}`.includes(SLANG.version);
  };
  if (env.SLANGC) {
    if (!existsSync(env.SLANGC)) throw new Stop(`SLANGC names a missing file, ${env.SLANGC}.`);
    return env.SLANGC;
  }
  const installed = which('slangc', env);
  if (installed && matches(installed)) return installed;
  const folder = join(root, 'out/tools/slang-' + SLANG.version), ready = join(folder, 'bin', name);
  if (existsSync(ready)) return ready;
  const [file, hash] = SLANG.files[`${process.platform}-${process.arch}`] ?? [];
  if (!file) throw new Stop(`No Slang ${SLANG.version} download is listed for this system.`, 'Set SLANGC to a slangc you built.');
  const url = `https://github.com/shader-slang/slang/releases/download/v${SLANG.version}/slang-${SLANG.version}-${file}`;
  console.log(`Downloading the Slang ${SLANG.version} shader compiler into ${folder}`);
  let bytes;
  try {
    const reply = await fetch(url);
    if (!reply.ok) throw Error('HTTP ' + reply.status);
    bytes = Buffer.from(await reply.arrayBuffer());
  } catch (error) {
    throw new Stop(`Slang could not be downloaded. ${error.cause?.code ?? error.message}`, 'Check the connection and run this again,',
      `or unpack ${url}`, `into ${folder}`);
  }
  if (createHash('sha256').update(bytes).digest('hex') !== hash) throw new Stop('The Slang download does not match its known SHA-256. It was not used.', 'Run this again.');
  const partial = folder + '.partial';
  rmSync(partial, { recursive: true, force: true });
  mkdirSync(partial, { recursive: true });
  const archive = join(partial, file);
  writeFileSync(archive, bytes);
  // Windows and macOS ship bsdtar, which also reads zip files.
  const tar = windows ? join(env.SystemRoot ?? 'C:\\Windows', 'System32/tar.exe') : 'tar';
  if (spawnSync(tar, ['-xf', archive, '-C', partial], { stdio: 'inherit' }).status !== 0 || !existsSync(join(partial, 'bin', name)))
    throw new Stop('Slang could not be unpacked.', `Unpack ${url}`, `into ${folder}`);
  rmSync(archive);
  rmSync(folder, { recursive: true, force: true });
  renameSync(partial, folder);
  return ready;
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
  const tool = tools(options.web, process.env);
  const slangc = await slang(tool.env);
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
