// SPDX-License-Identifier: MIT
// Source emsdk_env.sh before calling this script. It uses only an already
// populated checkout-local cache and never downloads a toolchain or port.
//   node examples/kit-check/upscaling/build-replay.mjs
//   node examples/kit-check/upscaling/build-replay.mjs --link
// The link step compiles/checks all 18 WGSL programs before embedding them. No GPU is used.
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';

const root = resolve(import.meta.dirname, '../../..');
const out = resolve(root, 'out/upscaling-1c');
const localPort = resolve(root, 'out/em-cache/ports/emdawnwebgpu/emdawnwebgpu_pkg/emdawnwebgpu.port.py');
const glm = [process.env.GLM_SOURCE, ...['core', 'portable'].map(name => resolve(root, `out/${name}/_deps/glm-src`))]
  .find(path => path && existsSync(resolve(path, 'glm/glm.hpp')));
const link = process.argv.includes('--link');
if (process.argv.slice(2).some(arg => arg !== '--link')) throw new Error('Usage: build-replay.mjs [--link]');
if (!glm) throw new Error('Missing GLM. Configure the repository in out/core or set GLM_SOURCE; no download attempted');
if (!existsSync(localPort)) throw new Error(`Missing cached Dawn port: ${localPort}; no download attempted`);
mkdirSync(resolve(out, 'tmp'), { recursive: true });
const env = { ...process.env, EMSDK_QUIET: '1', EM_CACHE: resolve(root, 'out/em-cache'), EM_FROZEN_CACHE: '1',
  EMCC_CORES: '1', EMCC_TEMP_DIR: resolve(out, 'tmp'), TMPDIR: resolve(out, 'tmp'),
  PYTHONDONTWRITEBYTECODE: '1', NODE_COMPILE_CACHE: resolve(out, 'node-cache') };
const started = performance.now(), records = [];
function run(name, command, args, extraEnv = {}) {
  const step = performance.now();
  const remaining = Math.floor(295000 - (step - started));
  if (remaining <= 0) throw new Error('Replay build exceeded its five-minute command budget');
  const result = spawnSync(command, args, { cwd: out, encoding: 'utf8', timeout: remaining,
    maxBuffer: 8 * 1024 * 1024, env: { ...env, ...extraEnv } });
  const log = `${result.stdout || ''}${result.stderr || ''}${result.error ? `${result.error}\n` : ''}`;
  writeFileSync(resolve(out, `replay-${name}.log`), log);
  process.stdout.write(log);
  records.push({ name, command, args, milliseconds: performance.now() - step, exit: result.status, signal: result.signal });
  writeFileSync(resolve(out, link ? 'replay-link.json' : 'replay-compile.json'), JSON.stringify(records, null, 2) + '\n');
  console.log(`Replay ${name} exit=${result.status} signal=${result.signal || 'none'} milliseconds=${records.at(-1).milliseconds.toFixed(1)}`);
  if (result.status !== 0 || result.error) process.exit(result.status || 1);
}
const args = ['-std=c++23', '-O2', '-fexceptions', '-Wall', '-Wextra', '-Wpedantic',
  `--use-port=${localPort}:opt_level=2`, '-Wno-missing-designated-field-initializers', '-isystem', glm];
if (link) {
  const compiler = process.env.SLANGC || resolve(root, 'out/tools/slang-2026.24/bin', process.platform === 'win32' ? 'slangc.exe' : 'slangc');
  if (!existsSync(compiler)) throw new Error(`Missing local Slang compiler: ${compiler}; no download attempted`);
  run('contracts', process.execPath, ['--test', resolve(root, 'tools/upscaling.test.mjs')],
    { SLANGC: compiler, UPSCALING_WGSL_DIR: '', UPSCALING_WGSL_OUT: resolve(out, 'shaders') });
  args.push('replay.test.o', 'recorded.o', 'plan.o', 'scene-pass.o', '--preload-file', 'shaders@/upscaling',
    '-sMODULARIZE=1', '-sEXPORT_ES6=1', '-sALLOW_MEMORY_GROWTH=1', '-sMAXIMUM_MEMORY=268435456', '-sEXIT_RUNTIME=1',
    '-sASSERTIONS=1', '-sENVIRONMENT=web', '-o', 'upscaling-replay.mjs');
} else {
  args.push('-c', ...['examples/kit-check/upscaling/replay.test.cpp', 'examples/kit-check/upscaling/recorded.cpp',
    'raysynapse/device/upscaling/plan.cpp', 'raysynapse/device/webgpu/scene-pass.cpp'].map(file => resolve(root, file)));
}
run(link ? 'link' : 'compile', 'em++', args);
