// SPDX-License-Identifier: MIT
// Compile the file readers to WebAssembly and fetch the USD parser of three.js. Only a maintainer
// runs this: the results are in the repository, so importing a model needs Node and nothing else.
//   node packages/readers/build.mjs            Write scene.wasm, sky.wasm and three/USDCParser.js here.
//   node packages/readers/build.mjs --check    Build elsewhere and compare the bytes.
// Needs Emscripten 7.0.5 on the PATH. The sources are pinned and checked, and stay in out/tools.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

const here = import.meta.dirname, tools = resolve(here, '../../out/tools/readers');
export const EMSCRIPTEN = '7.0.5';
// The same files from two servers where there are two. The hashes decide, not the address.
export const SOURCES = Object.freeze({
  ufbx: { version: '0.25.0', addresses: [
    'https://raw.githubusercontent.com/ufbx/ufbx/29903ab594e6c569e41ec1bf683aff23a5356116/',
    'https://cdn.jsdelivr.net/gh/ufbx/ufbx@29903ab594e6c569e41ec1bf683aff23a5356116/',
  ], files: {
    'ufbx.c': 'fec0fc4fc19b5448bda73107a55ad3a64f84a05db87137f00d1cb06e77216f97',
    'ufbx.h': '8143498efaf5d79b78366e1c5017cf6a43302b0d3f80837d051530571ba9ce65',
    LICENSE: '0dd48ebadf52273c736256325c8f078c03c8bb4facee22a4122de0ad3f615391',
  } },
  openexr: { version: '3.4.19', addresses: ['https://codeload.github.com/AcademySoftwareFoundation/openexr/tar.gz/refs/tags/'], files: {
    'v3.4.19': 'edcab6ca8ccdf69ee8d3efe93f7e31744716c03102aa7497a000a1f22a250754',
  } },
  three: { version: '0.188.0', addresses: [
    'https://raw.githubusercontent.com/mrdoob/three.js/r188/examples/jsm/loaders/usd/',
    'https://cdn.jsdelivr.net/npm/three@0.188.0/examples/jsm/loaders/usd/',
  ], files: {
    'USDCParser.js': 'f3c2bf3ba4fb8764222f8d4fd341079b7015efc0b39d283d09759fd8ef2714ac',
  } },
});

async function fetchSource(name) {
  const { version, addresses, files } = SOURCES[name], folder = join(tools, `${name}-${version}`);
  mkdirSync(folder, { recursive: true });
  for (const [file, sha256] of Object.entries(files)) {
    const path = join(folder, file), right = (data) => createHash('sha256').update(data).digest('hex') === sha256;
    if (existsSync(path) && right(readFileSync(path))) continue;
    const problems = [];
    let data = null;
    for (const address of addresses) {
      try {
        const response = await fetch(address + file);
        if (!response.ok) throw new Error(`answered ${response.status}`);
        const bytes = Buffer.from(await response.arrayBuffer());
        if (!right(bytes)) throw new Error('is not the pinned file');
        data = bytes;
        break;
      } catch (error) {
        problems.push(`${address + file}: ${error.message}`);
      }
    }
    if (!data) throw new Error(`Could not fetch ${file}.\n${problems.join('\n')}`);
    writeFileSync(path, data);
  }
  return folder;
}

const COMMON = ['-Oz', '-DNDEBUG', '-sSTANDALONE_WASM', '--no-entry', '-sALLOW_MEMORY_GROWTH', '-sMAXIMUM_MEMORY=4GB', '-sFILESYSTEM=0'];
const compile = (tool, args) => execFileSync(process.platform === 'win32' ? tool + '.bat' : tool, args, { stdio: ['ignore', 'inherit', 'inherit'], shell: process.platform === 'win32' });

export async function build(out) {
  const version = execFileSync('emcc', ['--version'], { encoding: 'utf8', shell: process.platform === 'win32' });
  if (!version.includes(` ${EMSCRIPTEN} `)) throw new Error(`Build the readers with Emscripten ${EMSCRIPTEN}, not ${version.split('\n')[0]}`);
  mkdirSync(out, { recursive: true });
  mkdirSync(join(out, 'three'), { recursive: true });
  writeFileSync(join(out, 'three/USDCParser.js'), readFileSync(join(await fetchSource('three'), 'USDCParser.js')));
  const ufbx = await fetchSource('ufbx'), object = join(tools, 'ufbx.o');
  const leaveOut = ['STDIO', 'SUBDIVISION', 'TESSELLATION', 'GEOMETRY_CACHE', 'ERROR_STACK'].map((part) => '-DUFBX_NO_' + part);
  compile('emcc', ['-Oz', '-DNDEBUG', ...leaveOut, '-c', join(ufbx, 'ufbx.c'), '-o', object]);
  compile('em++', [...COMMON, ...leaveOut, '-std=c++23', '-fno-exceptions', '-fno-rtti', '-I', ufbx, join(here, 'scene.cpp'), object, '-o', join(out, 'scene.wasm')]);

  const openexr = await fetchSource('openexr'), root = join(openexr, `openexr-${SOURCES.openexr.version}`), config = join(openexr, 'config');
  if (!existsSync(root)) execFileSync('tar', ['xzf', join(openexr, 'v' + SOURCES.openexr.version), '-C', openexr]);
  mkdirSync(config, { recursive: true });
  const [major, minor, patch] = SOURCES.openexr.version.split('.');
  // What OpenEXR's own CMake files would write, for one thread and without High-Throughput JPEG 2000.
  writeFileSync(join(config, 'OpenEXRConfigInternal.h'), '#pragma once\n#define OPENEXR_USE_INTERNAL_DEFLATE 1\n');
  writeFileSync(join(config, 'OpenEXRConfig.h'), `#pragma once\n#define OPENEXR_VERSION_MAJOR ${major}\n#define OPENEXR_VERSION_MINOR ${minor}\n#define OPENEXR_VERSION_PATCH ${patch}\n#define OPENEXR_VERSION_EXTRA ""\n#define OPENEXR_EXPORT\n#define OPENEXR_HIDDEN\n`);
  for (const file of ['IlmThreadConfig.h', 'ImathConfig.h']) writeFileSync(join(config, file), '#pragma once\n');
  const core = join(root, 'src/lib/OpenEXRCore');
  const sources = readdirSync(core).filter((file) => file.endsWith('.c')).sort().map((file) => join(core, file));
  compile('emcc', [...COMMON, '-DILMTHREAD_THREADING_ENABLED=0', '-I', config, '-I', core, '-I', join(root, 'external/deflate'), join(here, 'sky.c'), ...sources, '-o', join(out, 'sky.wasm')]);
}

if (process.argv[1] && resolve(process.argv[1]) === import.meta.filename) {
  const check = process.argv.includes('--check'), out = check ? join(tools, 'check') : here;
  await build(out);
  for (const file of ['scene.wasm', 'sky.wasm', 'three/USDCParser.js']) {
    const made = readFileSync(join(out, file));
    if (check && !made.equals(readFileSync(join(here, file)))) throw new Error(`${file} is not what its sources give. Run node packages/readers/build.mjs`);
    console.log(file, made.length, 'bytes', createHash('sha256').update(made).digest('hex'));
  }
}
