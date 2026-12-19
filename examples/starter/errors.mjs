// SPDX-License-Identifier: MIT
// Stable problem codes for the starter tools, importer, build and players.
// docs/errors.md is generated directly from CODES so the guide and code never drift.
import { existsSync } from 'node:fs';
import { isAbsolute, join, resolve } from 'node:path';

export const CODES = Object.freeze({
  // CLI / usage
  'RS-CLI-OPTION': {
    category: 'CLI',
    summary: 'Unknown or malformed command option',
    cause: 'An unrecognised flag or out-of-range option value was passed to ./dev.',
    fix: 'Run ./dev help or ./dev list --json to see valid commands and flags.',
  },
  'RS-CLI-TARGET': {
    category: 'CLI',
    summary: 'Conflicting or unsupported player target',
    cause: 'Conflicting target flags (such as --windows with --web) were passed, or --windows was requested on a non-Windows host.',
    fix: 'Choose one of --windows, --web or --all (use --web on macOS and Linux).',
  },
  'RS-CLI-ARGUMENT': {
    category: 'CLI',
    summary: 'Missing or invalid positional argument',
    cause: 'A command did not receive a required argument (such as a folder for new, two PNGs for compare, or --input for shot).',
    fix: 'Supply the required arguments shown by ./dev help.',
  },

  // Setup / project / toolchain
  'RS-SETUP-CONFIG': {
    category: 'Setup',
    summary: 'Missing or invalid raysynapse.json',
    cause: 'raysynapse.json is absent, contains invalid JSON, or omits renderer.repository / renderer.revision.',
    fix: 'Run from the game folder and restore a valid raysynapse.json with title and renderer fields.',
  },
  'RS-SETUP-LOCAL-MISSING': {
    category: 'Setup',
    summary: 'Local renderer path in raysynapse.local.json not found',
    cause: 'raysynapse.local.json points to a folder that does not contain examples/starter/run.mjs.',
    fix: 'Update "renderer" in raysynapse.local.json or delete that file to use the pinned revision.',
  },
  'RS-SETUP-PIN-INVALID': {
    category: 'Setup',
    summary: 'Invalid or unknown pinned renderer revision',
    cause: 'renderer.revision is not a full 40-character commit hash, or the named branch/tag was not found in the repository.',
    fix: 'Run ./dev upgrade <commit-branch-or-tag> with a revision that exists in renderer.repository.',
  },
  'RS-SETUP-PIN-FETCH': {
    category: 'Setup',
    summary: 'Could not fetch or unpack pinned renderer',
    cause: 'git fetch or GitHub archive download failed, or the revision does not contain the starter tools.',
    fix: 'Check network access, verify renderer.repository, and ensure the pinned commit has been pushed.',
  },
  'RS-SETUP-NODE': {
    category: 'Setup',
    summary: 'Unsupported Node.js version',
    cause: 'Node.js is older than version 24.',
    fix: 'Install Node.js 24 LTS or newer from https://nodejs.org/.',
  },
  'RS-SETUP-GIT': {
    category: 'Setup',
    summary: 'git not found',
    cause: 'git is not on PATH when needed to restore or upgrade the pinned renderer.',
    fix: 'Install git from https://git-scm.com/ and reopen your terminal.',
  },
  'RS-SETUP-VS': {
    category: 'Setup',
    summary: 'Visual Studio C++ toolchain not found or incomplete',
    cause: 'Visual Studio 2022+ with Desktop development with C++ was not detected, or vcvars64.bat failed to configure the x64 environment.',
    fix: 'Install Visual Studio 2022 or newer with Desktop development with C++ from https://visualstudio.microsoft.com/downloads/ or pass --web.',
  },
  'RS-SETUP-CMAKE': {
    category: 'Setup',
    summary: 'CMake 3.28 or newer not found',
    cause: 'cmake is neither on PATH nor bundled in an installed Visual Studio.',
    fix: 'Install CMake 3.28+ (winget install Kitware.CMake on Windows, brew install cmake on macOS, or your package manager on Linux).',
  },
  'RS-SETUP-NINJA': {
    category: 'Setup',
    summary: 'Ninja build tool not found',
    cause: 'ninja is neither on PATH nor bundled in an installed Visual Studio.',
    fix: 'Install Ninja (winget install Ninja-build.Ninja on Windows, brew install ninja on macOS, or your package manager on Linux).',
  },
  'RS-SETUP-EMSCRIPTEN': {
    category: 'Setup',
    summary: 'Emscripten SDK not found',
    cause: 'EMSDK is unset and no emsdk installation was found on PATH, beside the checkout, or in the home directory.',
    fix: 'Install emsdk 7.0.5 (git clone https://github.com/emscripten-core/emsdk && emsdk install 7.0.5 && emsdk activate 7.0.5) and set EMSDK.',
  },
  'RS-SETUP-SLANG': {
    category: 'Setup',
    summary: 'Slang shader compiler missing or download failed',
    cause: 'SLANGC points to a missing file, slangc could not be downloaded or unpacked, or its SHA-256 did not match.',
    fix: 'Check SLANGC and network access, or download Slang 2026.24 from https://github.com/shader-slang/slang/releases/tag/v2026.24.',
  },
  'RS-SETUP-IMPORTER': {
    category: 'Setup',
    summary: 'Model importer packages not installed',
    cause: 'Installing @gltf-transform/core and pngjs in the renderer folder failed.',
    fix: 'Run pnpm install --frozen-lockfile in the renderer folder (install pnpm with npm install --global pnpm).',
  },
  'RS-SETUP-BROWSER': {
    category: 'Setup',
    summary: 'Headless browser (Playwright or Chromium) not available',
    cause: 'Playwright could not be loaded or its Chromium executable is not installed for headless WebGPU checks.',
    fix: 'Install playwright-core and Chromium (npx playwright install chromium) or set PLAYWRIGHT_PATH to an installed playwright/playwright-core folder.',
  },
  'RS-SETUP-PORT': {
    category: 'Setup',
    summary: 'Requested localhost port is already in use',
    cause: 'Another process is already listening on 127.0.0.1 at the chosen port.',
    fix: 'Pass --port 0 to pick a free port automatically, or stop the other server.',
  },
  'RS-SETUP-PROJECT-DIR': {
    category: 'Setup',
    summary: 'Invalid target folder for new project',
    cause: 'The target folder is inside the RaySynapse checkout, already contains files, or uses forbidden shell characters.',
    fix: 'Choose a new or empty folder outside the RaySynapse checkout without quotes, $, ; or %.',
  },

  // game.json and model import
  'RS-IMPORT-GAME-MISSING': {
    category: 'Import',
    summary: 'game.json is missing',
    cause: 'The project root does not contain game.json.',
    fix: 'Create game.json describing player.model and player.actions (see game.schema.json).',
  },
  'RS-IMPORT-GAME-JSON': {
    category: 'Import',
    summary: 'game.json is not valid JSON',
    cause: 'JSON.parse failed on game.json due to a syntax error.',
    fix: 'Fix the JSON syntax error in game.json and validate against game.schema.json.',
  },
  'RS-IMPORT-GAME-KEY': {
    category: 'Import',
    summary: 'Unknown or misspelt setting in game.json',
    cause: 'An object in game.json contains a property name that the importer does not accept.',
    fix: 'Remove or rename the offending key; check game.schema.json for allowed keys.',
  },
  'RS-IMPORT-GAME-VALUE': {
    category: 'Import',
    summary: 'Invalid value or range in game.json',
    cause: 'A setting in game.json has the wrong type, wrong array length, invalid filename, or out-of-range number.',
    fix: 'Adjust the value to match the type and range in game.schema.json.',
  },
  'RS-IMPORT-MODEL-MISSING': {
    category: 'Import',
    summary: 'Model named in game.json not found in models/',
    cause: 'player.model, scene.objects or materials references a .glb file that does not exist in models/ (matching is case-sensitive).',
    fix: 'Add the .glb file to models/ or update the filename in game.json to match an existing file.',
  },
  'RS-IMPORT-MODEL-INVALID': {
    category: 'Import',
    summary: 'GLB file is damaged or uses an unsupported feature',
    cause: 'The file in models/ is not a valid binary glTF (.glb), is truncated, has mirrored/singular transforms, non-triangle primitives, KTX2 without PNG/JPEG fallback, or mismatched texture mappings.',
    fix: 'Re-export the model from Blender as a clean glTF Binary (.glb) with applied transforms and triangle meshes.',
  },
  'RS-IMPORT-CLIP-MISSING': {
    category: 'Import',
    summary: 'Animation clip named in game.json not found in model',
    cause: 'player.actions references a clip name that does not exist in the player GLB (or the model has no playable animation).',
    fix: 'Rename the action in Blender and re-export, or update player.actions in game.json to one of the clips listed in the message.',
  },
  'RS-IMPORT-ACTION-MISSING': {
    category: 'Import',
    summary: 'Required GAME_ACTIONS entry missing from game.json',
    cause: 'CMakeLists.txt lists an action in GAME_ACTIONS that is absent or mistyped in player.actions of game.json.',
    fix: 'Add or rename the action under player.actions in game.json, or update GAME_ACTIONS in CMakeLists.txt together with main.cpp.',
  },
  'RS-IMPORT-MATERIAL-MISSING': {
    category: 'Import',
    summary: 'Material named in game.json not found in model',
    cause: 'materials in game.json overrides a material name that does not exist in that GLB (matching is case-sensitive).',
    fix: 'Use one of the model\'s material names listed in the error message.',
  },
  'RS-IMPORT-PUBLISH': {
    category: 'Import',
    summary: 'Failed to install imported model set',
    cause: 'A source file changed mid-import, an output path collided with a directory, or GAME_ACTIONS contained an invalid identifier.',
    fix: 'Fix the reported path conflict or GAME_ACTIONS entry and rerun ./dev build.',
  },

  // Build
  'RS-BUILD-CONFIGURE': {
    category: 'Build',
    summary: 'CMake configure failed',
    cause: 'cmake -S ... -B ... exited with a nonzero status.',
    fix: 'Inspect the first CMake error in CMakeLists.txt, or rerun with --clean if tools or folders moved.',
  },
  'RS-BUILD-CPP': {
    category: 'Build',
    summary: 'C++ compiler error',
    cause: 'The C++ compiler (MSVC or Emscripten/Clang) reported an error compiling a source or header file.',
    fix: 'Fix the C++ error at the reported file and line, then rerun ./dev check --json.',
  },
  'RS-BUILD-SHADER': {
    category: 'Build',
    summary: 'Slang surface shader compile error',
    cause: 'slangc rejected a .slang file under shaders/.',
    fix: 'Fix the Slang syntax or type error at the reported shader file and line, then rerun ./dev check --json.',
  },
  'RS-BUILD-LINK': {
    category: 'Build',
    summary: 'Linker error',
    cause: 'The linker reported unresolved symbols, duplicate definitions, or missing libraries.',
    fix: 'Fix the missing or conflicting symbol definition and check target_link_libraries in CMakeLists.txt.',
  },
  'RS-BUILD-FAILED': {
    category: 'Build',
    summary: 'Build step failed',
    cause: 'The build command exited with a nonzero status without a more specific compiler or importer diagnostic.',
    fix: 'Read the build output on stderr, fix the first error, and rerun (add --clean if stale build files remain).',
  },

  // Run / players
  'RS-RUN-START': {
    category: 'Run',
    summary: 'Player failed to start',
    cause: 'The native executable or browser page failed during startup or Game construction before drawing frame 1.',
    fix: 'Inspect the startup error message and verify built shaders, content files and graphics adapter.',
  },
  'RS-RUN-EXCEPTION': {
    category: 'Run',
    summary: 'Runtime exception during game execution',
    cause: 'The game threw a C++ std::exception or an unhandled browser page error during update() or draw().',
    fix: 'Fix the exception reported in message and rerun ./dev check --json.',
  },
  'RS-RUN-D3D12-DEBUG': {
    category: 'Run',
    summary: 'Direct3D 12 debug-layer validation message',
    cause: 'The D3D12 debug layer emitted a warning or error while running the Windows player with --debug.',
    fix: 'Inspect the D3D12 message ID and description; fix the invalid resource state, shader binding or draw call.',
  },
  'RS-RUN-WEBGPU-UNAVAILABLE': {
    category: 'Run',
    summary: 'Browser has no usable WebGPU adapter or device',
    cause: 'navigator.gpu is unavailable, the page is not in a secure context, no adapter was returned, or requestDevice() failed.',
    fix: 'Use desktop Chromium/Edge with hardware WebGPU enabled (graphics acceleration on, updated driver). RaySynapse browsers are WebGPU-only.',
  },
  'RS-RUN-WEBGPU-ERROR': {
    category: 'Run',
    summary: 'WebGPU validation error or device loss',
    cause: 'The WebGPU device emitted an uncapturederror event or lost the graphics device during execution.',
    fix: 'Inspect the WebGPU validation message, fix the shader/binding/pipeline issue, and rerun ./dev check --web --json.',
  },
  'RS-RUN-TIMEOUT': {
    category: 'Run',
    summary: 'Command timed out',
    cause: 'A build or player run did not finish within the configured timeout.',
    fix: 'Check for an infinite loop or stall in update()/draw(), or raise --timeout if a cold build needs longer.',
  },
  'RS-RUN-CRASH': {
    category: 'Run',
    summary: 'Player exited abnormally',
    cause: 'The player process exited with a nonzero code or signal without producing its expected report or frame.',
    fix: 'Run the player directly or under a debugger to inspect the crash.',
  },

  // Shot / input scripts
  'RS-SHOT-SCRIPT-READ': {
    category: 'Shot',
    summary: 'Could not read or parse input script',
    cause: 'The file passed to --input does not exist or the script text is not valid JSON.',
    fix: 'Pass a valid JSON file path or inline JSON array/object to --input.',
  },
  'RS-SHOT-SCRIPT-INVALID': {
    category: 'Shot',
    summary: 'Invalid input script structure, step or key name',
    cause: 'A script step has an unknown action, invalid key name, negative/non-finite duration, out-of-range stick/size, or invalid/duplicate shot name.',
    fix: 'Use valid steps (hold, press, wait, stick, look/pointer, shot) and key names from host/game.hpp (see docs/agents.md).',
  },
  'RS-SHOT-NO-OUTPUT': {
    category: 'Shot',
    summary: 'Expected screenshot or state file was not created',
    cause: 'A player finished without writing one of the PNG or JSON state files requested by the script.',
    fix: 'Check stderr and ensure the player rendered at least one frame and the output directory is writable.',
  },

  // Compare
  'RS-COMPARE-READ': {
    category: 'Compare',
    summary: 'Could not read PNG image',
    cause: 'One of the image paths passed to ./dev compare does not exist or is not a valid PNG file.',
    fix: 'Pass two existing PNG files produced by ./dev check, ./dev shot or --capture.',
  },
  'RS-COMPARE-SIZE': {
    category: 'Compare',
    summary: 'Images have different dimensions',
    cause: 'The two PNG files passed to ./dev compare do not have the same width and height.',
    fix: 'Capture both images at the same resolution (--size WxH or matching viewport) before comparing.',
  },
  'RS-COMPARE-DIFF': {
    category: 'Compare',
    summary: 'Images differ above --max-percent threshold',
    cause: 'The percentage of pixels exceeding --threshold was greater than --max-percent.',
    fix: 'Inspect the diff image (--out diff.png) and state JSON to verify whether the visual change was intended.',
  },

  // Package / serve
  'RS-PACKAGE-DLL': {
    category: 'Package',
    summary: 'Windows executable depends on a non-system DLL',
    cause: 'The built Windows executable imports a DLL that is not guaranteed to exist on Windows 10/11.',
    fix: 'Keep static MSVC runtime (CMAKE_MSVC_RUNTIME_LIBRARY) in CMakeLists.txt and bundle any third-party DLL beside the executable.',
  },
  'RS-PACKAGE-MISSING': {
    category: 'Package',
    summary: 'Required built file missing before packaging or serving',
    cause: 'dist/web or a file referenced by index.html / host.js (such as game.data or game.wasm) is missing.',
    fix: 'Run ./dev build (add --clean if files stay missing) and rerun ./dev package.',
  },
  'RS-PACKAGE-PATH': {
    category: 'Package',
    summary: 'Web player loads a site-root or nested runtime path',
    cause: 'index.html or host.js references a /rooted URL or nested directory instead of a sibling file beside index.html.',
    fix: 'Use relative paths to files placed directly beside index.html so the build works from any subfolder.',
  },
  'RS-PACKAGE-DEST': {
    category: 'Package',
    summary: 'Package destination conflict or interrupted backup',
    cause: 'dist/windows or dist/web is a file/link, or a .previous folder exists from an interrupted run.',
    fix: 'Inspect and recover or move the conflicting path in dist/ before running ./dev package again.',
  },
});

export function makeProblem(code, { stage, message, file, line, column, fix } = {}) {
  const entry = CODES[code];
  const problem = {
    code: entry ? code : 'RS-BUILD-FAILED',
    message: String(message ?? entry?.summary ?? 'Unknown error').trim(),
  };
  if (stage) problem.stage = stage;
  if (file) problem.file = String(file);
  if (Number.isInteger(line) && line >= 1) problem.line = line;
  if (Number.isInteger(column) && column >= 1) problem.column = column;
  const resolvedFix = fix ?? entry?.fix;
  if (resolvedFix) problem.fix = String(resolvedFix);
  return problem;
}

export function coded(error, code, extra = {}) {
  error.code = code;
  if (extra.stage) error.stage = extra.stage;
  if (extra.file) error.file = extra.file;
  if (extra.line) error.line = extra.line;
  if (extra.column) error.column = extra.column;
  if (extra.fix) error.fix = extra.fix;
  return error;
}

export class ProblemError extends Error {
  constructor(code, message, { stage, file, line, column, fix, steps = [] } = {}) {
    const hints = [fix, ...steps].filter(Boolean);
    super([message, ...hints.map((h) => '  ' + h)].join('\n'));
    this.summary = message;
    this.code = code;
    this.stage = stage;
    this.file = file;
    this.line = line;
    this.column = column;
    this.fix = fix ?? steps.join(' ') ?? CODES[code]?.fix;
    this.steps = steps;
  }
}

export function problemFromError(error, defaultStage = 'setup', defaultCode = 'RS-BUILD-FAILED') {
  const code = error?.code && CODES[error.code] ? error.code : defaultCode;
  const message = error?.summary ?? String(error?.message ?? error).split('\n')[0];
  const hint = error?.fix ?? (Array.isArray(error?.hints) && error.hints.length ? error.hints.join(' ') : undefined)
    ?? (Array.isArray(error?.steps) && error.steps.length ? error.steps.join(' ') : undefined);
  return makeProblem(code, {
    stage: error?.stage ?? defaultStage,
    message,
    file: error?.file,
    line: error?.line,
    column: error?.column,
    fix: hint,
  });
}

function resolveProjectFile(project, raw) {
  if (!raw) return undefined;
  const cleaned = raw.trim().replace(/^["']|["']$/g, '');
  if (!cleaned) return undefined;
  if (isAbsolute(cleaned)) return resolve(cleaned);
  if (project) {
    const candidate = resolve(project, cleaned);
    if (existsSync(candidate)) return candidate;
    return candidate;
  }
  return cleaned;
}

// Parse build output (Ninja + MSVC + Emscripten/Clang + Slang + import.mjs + publish.mjs)
// into structured problems and the owning stage ('import' or 'build').
export function parseBuildProblems(output, project = '') {
  const text = String(output ?? '').replaceAll('\r\n', '\n').replaceAll('\r', '\n');
  const lines = text.split('\n');
  const problems = [];
  const seen = new Set();
  const push = (problem) => {
    const key = `${problem.code}|${problem.file ?? ''}|${problem.line ?? ''}|${problem.message}`;
    if (seen.has(key)) return;
    seen.add(key);
    problems.push(problem);
  };

  // 1. Explicit importer/publisher failures (may occur inside CMake/Ninja custom commands).
  for (let i = 0; i < lines.length; ++i) {
    const line = lines[i].trim();
    if (!line) continue;
    // Direct tag emitted by import.mjs / publish.mjs if present, or recognised prose.
    const importMatch = /^(models\/[^\s]+\.glb)\s+(?:was not|could not be) imported\.\s*(.*)$/i.exec(line);
    if (importMatch) {
      const modelFile = resolveProjectFile(project, importMatch[1]);
      const detail = [importMatch[2], lines[i + 1]?.trim(), lines[i + 2]?.trim()].filter((l) => l && !/^(FAILED:|ninja:|\[\d+\/\d+\]|The last working)/.test(l));
      const joined = detail.join(' ');
      const code = /has no clip named|has no animation the game can play/i.test(joined) ? 'RS-IMPORT-CLIP-MISSING' : 'RS-IMPORT-MODEL-INVALID';
      push(makeProblem(code, {
        stage: 'import',
        file: modelFile,
        message: joined || line,
        fix: detail.at(-1) || CODES[code].fix,
      }));
      continue;
    }
    if (/^game\.json cannot be used\.\s*(.*)$/i.test(line)) {
      const msg = line.replace(/^game\.json cannot be used\.\s*/i, '').trim();
      const follow = [];
      for (let j = i + 1; j < Math.min(i + 5, lines.length); ++j) {
        const next = lines[j].trim();
        if (!next || /^(FAILED:|ninja:|\[\d+\/\d+\]|The last working)/.test(next)) break;
        follow.push(next);
      }
      const all = [msg, ...follow].join(' ');
      let code = 'RS-IMPORT-GAME-VALUE';
      if (/is missing/i.test(all)) code = 'RS-IMPORT-GAME-MISSING';
      else if (/not valid JSON/i.test(all)) code = 'RS-IMPORT-GAME-JSON';
      else if (/has no setting named/i.test(all)) code = 'RS-IMPORT-GAME-KEY';
      else if (/plays .* on .* has (?:only|no actions)/i.test(all)) code = 'RS-IMPORT-ACTION-MISSING';
      else if (/has no material named/i.test(all)) code = 'RS-IMPORT-MATERIAL-MISSING';
      else if (/names .* but models\//i.test(all)) code = 'RS-IMPORT-MODEL-MISSING';
      else if (/GAME_ACTIONS/i.test(all)) code = 'RS-IMPORT-PUBLISH';
      push(makeProblem(code, {
        stage: 'import',
        file: resolveProjectFile(project, 'game.json'),
        message: msg || line,
        fix: follow.join(' ') || CODES[code].fix,
      }));
      continue;
    }
  }
  if (problems.length) return { stage: 'import', problems };

  // 2. Slang shader errors:
  //   error[E20001]: unexpected token
  //     --> D:/game/shaders/toon.slang:20:9
  // or:
  //   D:/game/shaders/toon.slang(20): error 20001: ...
  for (let i = 0; i < lines.length; ++i) {
    const line = lines[i];
    const slangArrow = /^\s*-->\s*(.+?\.slang):(\d+)(?::(\d+))?\s*$/i.exec(line);
    if (slangArrow) {
      let msg = 'Shader compilation failed';
      for (let j = i - 1; j >= Math.max(0, i - 3); --j) {
        if (/\berror\b/i.test(lines[j])) {
          msg = lines[j].trim();
          break;
        }
      }
      push(makeProblem('RS-BUILD-SHADER', {
        stage: 'build',
        file: resolveProjectFile(project, slangArrow[1]),
        line: Number(slangArrow[2]),
        column: slangArrow[3] ? Number(slangArrow[3]) : undefined,
        message: msg,
      }));
      continue;
    }
    const slangParen = /^\s*(.+?\.slang)\((\d+)(?:,(\d+))?\)\s*:\s*(?:fatal )?error\s*[^:]*:\s*(.+)$/i.exec(line);
    if (slangParen) {
      push(makeProblem('RS-BUILD-SHADER', {
        stage: 'build',
        file: resolveProjectFile(project, slangParen[1]),
        line: Number(slangParen[2]),
        column: slangParen[3] ? Number(slangParen[3]) : undefined,
        message: slangParen[4].trim(),
      }));
      continue;
    }
    const slangColon = /^\s*(.+?\.slang):(\d+)(?::(\d+))?\s*:\s*(?:fatal )?error\s*[^:]*:\s*(.+)$/i.exec(line);
    if (slangColon) {
      push(makeProblem('RS-BUILD-SHADER', {
        stage: 'build',
        file: resolveProjectFile(project, slangColon[1]),
        line: Number(slangColon[2]),
        column: slangColon[3] ? Number(slangColon[3]) : undefined,
        message: slangColon[4].trim(),
      }));
      continue;
    }
  }
  if (problems.length) return { stage: 'build', problems };

  // 3. C++ compiler errors: MSVC and Clang/Emscripten.
  for (const line of lines) {
    // MSVC: D:\game\main.cpp(70): error C2065: ...  or  main.cpp(70,12): error C2065: ...
    const msvc = /^\s*(.+?\.(?:cpp|hpp|h|cc|cxx|c|ixx))\((\d+)(?:,(\d+))?\)\s*:\s*(?:fatal )?error\s+([A-Z]\d+)\s*:\s*(.+)$/i.exec(line);
    if (msvc) {
      push(makeProblem('RS-BUILD-CPP', {
        stage: 'build',
        file: resolveProjectFile(project, msvc[1]),
        line: Number(msvc[2]),
        column: msvc[3] ? Number(msvc[3]) : undefined,
        message: `${msvc[4]}: ${msvc[5].trim()}`,
      }));
      continue;
    }
    // Clang / Emscripten / GCC: D:/game/main.cpp:70:25: error: ...
    const clang = /^\s*(.+?\.(?:cpp|hpp|h|cc|cxx|c|ixx)):(\d+):(\d+):\s*(?:fatal )?error:\s*(.+)$/i.exec(line);
    if (clang) {
      push(makeProblem('RS-BUILD-CPP', {
        stage: 'build',
        file: resolveProjectFile(project, clang[1]),
        line: Number(clang[2]),
        column: Number(clang[3]),
        message: clang[4].trim(),
      }));
      continue;
    }
    // Linker errors (MSVC LNK / wasm-ld / lld)
    const linker = /\b(?:LNK\d{4}|wasm-ld|lld|undefined symbol)\b.*$/i.exec(line);
    if (linker && /\berror\b/i.test(line)) {
      push(makeProblem('RS-BUILD-LINK', {
        stage: 'build',
        message: line.trim(),
      }));
    }
  }
  if (problems.length) return { stage: 'build', problems };

  // 4. CMake configure errors
  const cmakeError = /CMake Error at ([^:]+):(\d+)[^]*?:\s*\n\s*(.+)/m.exec(text);
  if (cmakeError) {
    push(makeProblem('RS-BUILD-CONFIGURE', {
      stage: 'build',
      file: resolveProjectFile(project, cmakeError[1]),
      line: Number(cmakeError[2]),
      message: cmakeError[3].trim(),
    }));
    return { stage: 'build', problems };
  }

  // Fallback generic build error with the most informative trimmed line.
  const firstError = lines.map((l) => l.trim()).find((l) => /\berror\b/i.test(l) && !l.startsWith('FAILED:'));
  push(makeProblem('RS-BUILD-FAILED', {
    stage: 'build',
    message: firstError || 'The build failed. Read stderr for the full log.',
  }));
  return { stage: 'build', problems };
}

// Generate docs/errors.md directly from CODES.
export function renderErrorsDoc() {
  const lines = [
    '# Error codes',
    '',
    'Generated from [`examples/starter/errors.mjs`](../examples/starter/errors.mjs). Every problem reported by `./dev check`, `./dev shot`, `./dev compare`, `./dev doctor`, `./dev build`, `./dev package`, `./dev serve`, `./dev upgrade`, `./dev new` and the model importer uses one of these stable codes.',
    '',
    'In `--json` mode each entry in `problems` has the shape:',
    '',
    '```json',
    '{',
    '  "code": "RS-IMPORT-CLIP-MISSING",',
    '  "stage": "import",',
    '  "message": "models/robot.glb has no clip named \\"Walk\\" for the action \\"walk\\".",',
    '  "file": "/abs/path/to/models/robot.glb",',
    '  "fix": "Fix the action name in Blender and export again, or change \\"player.actions\\" in game.json."',
    '}',
    '```',
    '',
    '`file`, `line`, `column`, `stage` and `fix` are included whenever known. Messages name the offending file, asset or setting.',
    '',
  ];
  const categories = [...new Set(Object.values(CODES).map((entry) => entry.category))];
  for (const category of categories) {
    lines.push(`## ${category}`, '', '| Code | Cause | Fix |', '| --- | --- | --- |');
    for (const [code, entry] of Object.entries(CODES)) {
      if (entry.category !== category) continue;
      const esc = (s) => s.replaceAll('|', '\\|');
      lines.push(`| \`${code}\` | ${esc(entry.cause)} | ${esc(entry.fix)} |`);
    }
    lines.push('');
  }
  return lines.join('\n');
}
