// SPDX-License-Identifier: MIT
// What the tests that compile shaders find on this computer. Nothing is downloaded. Without one of its tools a test skips and
// says which. With RAYSYNAPSE_REQUIRE_SLANG=1, as in CI, it fails instead, so that no check is left out unnoticed.
import { findSlang, SLANG, which } from './toolchain.mjs';

const { env, platform } = process;
export const slangc = findSlang(env);
// The one that builds the engine comes first. Other compilers can be too old for the library of Visual Studio.
export const cxx = env.CXX || (platform === 'win32' ? ['cl', 'clang++'] : ['clang++', 'c++']).find(name => which(name, env));
const tools = { Slang: slangc, CMake: which('cmake', env), Ninja: which('ninja', env), 'C++': cxx };

/** False when the tools are there, or else the reason to skip. */
export function lacks(...names) {
  const missing = names.filter(name => !tools[name]);
  if (!missing.length) return false;
  const reason = `Missing ${missing.join(' and ')}. Put it on the path` + (missing.includes('Slang') ? `, or set SLANGC to Slang ${SLANG.version}` : '');
  if (env.RAYSYNAPSE_REQUIRE_SLANG === '1') throw Error(`RAYSYNAPSE_REQUIRE_SLANG=1 refuses to skip. ${reason}`);
  return reason;
}

/** The arguments with which `cxx` makes a program of one C++17 file. */
export const program = (source, binary) => /(?:^|[\\/])(?:cl|clang-cl)(?:\.exe)?$/i.test(cxx)
  ? ['/nologo', '/std:c++17', '/EHsc', '/O1', source, `/Fe:${binary}`, `/Fo:${binary}.obj`] : ['-std=c++17', '-O1', source, '-o', binary];
