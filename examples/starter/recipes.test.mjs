// Validate docs/recipes/ budgets, structure, game.json blocks, and compile every C++ and Slang
// recipe against raysynapse/ + examples/starter/template/ on both Windows (MSVC) and Emscripten (WebGPU).
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { copyFileSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';

import { readGame } from './import.mjs';
import { comparePngFiles } from './compare.mjs';
import { createProject } from './create.mjs';
import { runDoctor } from './agent.mjs';
import { findBrowser, launchArgs, detectSoftwareAdapter } from './browser.mjs';
import { serveFolder } from './package.mjs';
import { diffStateKeys, stateExample } from './schema-validate.mjs';
import { compileScript } from './script.mjs';
import { activate, findEmscripten, findSlang, findVisualStudio, which } from '../../tools/toolchain.mjs';
import trackFiles, { playerReady, remainingPlayerTime, testGroups } from '../../tools/run-tests.mjs';

const root = resolve(import.meta.dirname, '../..');
const recipesDir = join(root, 'docs/recipes');
const templateDir = join(root, 'examples/starter/template');

function temporary(t, prefix = 'recipes-') {
  const dir = mkdtempSync(join(tmpdir(), prefix));
  t.after(() => rmSync(dir, { recursive: true, force: true, maxRetries: 5 }));
  return dir;
}

export function loadRecipes() {
  const files = readdirSync(recipesDir)
    .filter((f) => f.endsWith('.md') && f !== 'index.md')
    .sort();
  return files.map((file) => {
    const raw = readFileSync(join(recipesDir, file), 'utf8').replace(/\r\n/g, '\n');
    const lines = raw.trimEnd().split('\n');
    const blocks = [];
    const rx = /^```([a-zA-Z0-9_-]*)\n([\s\S]*?)^```/gm;
    for (const m of raw.matchAll(rx)) {
      blocks.push({ lang: m[1].toLowerCase(), code: m[2] });
    }
    return { id: file.replace(/\.md$/, ''), file, raw, lines, blocks };
  });
}

function findCachedGlm() {
  const candidates = [
    join(root, 'out/core/_deps/glm-src'),
    join(root, 'out/portable/_deps/glm-src'),
    join(root, 'out/recipes-windows/_deps/glm-src'),
    join(root, 'out/recipes-web/_deps/glm-src'),
  ];
  return candidates.find((p) => existsSync(join(p, 'CMakeLists.txt'))) ?? null;
}

function writeRecipeProject(projectDir, recipes, { brokenCpp = false, brokenSlang = false } = {}) {
  mkdirSync(projectDir, { recursive: true });
  const enginePath = join(root, 'raysynapse').replaceAll('\\', '/');
  const templatePath = templateDir.replaceAll('\\', '/');

  const cppFiles = [];
  const slangShaders = [];
  let idx = 0;
  for (const r of recipes) {
    let part = 0;
    for (const b of r.blocks) {
      if (b.lang === 'cpp' || b.lang === 'c++') {
        const name = `r${String(++idx).padStart(2, '0')}_${r.id.replace(/[^a-z0-9]/gi, '_')}_${part++}.cpp`;
        writeFileSync(join(projectDir, name), b.code, 'utf8');
        cppFiles.push(name);
      } else if (b.lang === 'slang') {
        const shaderName = `recipe_${r.id.replace(/[^a-z0-9]/gi, '_')}_${part++}`;
        const fileName = `${shaderName}.slang`;
        writeFileSync(join(projectDir, fileName), b.code, 'utf8');
        slangShaders.push({ name: shaderName, file: fileName });
      }
    }
  }
  if (brokenCpp) {
    writeFileSync(
      join(projectDir, 'broken_negative_control.cpp'),
      '#include <raysynapse/stage/stage.hpp>\nvoid broken(raysynapse::stage::Stage& s) { s.nonExistentRecipeMethod(); }\n',
      'utf8',
    );
    cppFiles.push('broken_negative_control.cpp');
  }
  if (brokenSlang) {
    writeFileSync(
      join(projectDir, 'broken_negative_control.slang'),
      'void materialSurface(MaterialInput i, inout MaterialSurface s) {}\nfloat3 materialColor(MaterialInput i, MaterialSurface s, float3 v, float3 l) { return doesNotExistIdentifier; }\n',
      'utf8',
    );
    slangShaders.push({ name: 'broken_neg', file: 'broken_negative_control.slang' });
  }

  writeFileSync(join(projectDir, 'stub_main.cpp'), 'int main() { return 0; }\n', 'utf8');
  const stageCalls = slangShaders
    .map((s) => `raysynapse_stage_material(recipe_shaders NAME ${s.name} SOURCE ${s.file})`)
    .join('\n');
  const objBlock = cppFiles.length ? `
add_library(all_recipes OBJECT ${cppFiles.join(' ')})
target_compile_features(all_recipes PRIVATE cxx_std_23)
target_include_directories(all_recipes PRIVATE "${templatePath}")
target_link_libraries(all_recipes PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::shaping RaySynapse::sound RaySynapse::input RaySynapse::save RaySynapse::physics RaySynapse::navigation RaySynapse::assets-stream)
` : '';

  const cmake = `cmake_minimum_required(VERSION 3.28)
project(RecipeCheck LANGUAGES CXX)
set(BUILD_TESTING OFF)
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_SHAPING ON)
set(RAYSYNAPSE_BUILD_SOUND ON)
set(RAYSYNAPSE_BUILD_INPUT ON)
set(RAYSYNAPSE_BUILD_SAVE ON)
set(RAYSYNAPSE_BUILD_PHYSICS ON)
set(RAYSYNAPSE_BUILD_NAVIGATION ON)
set(RAYSYNAPSE_BUILD_MATERIALS ON)
add_subdirectory("${enginePath}" raysynapse)
${objBlock}
add_executable(recipe_shaders stub_main.cpp)
target_compile_features(recipe_shaders PRIVATE cxx_std_23)
${stageCalls}
`;
  writeFileSync(join(projectDir, 'CMakeLists.txt'), cmake, 'utf8');
  return { cppFiles, slangShaders };
}

test('recipe groups run each check once and keep both compilers, both players and loading separate', () => {
  const file = join(import.meta.dirname, 'recipes.test.mjs');
  const groups = testGroups(['other.test.mjs', file], root);
  assert.deepEqual(groups.shift(), { files: ['other.test.mjs'] });
  assert.deepEqual(testGroups([]), []);
  assert.equal(groups.length, 6);
  assert.equal(groups.filter(g => g.player).length, 2);
  const names = [...readFileSync(file, 'utf8').matchAll(/^test\('([^']+)'/gm)].map(m => m[1]);
  const assigned = new Set();
  for (const name of [...names, 'a new recipe assertion']) {
    const selected = groups.filter(g => g.match ? new RegExp(g.match).test(name) : !new RegExp(g.skip).test(name));
    assert.equal(selected.length, 1, name);
    assert.deepEqual(selected[0].files, [file]);
    if (selected[0].match) {
      assert(!assigned.has(selected[0]), name);
      assigned.add(selected[0]);
    }
  }
  assert.equal(assigned.size, 5);
});

test('only the first report of a player passing half the recipes starts a second bounded period', async () => {
  const event = message => ({ type: 'test:stdout', data: { message } });
  const report = await Array.fromAsync(trackFiles([event('building'), event(`running\r\n${playerReady}\r\n`)]));
  assert.equal(report.length, 1);
  assert.match(report[0], /^READY\t\d+\n$/);
  assert.equal(remainingPlayerTime('START\tfile\n', 100, 110), 0);
  const log = 'READY\t40\nREADY\t95\n';
  assert.equal(remainingPlayerTime(log, 100, 110), 30);
  assert.equal(remainingPlayerTime(log, 100, 141), 0);
  assert.equal(remainingPlayerTime(log, 100, 20), 100);
});

test('docs/recipes/ meets count (>= 25), <= 60 line budget, sections, index, game.json and shot-script validation', (t) => {
  const recipes = loadRecipes();
  assert(recipes.length >= 25, `Expected >= 25 recipes (20 core + 4 merged features + pickup), got ${recipes.length}`);

  const indexMd = readFileSync(join(recipesDir, 'index.md'), 'utf8');
  let cppCount = 0;
  let jsonCount = 0;
  let slangCount = 0;
  let shotScriptCount = 0;
  const jsonCheckDir = temporary(t, 'recipes-json-');

  for (const r of recipes) {
    assert(r.lines.length <= 60, `${r.file} has ${r.lines.length} lines (budget <= 60)`);
    assert(r.lines[0].startsWith('# '), `${r.file} must start with # Title`);
    assert(r.raw.includes('## What you should see'), `${r.file} missing "## What you should see"`);
    assert(r.raw.includes('## Likely mistakes'), `${r.file} missing "## Likely mistakes"`);
    const mistakesSection = r.raw.split('## Likely mistakes')[1] ?? '';
    const bullets = mistakesSection.split('\n').filter((l) => l.trim().startsWith('- '));
    assert(bullets.length >= 2, `${r.file} needs at least 2 likely mistakes, got ${bullets.length}`);
    assert(r.blocks.length >= 1, `${r.file} has no fenced code block`);
    assert(indexMd.includes(`(${r.file})`), `docs/recipes/index.md does not link ${r.file}`);

    let recipeCompiled = 0;
    for (const b of r.blocks) {
      if (b.lang === 'cpp' || b.lang === 'c++') { ++cppCount; ++recipeCompiled; }
      else if (b.lang === 'slang') { ++slangCount; ++recipeCompiled; }
      else if (b.lang === 'json') {
        ++jsonCount;
        // Validate against readGame() (same validator synced with game.schema.json)
        writeFileSync(join(jsonCheckDir, 'game.json'), b.code, 'utf8');
        readGame(jsonCheckDir);
      } else if (b.lang === 'sh' || b.lang === 'bash') {
        for (const m of b.code.matchAll(/--input\s+'([^']+)'/g)) {
          compileScript(JSON.parse(m[1]));
          ++shotScriptCount;
        }
      }
    }
    // Assert per recipe that every recipe has at least one compiled C++ or Slang block.
    assert(recipeCompiled >= 1, `${r.file} has no compiled C++ or Slang block`);
  }
  assert(cppCount >= recipes.length, `Expected >= ${recipes.length} C++ recipe blocks, got ${cppCount}`);
  assert(jsonCount >= 1, 'Expected at least 1 game.json recipe block');
  assert(slangCount >= 1, 'Expected at least 1 Slang shader recipe block');
  assert(shotScriptCount >= 1, 'Expected at least 1 validated --input shot script in recipes (pickup.md)');

  // Negative control: invalid game.json key must be rejected by readGame().
  writeFileSync(join(jsonCheckDir, 'game.json'), JSON.stringify({ player: { model: 'robot.glb' }, notAValidKey: 1 }), 'utf8');
  assert.throws(() => readGame(jsonCheckDir));
});

test('all recipes compile as separate translation units on Windows (MSVC) with Slang and negative controls', async (t) => {
  if (process.platform !== 'win32') {
    t.skip('Windows MSVC recipe build runs on win32');
    return;
  }
  const studio = findVisualStudio(process.env);
  if (!studio) {
    t.skip('Visual Studio not found');
    return;
  }
  const env = await activate(process.env);
  const cmake = which('cmake', env);
  const ninja = which('ninja', env);
  const slang = findSlang(env);
  if (!cmake || !ninja) {
    t.skip('cmake or ninja not found');
    return;
  }

  const recipes = loadRecipes();
  const work = temporary(t, 'recipes-win-');
  const srcDir = join(work, 'src');
  const buildDir = join(work, 'build');
  const { cppFiles, slangShaders } = writeRecipeProject(srcDir, recipes);
  const expectedCpp = recipes.reduce((n, r) => n + r.blocks.filter((b) => b.lang === 'cpp' || b.lang === 'c++').length, 0);
  assert.equal(cppFiles.length, expectedCpp);
  assert(cppFiles.length >= recipes.length);

  const glm = findCachedGlm();
  const cfgArgs = [
    '-S', srcDir, '-B', buildDir, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
    ...(glm ? [`-DFETCHCONTENT_SOURCE_DIR_GLM=${glm.replaceAll('\\', '/')}`] : []),
    ...(slang ? [`-DSLANG_COMPILER=${slang.replaceAll('\\', '/')}`] : []),
  ];
  const cfg = spawnSync(cmake, cfgArgs, { env, encoding: 'utf8', windowsHide: true, timeout: 540000 });
  assert.equal(cfg.status, 0, `Windows CMake configure failed:\n${cfg.stdout}\n${cfg.stderr}`);

  const build = spawnSync(cmake, ['--build', buildDir, '--target', 'all_recipes', '--parallel', '2'], {
    env, encoding: 'utf8', windowsHide: true, timeout: 540000,
  });
  assert.equal(build.status, 0, `Windows recipe C++ compilation failed:\n${build.stdout}\n${build.stderr}`);

  if (slang && slangShaders.length) {
    const sh = spawnSync(cmake, ['--build', buildDir, '--target', 'recipe_shaders', '--parallel', '2'], {
      env, encoding: 'utf8', windowsHide: true, timeout: 540000,
    });
    assert.equal(sh.status, 0, `Windows Slang recipe compilation failed:\n${sh.stdout}\n${sh.stderr}`);
  }

  // Negative control: broken C++ snippet must fail compilation under the exact same build.
  const negDir = join(work, 'neg-cpp');
  const negBuild = join(work, 'neg-cpp-build');
  writeRecipeProject(negDir, [], { brokenCpp: true });
  const negCfg = spawnSync(cmake, [
    '-S', negDir, '-B', negBuild, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
    ...(glm ? [`-DFETCHCONTENT_SOURCE_DIR_GLM=${glm.replaceAll('\\', '/')}`] : []),
    ...(slang ? [`-DSLANG_COMPILER=${slang.replaceAll('\\', '/')}`] : []),
  ], { env, encoding: 'utf8', windowsHide: true, timeout: 540000 });
  assert.equal(negCfg.status, 0, negCfg.stderr);
  const negCompile = spawnSync(cmake, ['--build', negBuild, '--target', 'all_recipes', '--parallel', '2'], {
    env, encoding: 'utf8', windowsHide: true, timeout: 540000,
  });
  assert.notEqual(negCompile.status, 0, 'Negative control broken C++ recipe unexpectedly compiled!');

  if (slang) {
    const negSlangDir = join(work, 'neg-slang');
    const negSlangBuild = join(work, 'neg-slang-build');
    writeRecipeProject(negSlangDir, [], { brokenSlang: true });
    const nsCfg = spawnSync(cmake, [
      '-S', negSlangDir, '-B', negSlangBuild, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
      ...(glm ? [`-DFETCHCONTENT_SOURCE_DIR_GLM=${glm.replaceAll('\\', '/')}`] : []),
      `-DSLANG_COMPILER=${slang.replaceAll('\\', '/')}`,
    ], { env, encoding: 'utf8', windowsHide: true, timeout: 540000 });
    assert.equal(nsCfg.status, 0, nsCfg.stderr);
    const nsBuild = spawnSync(cmake, ['--build', negSlangBuild, '--target', 'recipe_shaders', '--parallel', '2'], {
      env, encoding: 'utf8', windowsHide: true, timeout: 540000,
    });
    assert.notEqual(nsBuild.status, 0, 'Negative control broken Slang recipe unexpectedly compiled!');
  }
});

test('all recipes compile as separate translation units on Emscripten (WebGPU) with Slang and a negative control', async (t) => {
  const emscripten = findEmscripten(process.env);
  if (!emscripten) {
    t.skip('Emscripten not found (set EMSDK to compile recipes for WebGPU)');
    return;
  }
  const env = await activate(process.env);
  const cmake = which('cmake', env);
  const ninja = which('ninja', env);
  const slang = findSlang(env);
  if (!cmake || !ninja) {
    t.skip('cmake or ninja not found');
    return;
  }
  const toolchain = join(emscripten, 'cmake/Modules/Platform/Emscripten.cmake').replaceAll('\\', '/');

  const recipes = loadRecipes();
  const work = temporary(t, 'recipes-web-');
  const srcDir = join(work, 'src');
  const buildDir = join(work, 'build');
  const { cppFiles, slangShaders } = writeRecipeProject(srcDir, recipes);
  const expectedCpp = recipes.reduce((n, r) => n + r.blocks.filter((b) => b.lang === 'cpp' || b.lang === 'c++').length, 0);
  assert.equal(cppFiles.length, expectedCpp);
  assert(cppFiles.length >= recipes.length);

  const glm = findCachedGlm();
  const cfgArgs = [
    '-S', srcDir, '-B', buildDir, '-G', 'Ninja',
    `-DCMAKE_TOOLCHAIN_FILE=${toolchain}`,
    '-DCMAKE_BUILD_TYPE=Release',
    ...(glm ? [`-DFETCHCONTENT_SOURCE_DIR_GLM=${glm.replaceAll('\\', '/')}`] : []),
    ...(slang ? [`-DSLANG_COMPILER=${slang.replaceAll('\\', '/')}`] : []),
  ];
  const cfg = spawnSync(cmake, cfgArgs, { env, encoding: 'utf8', windowsHide: true, timeout: 540000 });
  assert.equal(cfg.status, 0, `Emscripten CMake configure failed:\n${cfg.stdout}\n${cfg.stderr}`);

  const build = spawnSync(cmake, ['--build', buildDir, '--target', 'all_recipes', '--parallel', '2'], {
    env, encoding: 'utf8', windowsHide: true, timeout: 540000,
  });
  assert.equal(build.status, 0, `Emscripten recipe C++ compilation failed:\n${build.stdout}\n${build.stderr}`);

  if (slang && slangShaders.length) {
    const sh = spawnSync(cmake, ['--build', buildDir, '--target', 'recipe_shaders', '--parallel', '2'], {
      env, encoding: 'utf8', windowsHide: true, timeout: 540000,
    });
    assert.equal(sh.status, 0, `Emscripten Slang WGSL recipe compilation failed:\n${sh.stdout}\n${sh.stderr}`);
  }

  // Negative control: broken C++ snippet must fail under Emscripten too.
  const negDir = join(work, 'neg-cpp');
  const negBuild = join(work, 'neg-cpp-build');
  writeRecipeProject(negDir, [], { brokenCpp: true });
  const negCfg = spawnSync(cmake, [
    '-S', negDir, '-B', negBuild, '-G', 'Ninja',
    `-DCMAKE_TOOLCHAIN_FILE=${toolchain}`,
    '-DCMAKE_BUILD_TYPE=Release',
    ...(glm ? [`-DFETCHCONTENT_SOURCE_DIR_GLM=${glm.replaceAll('\\', '/')}`] : []),
    ...(slang ? [`-DSLANG_COMPILER=${slang.replaceAll('\\', '/')}`] : []),
  ], { env, encoding: 'utf8', windowsHide: true, timeout: 540000 });
  assert.equal(negCfg.status, 0, negCfg.stderr);
  const negCompile = spawnSync(cmake, ['--build', negBuild, '--target', 'all_recipes', '--parallel', '2'], {
    env, encoding: 'utf8', windowsHide: true, timeout: 540000,
  });
  assert.notEqual(negCompile.status, 0, 'Negative control broken C++ recipe unexpectedly compiled under Emscripten!');
});

function assertRecipeStateIntegrity(state, label) {
  assert(state && state.camera !== null, `${label}: state.camera must not be null`);
  assert(state.stats && state.stats.draws > 0, `${label}: state.stats.draws must be > 0`);
  assert(state.hud && state.hud.hostOverlay === true, `${label}: host::Overlay must stay active`);
  assert(state.hud.problemChannel === true, `${label}: ./dev reload problem channel must stay wired`);
  assert(Array.isArray(state.hud.lines) && state.hud.lines.length >= 2, `${label}: host HUD lines must remain present`);
}

export function hardwareSkipDecision(doctorReport, target = 'windows', env = process.env) {
  if (doctorReport?.ready?.[target]) return { action: 'run', reason: null };
  const ignored = target === 'windows'
    ? new Set(['RS-SETUP-EMSCRIPTEN', 'RS-SETUP-BROWSER', 'RS-SETUP-GIT'])
    : new Set(['RS-SETUP-MSVC', 'RS-SETUP-GIT']);
  const details = (doctorReport?.problems ?? [])
    .filter((p) => !p.code || !ignored.has(p.code))
    .map((p) => `${p.code}: ${p.message}`)
    .join('; ');
  const label = target === 'windows' ? 'Windows' : 'WebGPU';
  const base = `${label} player not ready per ./dev doctor (${details || 'GPU or toolchain unavailable'})`;
  const req = String(env?.RAYSYNAPSE_REQUIRE_GPU ?? '').trim();
  if (req === '1' || /^(true|yes)$/i.test(req)) {
    return { action: 'fail', reason: `RAYSYNAPSE_REQUIRE_GPU=1 refuses to skip: ${base}` };
  }
  return { action: 'skip', reason: base };
}

export function windowsHardwareSkipReason(doctorReport, env = process.env) {
  const decision = hardwareSkipDecision(doctorReport, 'windows', env);
  return decision.action === 'run' ? null : decision.reason;
}

test('m-h: live recipe test skips by name without GPU and fails when RAYSYNAPSE_REQUIRE_GPU=1', () => {
  assert.deepEqual(hardwareSkipDecision({ ready: { windows: true, web: true }, problems: [] }, 'windows', {}), { action: 'run', reason: null });
  assert.deepEqual(hardwareSkipDecision({ ready: { windows: true, web: true }, problems: [] }, 'windows', { RAYSYNAPSE_REQUIRE_GPU: '1' }), { action: 'run', reason: null });
  const noGpu = {
    ready: { windows: false, web: false },
    problems: [{ code: 'RS-RUN-START', message: 'No hardware graphics adapter was detected.' }],
  };
  const winSkip = hardwareSkipDecision(noGpu, 'windows', {});
  assert.equal(winSkip.action, 'skip');
  assert(winSkip.reason.includes('RS-RUN-START') && winSkip.reason.includes('./dev doctor'), winSkip.reason);
  const winFail = hardwareSkipDecision(noGpu, 'windows', { RAYSYNAPSE_REQUIRE_GPU: '1' });
  assert.equal(winFail.action, 'fail');
  assert(winFail.reason.includes('RAYSYNAPSE_REQUIRE_GPU=1') && winFail.reason.includes('RS-RUN-START'), winFail.reason);
  const webSkip = hardwareSkipDecision(noGpu, 'web', {});
  assert.equal(webSkip.action, 'skip');
  const webFail = hardwareSkipDecision(noGpu, 'web', { RAYSYNAPSE_REQUIRE_GPU: '1' });
  assert.equal(webFail.action, 'fail');
  assert(webFail.reason.includes('RAYSYNAPSE_REQUIRE_GPU=1') && webFail.reason.includes('WebGPU'), webFail.reason);
});

// Valid 16 MiB SCENE001 pack helper (1 textured box + 2048x2048 srgb8 texture) so LevelLoader is
// deterministically still loading at frame 0 on both Windows (worker) and WebGPU (4 MiB cooperative chunks).
const LARGE_ZONE_PACK_CPP = `
static void writeLargeZonePack(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    auto pod = [&](const auto& v) { out.write(reinterpret_cast<const char*>(&v), sizeof(v)); };
    auto str = [&](std::string_view s) {
        const std::uint32_t n = static_cast<std::uint32_t>(s.size());
        pod(n);
        out.write(s.data(), static_cast<std::streamsize>(n));
    };
    const char magic[8] = {'S','C','E','N','E','0','0','1'};
    out.write(magic, 8);
    const glm::vec3 lo{1.3f, 0.f, -1.8f}, hi{2.5f, 1.4f, -0.6f};
    std::vector<raysynapse::render::Vertex> verts;
    std::vector<std::uint32_t> inds;
    auto face = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n, glm::vec3 t) {
        const std::uint32_t base = static_cast<std::uint32_t>(verts.size());
        const glm::vec4 tan{t, 1.f}, col{1.f};
        verts.push_back({a, n, {0.f, 0.f}, tan, col});
        verts.push_back({b, n, {1.f, 0.f}, tan, col});
        verts.push_back({c, n, {1.f, 1.f}, tan, col});
        verts.push_back({d, n, {0.f, 1.f}, tan, col});
        inds.insert(inds.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    };
    face({lo.x,lo.y,hi.z},{hi.x,lo.y,hi.z},{hi.x,hi.y,hi.z},{lo.x,hi.y,hi.z},{0,0,1},{1,0,0});
    face({hi.x,lo.y,lo.z},{lo.x,lo.y,lo.z},{lo.x,hi.y,lo.z},{hi.x,hi.y,lo.z},{0,0,-1},{-1,0,0});
    face({hi.x,lo.y,hi.z},{hi.x,lo.y,lo.z},{hi.x,hi.y,lo.z},{hi.x,hi.y,hi.z},{1,0,0},{0,0,-1});
    face({lo.x,lo.y,lo.z},{lo.x,lo.y,hi.z},{lo.x,hi.y,hi.z},{lo.x,hi.y,lo.z},{-1,0,0},{0,0,1});
    face({lo.x,hi.y,hi.z},{hi.x,hi.y,hi.z},{hi.x,hi.y,lo.z},{lo.x,hi.y,lo.z},{0,1,0},{1,0,0});
    face({lo.x,lo.y,lo.z},{hi.x,lo.y,lo.z},{hi.x,lo.y,hi.z},{lo.x,lo.y,hi.z},{0,-1,0},{1,0,0});
    const std::uint32_t counts[6] = {1u, 1u, 1u, 1u, static_cast<std::uint32_t>(verts.size()), static_cast<std::uint32_t>(inds.size())};
    out.write(reinterpret_cast<const char*>(counts), sizeof(counts));
    str("zone");
    const std::int32_t parent = -1;
    pod(parent);
    const glm::mat4 ident(1.f);
    pod(ident);
    const raysynapse::render::Draw draw{0u, 0u, 0u, static_cast<std::uint32_t>(inds.size()), lo, hi};
    pod(draw);
    str("ZoneMat");
    pod(glm::vec4(1.f)); pod(glm::vec3(0.f));
    const float rough = 0.45f, metal = 0.05f, nScale = 1.f, cutoff = 0.f;
    pod(rough); pod(metal); pod(nScale); pod(cutoff);
    const std::int32_t maps[3] = {0, -1, -1};
    out.write(reinterpret_cast<const char*>(maps), sizeof(maps));
    const std::uint32_t zero = 0u;
    pod(zero); pod(zero);
    out.write(reinterpret_cast<const char*>(verts.data()), static_cast<std::streamsize>(verts.size() * sizeof(verts[0])));
    out.write(reinterpret_cast<const char*>(inds.data()), static_cast<std::streamsize>(inds.size() * sizeof(inds[0])));
    str("ZoneTex");
    const std::uint32_t texW = 2048u, texH = 2048u, levels = 1u;
    const raysynapse::render::Format fmt = raysynapse::render::Format::srgb8;
    pod(texW); pod(texH); pod(fmt); pod(levels);
    std::vector<std::uint8_t> row(texW * 4u);
    for (std::uint32_t x = 0; x < texW; ++x) {
        const bool stripe = ((x / 128u) & 1u) == 0u;
        row[x * 4u + 0u] = stripe ? 48 : 240;
        row[x * 4u + 1u] = stripe ? 196 : 200;
        row[x * 4u + 2u] = stripe ? 172 : 72;
        row[x * 4u + 3u] = 255;
    }
    for (std::uint32_t y = 0; y < texH; ++y)
        out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    out.flush();
}
`;

// Both players compile this same test-only game, including each verbatim recipe.
export function writeRecipeGame(project, allRecipes = loadRecipes()) {
  const recipes = new Map(allRecipes.map((r) => [r.id, r]));
  const cppOf = (id) => recipes.get(id).blocks.find((b) => b.lang === 'cpp' || b.lang === 'c++').code;
  const slangOf = (id) => recipes.get(id).blocks.find((b) => b.lang === 'slang').code;

  // Write every recipe's verbatim C++ block as its own header, plus custom-surface-shader's Slang shader.
  for (const r of allRecipes) {
    const hdr = `r_${r.id.replace(/[^a-z0-9]/gi, '_')}.hpp`;
    writeFileSync(join(project, hdr), '#pragma once\n' + cppOf(r.id), 'utf8');
  }
  writeFileSync(join(project, 'shaders/pulse.slang'), slangOf('custom-surface-shader'), 'utf8');
  writeFileSync(join(project, 'shaders/marks.slang'), slangOf('leave-marks'), 'utf8');
  for (const [from, to] of [['copy', 'jump'], ['motor', 'wind'], ['motor', 'engine'], ['motor', 'theme'], ['copy', 'hello'], ['copy', 'shot'], ['motor', 'alarm'], ['motor', 'strings'], ['motor', 'drums'], ['motor', 'fight'], ['copy', 'step1'], ['copy', 'step2'], ['copy', 'step3']]) copyFileSync(join(project, `sounds/${from}.wav`), join(project, `sounds/${to}.wav`));

  // Wire pulse.slang and RaySynapse::assets-stream in CMakeLists.txt as documented in custom-surface-shader & loading-state.
  const cmakePath = join(project, 'CMakeLists.txt');
  let cmakeText = readFileSync(cmakePath, 'utf8');
  assert(cmakeText.includes('raysynapse_stage_material(game NAME dissolve SOURCE shaders/dissolve.slang)'));
  assert(cmakeText.includes('target_link_libraries(game PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::sound RaySynapse::input RaySynapse::save)'));
  cmakeText = cmakeText.replace(
    'raysynapse_stage_material(game NAME dissolve SOURCE shaders/dissolve.slang)',
    'raysynapse_stage_material(game NAME dissolve SOURCE shaders/dissolve.slang)\nraysynapse_stage_material(game NAME pulse SOURCE shaders/pulse.slang)\nraysynapse_stage_material(game NAME marks SOURCE shaders/marks.slang)',
  );
  cmakeText = cmakeText.replace(
    'target_link_libraries(game PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::sound RaySynapse::input RaySynapse::save)',
    'target_link_libraries(game PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::sound RaySynapse::input RaySynapse::save RaySynapse::assets-stream)',
  );
  // world-in-parts writes the ground of a whole level.
  assert(cmakeText.includes('set(RAYSYNAPSE_BUILD_SAVE ON)'));
  cmakeText = cmakeText.replace('set(RAYSYNAPSE_BUILD_SAVE ON)', 'set(RAYSYNAPSE_BUILD_SAVE ON)\n    set(RAYSYNAPSE_BUILD_NAVIGATION ON)')
    .replace('RaySynapse::save RaySynapse::assets-stream)', 'RaySynapse::save RaySynapse::assets-stream RaySynapse::navigation)');
  // day-and-night reads bounce light from the programs that the starter stages last, after every material.
  assert(cmakeText.includes('cmake_language(DEFER CALL raysynapse_stage_diffuse_grid game)'));
  // Only the upscaling recipe prepares the feature. Stage its optional programs
  // without enabling the starter's menu/default for every other recipe.
  assert(cmakeText.includes('raysynapse_stage_output(game)'));
  cmakeText += '\nif(NOT GAME_UPSCALING)\n    cmake_language(DEFER CALL raysynapse_stage_upscaling game)\nendif()\n';
  writeFileSync(cmakePath, cmakeText, 'utf8');

  // Select recipes and negative controls at runtime so they share a single player build.
  const driverCpp = `
#include "host/game.hpp"
#include "host/hud.hpp"
#include "host/state.hpp"
#include "host/world.hpp"
#include "moves.hpp"
#include "raster.hpp"
${allRecipes.map((r) => `#include "r_${r.id.replace(/[^a-z0-9]/gi, '_')}.hpp"`).join('\n')}
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#ifndef __EMSCRIPTEN__
#include <chrono>
#include <stdexcept>
#include <thread>
#endif

using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4;
${LARGE_ZONE_PACK_CPP}

struct OldBrokenScoreHud {
    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    explicit OldBrokenScoreHud(const std::filesystem::path& c) : font(fonts.add(host::readFile(c / "fonts/NotoSans.ttf"))) {}
    void drawScore(gpu::Pipeline& p, int score, unsigned w, unsigned h) {
        (void)fonts.beginFrame(); hud.clear();
        const text::Style style{.size = 28.f * float(h) / 720.f, .width = float(w) - 64.f};
        text::draw(hud, fonts, font, "Score: " + std::to_string(score), {30.f, 22.f}, style, {1, 1, 1, 1});
        p.setHud(hud);
    }
};

static std::string activeRecipe() {
#ifdef __EMSCRIPTEN__
    std::string id;
    std::ifstream("/recipe.txt") >> id;
    return id;
#else
    const char* v = std::getenv("RS_RECIPE");
    return v ? std::string(v) : std::string();
#endif
}

class RecipeHarness final : public host::Game {
    std::string mode = activeRecipe();
    gpu::Config config;
    std::filesystem::path content;
    std::unique_ptr<host::World> world;
    Moves moves;
    host::Overlay hud;
    host::OutputSwitch output;
    stage::UpdateReport animation;
    materials::Environment sky = host::makeSky();
    std::unique_ptr<gpu::Pipeline> pipeline;
    float time = 0;
    unsigned tick = 0;
    vec3 position{0};
    float heading = 0.5f;
    CharacterGraph charGraph;
    FollowCamera followCam;
    FightCamera fightCam;
    Cutscene cutscene;
    LevelFilm levelFilm;
    raysynapse::camera::Director filmCameras;
    PlayerControl playerCtrl;
    input::Actions chosenActions{*host::devices, actions()};
    ControlsMenu controlsMenu{chosenActions};
    Progress progress;
    std::optional<Saves> saves;
    std::string steps; // What the recipes about saving said.
    raster::Controls tierControls;
    Pickups pickups;
    LevelZone zone;
    SpawnPoint levelSpawn;
    std::size_t levelTriggers = 0;
    LevelLoader loader;
    text::Fonts loadFonts;
    text::Fonts::Id loadFont;
    gpu::Hud loadHud;
    stage::Object extraCopy{};
    host::Model eyeball{};
    unsigned badgeTex = 0;
    bool pickedHit = false;
    bool sharedDaylight = false;
    bool upscaleEnabledSeen = false, upscaleOffSeen = false, upscaleRecoverySeen = false;
    unsigned upscaleRedraws = 0;
    bool upscalePending = false;
    std::string firstUpscaleWait;
    bool savedPng = false;
    bool didOneShot = false;
    bool loadStarted = false;
    int loadingFrames = 0, levelFrames = 0;
    std::filesystem::path zonePackPath;
    std::unique_ptr<sound::Mixer> sounds;
    GameSounds gameSounds;
    CarSound carSound;
    std::unique_ptr<GameMix> gameMix;
    std::unique_ptr<BattleSounds> battle;
    GameMusic gameMusic;
    Marks marks;
    std::unique_ptr<LivelySounds> lively;
    std::unique_ptr<raysynapse::animation::Graph> walk;
    std::unique_ptr<raysynapse::animation::Animator> walker;
    stage::Object wall{};
    host::Input lastInput{};
    float lastDt = 1.f / 60.f;

    gpu::Quality quality() const {
        if (mode == "sun-shadow-cascades") return makeCascadedQuality(sky, 4);
        auto q = mode == "change-quality-slow-device" ? raster::prepared(sky) : raster::quality(sky);
        if (mode == "custom-surface-shader") q.shaders = {"pulse"};
        else if (mode == "leave-marks") q.shaders.clear(), Marks::reserve(q);
        else q.shaders = {"toon", "dissolve"};
        if (mode == "day-and-night") q.diffuseGrid = true;
        if (mode == "upscaling") prepareUpscaling(q);
        return q;
    }
    render::Perspective camera(float aspect) const {
        const vec3 eye = position + vec3(0, 2.1f, 4.2f), target = position + vec3(0, .85f, 0);
        return {eye, glm::normalize(target - eye), .75f, aspect, .05f, 120};
    }

  public:
    RecipeHarness(const gpu::Config& cfg, const std::filesystem::path& c)
        : config(cfg), content(c), world(std::make_unique<host::World>(c)), hud(c),
          pipeline(std::make_unique<gpu::Pipeline>(world->stage.scene(), cfg, quality())),
          loadFont(loadFonts.add(host::readFile(c / "fonts/NotoSans.ttf"))) {
        if (mode == "change-quality-slow-device") raster::select(*pipeline);
        if (mode == "sun-shadow-cascades") enableSunCascades(*pipeline, 4, 80.f);
        if (mode == "picture-on-screen") badgeTex = loadBadgeTexture(*world, *pipeline);
        if (mode == "neg-picture-no-sync") {
            // Reproduces the exact pre-fix picture-on-screen crash: load texture without syncing before setHud!
            render::Texture icon{"badge", 2, 2, 1, render::Format::srgb8, {255,80,60,255, 255,220,80,255, 80,200,255,255, 80,255,140,255}};
            render::MeshBuilder b;
            const auto t = b.texture(std::move(icon));
            const auto m = b.material({.name = "Badge"}, {.albedo = t});
            b.mesh(render::triangles({{{0,0,0},{1,0,0},{0,1,0}}}), m);
            const auto mdl = world->stage.load(b.finish(), "badge");
            badgeTex = static_cast<unsigned>(world->stage.materials(mdl)[0].albedo);
        }
        if (mode == "animation-graph") (void)charGraph.init(*world, world->models.front());
        if (mode == "pickup") {
            const std::array<vec3, 3> spots{{{0.f, 0.f, -2.f}, {2.f, 0.f, -2.f}, {2.f, 0.f, 0.f}}};
            pickups.spawn(*world, spots); // Exercises spawning in constructor before first sync().
        }
        if (mode == "loading-state") {
            zonePackPath = content / "models/slow_zone.pack";
            writeLargeZonePack(zonePackPath);
        }
        if (mode == "play-a-sound" || mode == "place-a-sound" || mode == "duck-the-music" || mode == "many-shots" || mode == "echo-and-walls" || mode == "music-with-danger" || mode == "steps-and-engine" || mode == "show-the-sounds") sounds = std::make_unique<sound::Mixer>(c / "sounds", sound::Config{.volume = 0});
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    void inspect(host::StateSnapshot& out) const override { host::fillState(out, *world, observed, moves.stateName()); }
    void state(host::StateWriter& out) const override {
#ifdef __EMSCRIPTEN__
        out.text("recipe", mode);
#endif
        if (mode == "pick-under-pointer") out.flag("hit", pickedHit);
        if (sounds) out.json("sound", sounds->json());
        if (mode == "day-and-night") {
            writeDaylight(out, *pipeline);
            out.flag("sharedDaylight", sharedDaylight);
        }
        if (mode == "upscaling") {
            out.flag("upscaleEnabledSeen", upscaleEnabledSeen);
            out.flag("upscaleOffSeen", upscaleOffSeen);
            out.flag("upscaleRecoverySeen", upscaleRecoverySeen);
            out.integer("upscaleRedraws", upscaleRedraws);
            out.integer("upscaleTick", tick);
            out.flag("upscalePending", upscalePending);
            out.text("firstUpscaleWait", firstUpscaleWait);
        }
        if (mode == "pickup") pickups.writeState(out);
        if (mode == "loading-state") {
            out.integer("loadingFrames", loadingFrames);
            out.integer("levelFrames", levelFrames);
            out.flag("loadingShown", loadingFrames > 0);
        }
        if (mode == "load-a-level") out.flag("spawnFound", levelSpawn.found), out.integer("triggers", std::int64_t(levelTriggers));
        if (mode == "settings-that-stay" || mode == "save-and-continue") out.text("steps", steps), out.integer("coins", progress.coins);
        if (mode == "save-screenshot") {
            writeShotMetadata(out, 7, "ok");
            out.flag("savedPng", savedPng);
        }
    }

    void update(const host::Input& input, float seconds) override {
        if (upscalePending) return; // A web redraw services compilation without another menu action.
        lastInput = input;
        lastDt = seconds;
        time += seconds;
        ++tick;
        output.update(input, seconds);
        if (sounds) {
            if (mode == "play-a-sound") gameSounds.update(*sounds, tick == 3, 4.f);
            else if (mode == "duck-the-music") {
                if (!gameMix) gameMix = std::make_unique<GameMix>(*sounds);
                if (tick == 2) gameMix->say(*sounds, "hello"), gameMix->menu(*sounds, true);
            } else if (mode == "many-shots") {
                if (!battle) battle = std::make_unique<BattleSounds>(*sounds);
                battle->shoot(*sounds, {float(tick), 0, 0}), battle->shoot(*sounds, {float(tick), 0, 1});
            } else if (mode == "music-with-danger") {
                gameMusic.update(*sounds, 15, false);
            } else if (mode == "show-the-sounds") {
                sounds->listen(camera(1.5f));
                if (tick == 1) sounds->play("engine", {.loop = true, .at = position + vec3(0, .8f, 0)}), sounds->play("alarm", {.volume = 0, .loop = true});
            } else if (mode == "steps-and-engine") {
                if (!lively) {
                    namespace g = raysynapse::animation::graph;
                    g::Description moves;
                    moves.layers = {{"body", {{"walk", "Walk"}}, {}}};
                    moves.markers = {{"Walk", .1, "step"}, {"Walk", .5, "step"}};
                    walk = std::make_unique<raysynapse::animation::Graph>(*world->stage.rig(world->models.front().model), moves);
                    walker = std::make_unique<raysynapse::animation::Animator>(*walk);
                    lively = std::make_unique<LivelySounds>(*sounds);
                }
                walker->update(seconds);
                lively->walk(*sounds, *walker, {0, 0, 0});
                lively->drive(*sounds, 800 + 100 * float(tick), {float(tick), 0, 0});
            } else if (mode == "echo-and-walls") {
                if (tick == 1) {
                    const auto& robot = world->models.front();
                    wall = world->stage.spawn(robot.model, world->placed(robot, {0, 0, -20}, 0));
                    setupRooms(*sounds, world->stage, [this](stage::Object o) { return o == wall; });
                    sounds->listen(sound::Listener{.position = {0, .5f, -17}});
                    sounds->play("engine", {.loop = true, .at = glm::vec3(0, .5f, -23)});
                    sounds->play("engine", {.loop = true, .at = glm::vec3(5, .5f, -17)});
                }
            } else carSound.update(*sounds, render::Perspective{.eye = {0, 1, 5}, .forward = {0, 0, -1}}, 1, {time * 9 - 5, 0, 0});
            sounds->update(seconds);
#ifndef __EMSCRIPTEN__
            if (mode == "music-with-danger") {
                // Windows --smoke runs frames unpaced, faster than real time. Wait on the
                // real Mixer state until async file decoding and the audio-thread tune handoff
                // settle, stopping immediately on any load/device failure or bounded deadline.
                using Clock = std::chrono::steady_clock;
                const auto deadline = Clock::now() + std::chrono::seconds(5);
                for (auto st = sounds->state();
                     sounds->problems().empty() && !st.failed && st.status != sound::Status::failed &&
                     (!sounds->ready() || !st.musicNext.empty());
                     st = sounds->state()) {
                    if (Clock::now() >= deadline)
                        throw std::runtime_error("Timed out waiting for music layer loading and mixer handoff");
                    std::this_thread::yield();
                    sounds->update(0.f);
                }
            }
#endif
        }
        auto& player = world->models.front();
        if (mode == "choose-controls") {
            const auto key = [](bool down) { host::devices->post(host::devices->keyboard(), input::Key::f, down ? 1.f : 0.f); };
            chosenActions.update();
            (void)controlsMenu.update();
            if (tick == 2) controlsMenu.change(Do::copy);
            if (tick == 3) key(true);
            if (tick == 4) key(false);
        } else if (mode == "save-and-continue") {
            if (!saves) saves.emplace(progress);
            if (saves->note != "" && !steps.ends_with(saves->note)) steps += (steps.empty() ? "" : ", ") + saves->note;
            if (tick == 1) progress = {.position = {1, 0, 0}, .coins = 7, .opened = {"gate"}}, saves->save();
            if (tick == 4) progress = {}, saves->resume();
            saves->update(seconds);
            position = progress.position;
        } else if (mode == "settings-that-stay") {
            if (tick == 1) host::settings().set("field of view", 200), host::settings().set("language", "el");
            if (tick == 2) steps = std::to_string(int(loadChoices().fieldOfView)) + " " + loadChoices().language;
            if (tick == 3) forgetChoices(), steps += ", " + std::to_string(int(loadChoices().fieldOfView)) + " " + loadChoices().language;
        } else if (mode == "input-key-pad-touch") {
            playerCtrl.step(input, seconds);
            position = playerCtrl.position;
            heading = playerCtrl.heading;
        } else if (mode == "pickup") {
            const vec2 m = input.move();
            if (glm::length(m) > 0.f) {
                const vec3 way(m.x, 0.f, -m.y);
                position = glm::clamp(position + way * (4.f * seconds), vec3(-14.f, 0.f, -14.f), vec3(14.f, 0.f, 14.f));
                heading = std::atan2(way.x, way.z);
            }
            pickups.update(*world, position, time);
        }
        world->place(player, position, heading);
        if (mode == "animation-graph") {
            (void)charGraph.step(*world, player, 0.5f, vec3(0, 1.4f, 4.f), seconds);
            animation = world->animate(seconds);
        } else if (mode == "play-and-blend-clips") {
            animation = updateClipBlend(*world, player, tick >= 3, seconds);
        } else {
            (void)moves.drive(*world, player, world->placed(player, position, heading), seconds, 0.f, 0.f, camera(1).eye);
            animation = world->animate(seconds);
        }
        if (mode == "place-a-model") {
            if (tick == 1) extraCopy = placeExtraCopy(*world, 0, {2.f, 0.f, -2.f}, 0.5f);
            if (tick == 5) (void)removeExtraCopy(*world, extraCopy);
        } else if (mode == "move-each-frame") {
            if (tick == 1) extraCopy = placeExtraCopy(*world, 0, {2.f, 0.f, 0.f}, 0.f);
            if (extraCopy.slot != UINT32_MAX) moveEachFrame(*world, player, extraCopy, time, tick == 5);
        } else if (mode == "attach-to-hand") {
            if (tick == 1) extraCopy = placeExtraCopy(*world, 0, {0.f, 0.f, 0.f}, 0.f);
            if (extraCopy.slot != UINT32_MAX) (void)attachPropToJoint(*world, player, extraCopy, "HeadJoint");
        } else if (mode == "load-a-level" && tick == 1) {
            levelSpawn = findSpawn(*world), levelTriggers = findTriggers(*world, "gate").size();
        } else if (mode == "load-unload-level") {
            const std::array<vec3, 1> pts{{{2.5f, 0.f, -2.f}}};
            if (tick == 1) zone.enter(world->stage, content / "models/robot.pack", pts);
            if (tick == 5) zone.leave(world->stage);
        } else if (mode == "change-material-runtime" && !didOneShot) {
            didOneShot = true;
            const auto names = listMaterialNames(*world, player);
            if (!names.empty()) repaintModel(*world, player, names.front());
        } else if (mode == "car-paint" && !didOneShot) {
            didOneShot = true;
            const auto names = world->materials(player);
            if (names.empty() || !paintCar(*world, player, names.front().name)) throw std::runtime_error("No paint to coat");
            const auto* paint = world->stage.material(player.model, names.front().name);
            if (paint->coat != 1.f || !(paint->lobes.coatRoughness >= 0.f)) throw std::runtime_error("The paint has no coat of its own");
            showCoats(pipeline, tierControls, *world, config, sky);
            if (!pipeline->hasLobes()) throw std::runtime_error("The coat draws without its own finish");
        } else if (mode == "skin" && !didOneShot) {
            didOneShot = true;
            const auto names = world->materials(player);
            if (names.empty() || !makeSkin(*world, player, names.front().name)) throw std::runtime_error("No face to make skin");
            const auto& skin = world->stage.material(player.model, names.front().name)->lobes;
            if (!(skin.scatter > 0.f) || skin.scatterMap < 0 || !(skin.thickness > 0.f)) throw std::runtime_error("The skin has no thickness");
            showSkin(pipeline, tierControls, *world, config, sky);
            if (!pipeline->hasLobes()) throw std::runtime_error("The skin draws as a plain surface");
        } else if (mode == "skin" && tick == 4) {
            if (pipeline->scatterMode() != gpu::ScatterMode::blur) throw std::runtime_error("The starter does not spread the light");
            host::preset = host::Preset::low;
            raster::select(*pipeline);
        } else if (mode == "skin" && tick == 6) {
            if (pipeline->scatterMode() != gpu::ScatterMode::edge) throw std::runtime_error("Low does not soften the edge of the shadow");
            host::preset = host::Preset::high;
            raster::select(*pipeline);
        } else if (mode == "skin" && tick == 9) {
            if (pipeline->scatterMode() != gpu::ScatterMode::blur) throw std::runtime_error("High does not spread the light again");
        } else if (mode == "eyes" && !didOneShot) {
            didOneShot = true;
            render::MeshBuilder b;
            const auto wet = b.material({.name = "Eyes"});
            render::Geometry dome; // An eye that looks along +Z, with an iris of radius 0.16 in its texture.
            for (int y = 0; y <= 24; ++y)
                for (int x = 0; x <= 24; ++x) {
                    const vec2 uv(float(x) / 24.f, float(y) / 24.f), p = (uv - .5f) / .16f;
                    const float r = glm::dot(p, p);
                    dome.vertices.push_back({vec3(p.x, -p.y, -.25f * r - .01f * r * r) * .1f, {0, 0, 1}, uv, {1, 0, 0, 1}, vec4(1)});
                    const auto i = std::uint32_t(y * 25 + x);
                    if (x < 24 && y < 24) dome.indices.insert(dome.indices.end(), {i, i + 25, i + 1, i + 1, i + 25, i + 26});
                }
            render::recomputeFrames(dome);
            b.mesh(b.geometry(dome), wet, glm::translate(glm::mat4(1), vec3(0, 1.6f, 0)));
            eyeball.model = world->stage.load(b.finish(), "eyeball");
            (void)world->stage.spawn(eyeball.model, glm::mat4(1));
            if (!makeEyes(*world, eyeball, "Eyes", .16f)) throw std::runtime_error("No eyes to make");
            if (std::abs(world->stage.material(eyeball.model, "Eyes")->lobes.corneaShape.x - .25f) > .02f) throw std::runtime_error("The cornea does not fit");
            showEyes(pipeline, tierControls, *world, config, sky);
            if (!pipeline->hasLobes()) throw std::runtime_error("The eyes draw as painted");
        } else if (mode == "eyes") {
            movePupils(*world, eyeball, "Eyes", 0.f, 1.f / 60.f);
            const float pupil = world->stage.material(eyeball.model, "Eyes")->lobes.pupil;
            if (!(pupil > .35f && pupil < .6f)) throw std::runtime_error("The pupils do not widen in the dark");
        } else if (mode == "hair" && !didOneShot) {
            didOneShot = true;
            const auto names = world->materials(player);
            if (names.empty() || !makeHair(*world, player, names.front().name)) throw std::runtime_error("No hair to change");
            const auto* hair = world->stage.material(player.model, names.front().name);
            if (!(hair->lobes.hair > 0.f) || !hair->doubleSided) throw std::runtime_error("The hair is a plain surface");
            showHair(pipeline, tierControls, *world, config, sky);
            if (!pipeline->hasLobes()) throw std::runtime_error("The hair draws as a brushed surface");
        } else if (mode == "custom-surface-shader") {
            auto q = quality();
            enablePulseShader(q, *world, player, time, 1.5f);
        } else if (mode == "leave-marks") {
            for (auto& material : world->materials(player)) material.shader = 0;
            marks.step(*pipeline, position + vec3(float(tick) * .1f, 0, 0));
            marks.step(*pipeline, vec3(1000, 0, 0)); // Outside the picture.
            if (marks.ground[std::size_t((position.z / 32.f + .5f) * 512.f) * 512 + std::size_t((position.x / 32.f + .5f) * 512.f)] != 255 && tick > 1)
                throw std::runtime_error("The step left no mark");
        } else if (mode == "report-error-to-player") {
            if (tick == 1) (void)trySpawnReward(*world, player, {2.f, 0.f, -1.f}, problem);
            checkAnimationReport(animation, problem);
        } else if (mode == "change-quality-slow-device" && tick == 2) {
            host::preset = host::Preset::low;
            applyQualityPreset(*pipeline, tierControls, problem);
            if (!problem.empty() || pipeline->rasterStorage().pages != 6 * 128 * 128 * 4)
                throw std::runtime_error("Low tier was not selected: " + problem);
        } else if (mode == "change-quality-slow-device" && tick == 6) {
            host::preset = host::Preset::high;
            applyQualityPreset(*pipeline, tierControls, problem);
            const auto bytes = pipeline->rasterStorage().pages;
            if (!problem.empty() || (bytes != (24u << 20) && bytes != (192u << 20)))
                throw std::runtime_error("High tier was not selected: " + problem);
            // Refuse the optional pool even on a large card. Keep High's original six layers.
            pipeline->selectRaster(pipeline->rasterProfile(), 4, 80, 1024, 320, 191);
        } else if (mode == "change-quality-slow-device" && tick == 7) {
            raster::select(*pipeline);
        } else if (mode == "upscaling") {
            if (tick == 2) (void)chooseUpscaling(*pipeline, true);
            if (tick == 20) (void)chooseUpscaling(*pipeline, false);
            if (tick == 40) rejectBadUpscaling(*pipeline);
        } else if (mode == "compressed-textures" && !didOneShot) {
            didOneShot = true;
            (void)describeTextures(*pipeline);
            render::Scene empty;
            (void)pretranscodeForDevice(empty, *pipeline);
        } else if (mode == "hdr-display" && !didOneShot) {
            didOneShot = true;
            configureHdrOutput(*pipeline, false);
            (void)describeOutput(*pipeline);
        } else if (mode == "pick-under-pointer") {
            const auto hit = pickStageObject(camera(1280.f / 720.f), world->stage, 0.5f, 0.5f);
            pickedHit = hit.has_value();
        }
    }

    void draw(unsigned width, unsigned height) override {
        gpu::Lighting light;
        light.clear = vec4(world->sky, 1);
        light.direction = glm::normalize(world->sunToward);
        light.radiance = world->sunLight;
        gpu::Effects effects;
        effects.center = position;
        effects.extent = 12;
        effects.bias = .01f;
        effects.indirect = effects.bounceRadius = effects.reflections = 0;
        effects.samples = 1;
        effects.packedMotion = true;
        effects.scatterBlur = raster::effects().scatterBlur;
        effects.environmentScale = .6f;
        effects.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.1f, .bloom = raster::level().bloom * raster::localBloom};
        effects.exposure = mode == "automatic-exposure"
            ? makeAutoExposure(lastDt, 1.8f)
            : output.exposure(raster::level().autoExposure, 1.8f);
        if (mode == "automatic-exposure") (void)currentEv100(*pipeline);
        if (mode == "day-and-night")
            applyDayNight(glm::fract(time / 60.f), light, effects,
                          tick < 5 ? gpu::DiffuseLight::shared : gpu::DiffuseLight::automatic);
        if (mode == "add-and-move-light") updateLocalLights(*pipeline, position, time);
        output.apply(*pipeline);

        const float aspect = float(width) / float(height);
        if (mode == "follow-camera") followCam.update(lastInput, position, lastDt);
        if (mode == "keep-everyone-in-view") {
            // An enemy joins after two frames. The camera must make room and keep the player in sight.
            fightCam.update(lastInput, position, tick < 2 ? std::vector<vec3>{} : std::vector<vec3>{position + vec3(6, 0, -3)}, lastDt);
            const auto& seen = fightCam.cameras.shown();
            if (tick == 6 && !(glm::distance(seen.eye, *seen.pivot) > 4.6f && glm::distance(*seen.sight, *seen.pivot) > 0))
                throw std::runtime_error("The camera makes no room for an enemy");
        }
        if (mode == "cutscene") {
            if (tick < 2) cutscene.film.play(2.95f); // The cut to the second shot falls into the test.
            cutscene.update(lastInput, filmCameras, position, 0, lastDt);
            filmCameras.step(lastDt);
        }
        const bool directed = mode == "follow-camera" || mode == "cutscene" || mode == "keep-everyone-in-view";
        const auto follow = (mode == "cutscene" ? filmCameras : mode == "keep-everyone-in-view" ? fightCam.cameras : followCam.cameras).frame(width, height);
        if (mode == "cutscene") effects.finish.blur(follow.blur);
        const auto shot = directed ? follow.camera : camera(aspect);
        const render::ViewInput view{.camera = shot, .width = width, .height = height, .time = time,
                                     .sampling = render::Sampling::temporal,
                                     .shot = directed ? follow.number : 0};
        pipeline->resize(width, height);
        const unsigned cascades = mode == "sun-shadow-cascades" ? 4u : (raster::cascades() ? raster::level().cascades : 0u);
        const auto outStatus = output.status(*pipeline, raster::level().autoExposure);

        if (mode == "neg-picture-no-sync") {
            addPictureBadge(hud, badgeTex, width);
            pipeline->setHud(hud.draw(width, height, time, world->text, false, animation, problem, outStatus));
            (void)world->stage.sync(*pipeline);
            observed.draw(*pipeline, view, light, effects, world->stage.policy(), cascades);
            return;
        }
        if (mode == "loading-state") {
            // Start a 16 MiB pack at frame 0 and return early while LevelLoader::busy() presents the loading HUD.
            if (!loadStarted) {
                loadStarted = true;
                loader.start(zonePackPath);
            }
            if (loader.busy(*pipeline, world->stage, loadHud, loadFonts, loadFont, problem)) {
                ++loadingFrames;
                return;
            }
            ++levelFrames;
        }
        (void)world->stage.sync(*pipeline);
        if (mode == "text-and-counter") addScoreHud(hud, 42, position);
        if (mode == "choose-controls") controlsMenu.draw(hud);
        if (mode == "show-the-sounds") showSounds(hud, *sounds, camera(float(width) / float(height)));
        if (mode == "pickup") pickups.drawHud(hud);
        if (mode == "picture-on-screen") addPictureBadge(hud, badgeTex, width);

        if (mode == "second-camera-monitor") {
            setupMonitor(*pipeline);
            drawMonitor(*pipeline, *world, hud, camera(384.f / 216.f), light, effects, width, height, time, false,
                        animation, problem, outStatus);
            observed.draw(*pipeline, view, light, effects, world->stage.policy(), cascades);
        } else if (mode == "neg-old-hud") {
            static OldBrokenScoreHud oldHud(content);
            oldHud.drawScore(*pipeline, 42, width, height);
            observed.draw(*pipeline, view, light, effects, world->stage.policy(), cascades);
        } else {
            pipeline->setHud(hud.draw(width, height, time, world->text, false, animation, problem, outStatus));
            observed.draw(*pipeline, view, light, effects, world->stage.policy(), cascades);
        }
        if (mode == "change-quality-slow-device" && tick == 6) {
            const auto stats = pipeline->shadowStats();
            if (pipeline->rasterStorage().pages != (24u << 20) || !stats.sunCascades || stats.sunTiles ||
                stats.sunFallback != render::shadows::SunFallback::memory)
                throw std::runtime_error("High lost the fitted sun after a pool refusal");
        }
        if (mode == "day-and-night" && effects.diffuseLight == gpu::DiffuseLight::shared)
            sharedDaylight = pipeline->diffuseLight() == gpu::DiffuseTechnique::surface;
        if (mode == "upscaling") {
            auto state = pipeline->upscaleState();
#ifndef __EMSCRIPTEN__
            // The Windows smoke loop can run all three menu changes before
            // the first camera programs finish. Keep the simulation on this
            // tick and service only pending draws at its normal frame rate.
            // Browsers need to return to the event loop between draws.
            using Clock = std::chrono::steady_clock;
            const auto deadline = Clock::now() + std::chrono::seconds(10);
            const auto frameStep = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(lastDt));
            for (unsigned attempt = 1; state.preparing || state.heldLastPicture; ++attempt) {
                if (attempt >= 600 || Clock::now() >= deadline)
                    throw std::runtime_error("Upscaling did not complete tick " + std::to_string(tick)
                        + " requested " + std::to_string(unsigned(state.requested.mode))
                        + " active " + std::to_string(unsigned(state.active))
                        + " reason " + std::to_string(unsigned(state.reason))
                        + " preparing " + std::to_string(state.preparing)
                        + " held " + std::to_string(state.heldLastPicture) + " " + state.detail);
                if (!upscaleRedraws) firstUpscaleWait = state.detail;
                ++upscaleRedraws;
                std::this_thread::sleep_until(Clock::now() + frameStep);
                observed.draw(*pipeline, view, light, effects, world->stage.policy(), cascades);
                state = pipeline->upscaleState();
            }
#else
            // WebGPU needs the browser event loop between pending draws.
            upscalePending = state.preparing || state.heldLastPicture;
            if (upscalePending) {
                if (!upscaleRedraws) firstUpscaleWait = state.detail;
                ++upscaleRedraws;
            }
#endif
            const bool completed = !state.preparing && !state.heldLastPicture && state.width && state.height;
            if (completed && state.requested.mode == gpu::UpscaleMode::quality && state.active != gpu::UpscaleActive::off) {
                if (tick < 20) upscaleEnabledSeen = true;
                if (tick >= 40) upscaleRecoverySeen = true;
            }
            if (completed && tick >= 20 && tick < 40 && state.requested.mode == gpu::UpscaleMode::off)
                upscaleOffSeen = true;
        }
        if (saves) saves->drawn();
        if (mode == "save-screenshot" && tick == 2) {
            savedPng = saveScreenshot(*pipeline, content.parent_path() / "snap.png");
        }
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<RecipeHarness>(config, content);
}
`;
  writeFileSync(join(project, 'main.cpp'), driverCpp, 'utf8');
  // Give the browser fixture its own selector, without exposing test input in the shipped player.
  const path = join(project, 'host/web/host.js');
  const js = readFileSync(path, 'utf8');
  const start = "if (!runtime._startGame(";
  assert(js.includes(start));
  writeFileSync(path, js.replace(start, "runtime.FS.writeFile('/recipe.txt', params.get('recipe') || '');\n  " + start));
}

export function assertRecipeFrame(state, r, native) {
  assertRecipeStateIntegrity(state, r.id);
  if (r.id === 'text-and-counter') {
    assert(state.hud.lines.some((l) => l.includes('Score: 42')), `text-and-counter missing Score: 42: ${JSON.stringify(state.hud.lines)}`);
    assert(state.hud.lines.some((l) => /WASD/i.test(l)), `text-and-counter missing help line: ${JSON.stringify(state.hud.lines)}`);
  } else if (r.id === 'choose-controls') {
    assert(state.hud.lines.includes('copy: F'), `F was not chosen: ${JSON.stringify(state.hud.lines)}`);
    assert(state.hud.lines.includes('move: WASD'), JSON.stringify(state.hud.lines));
  } else if (r.id === 'save-and-continue') {
    assert.equal(state.game.steps, 'Saved, Welcome back'), assert.equal(state.game.coins, 7);
  } else if (r.id === 'settings-that-stay') {
    assert.equal(state.game.steps, '110 el, 60 en');
  } else if (r.id === 'add-and-move-light') {
    assert.equal(state.lights.localCount, 2, 'M9: lights.localCount must report 2 local lights');
  } else if (r.id === 'day-and-night') {
    assert.equal(state.game.sharedDaylight, true, 'Shared daylight must use surface visibility');
    assert.equal(state.game.surface, true, 'Automatic daylight must use surface visibility');
    assert.equal(typeof state.game.diffuseLimited, 'boolean', 'The last view must report its coverage');
  } else if (r.id === 'pick-under-pointer') {
    assert.equal(state.game.hit, true, 'pick-under-pointer must hit the robot in front of the camera');
  } else if (r.id === 'sun-shadow-cascades') {
    assert.equal(state.rendering.cascades, 4, 'sun-shadow-cascades must report 4 cascades');
  } else if (r.id === 'load-a-level') {
    assert.equal(state.game.spawnFound, true, 'load-a-level must find the yard spawn');
    assert.equal(state.game.triggers, 1, 'load-a-level must find the gate trigger');
    assert.equal(state.level?.name, 'yard.level');
  } else if (r.id === 'loading-state') {
    assert.equal(state.game.loadingShown, true, 'loading-state must present its loading screen while the pack decodes');
    assert(state.game.loadingFrames >= 1, `loading-state must spend >= 1 frame loading, got ${state.game.loadingFrames}`);
    assert(state.game.levelFrames >= 1, `loading-state must enter gameplay after load, got ${state.game.levelFrames}`);
    assert(state.objects.some((o) => o.model === 'zone'), `loading-state must spawn loaded "zone" model: ${JSON.stringify(state.objects)}`);
  } else if (r.id === 'play-a-sound') {
    // Both files are found and both sounds count, also while the browser waits for a key and on a computer without speakers.
    const { status, playing, files, failed, problems } = state.game.sound;
    assert.deepEqual({ playing, files, failed, problems }, { playing: 2, files: 2, failed: 0, problems: [] });
    assert(['playing', 'starting', 'blocked', 'silent'].includes(status), status);
  } else if (r.id === 'place-a-sound') {
    const { playing, files, problems } = state.game.sound;
    assert.deepEqual({ playing, files, problems }, { playing: 1, files: 1, problems: [] });
  } else if (r.id === 'duck-the-music') {
    const { files, failed, problems, duckedDb, loudness } = state.game.sound;
    assert.deepEqual({ files, failed, problems }, { files: 2, failed: 0, problems: [] });
    assert(duckedDb <= 0 && loudness <= 0, JSON.stringify(state.game.sound));
  } else if (r.id === 'many-shots') {
    const { files, problems, playing, skipped, heldDb } = state.game.sound;
    assert.deepEqual({ files, problems }, { files: 2, problems: [] });
    assert(playing >= 2 && playing <= 8 && skipped >= 5 && heldDb <= 0, JSON.stringify(state.game.sound));
  } else if (r.id === 'music-with-danger') {
    const { playing, music, musicNext, problems } = state.game.sound;
    assert.deepEqual({ playing, music, musicNext, problems }, { playing: 2, music: 'strings', musicNext: '', problems: [] });
  } else if (r.id === 'show-the-sounds') {
    const alarm = state.game.sound.voices.find((v) => v.sound === 'alarm');
    assert(alarm?.why, 'The silent alarm must give a reason');
    assert.equal(alarm.heard, false);
    assert(state.hud.lines.includes(`alarm  ${alarm.why}`), JSON.stringify({ alarm, lines: state.hud.lines }));
  } else if (r.id === 'steps-and-engine') {
    const { playing, files, problems } = state.game.sound;
    assert.deepEqual({ files, problems }, { files: 4, problems: [] });
    assert(playing >= 1, JSON.stringify(state.game.sound));
  } else if (r.id === 'echo-and-walls') {
    const { playing, echo, muffled, problems } = state.game.sound;
    assert.deepEqual({ playing, echo, muffled, problems }, { playing: 2, echo: 3, muffled: 1, problems: [] });
  } else if (r.id === 'save-screenshot') {
    assert.equal(state.game.score, 7);
    assert.equal(state.game.savedPng, native);
  } else if (r.id === 'upscaling') {
    const detail = JSON.stringify({ game: state.game, upscale: state.rendering.upscale });
    assert.equal(state.game.upscaleEnabledSeen, true, 'Quality must complete a picture with its active technique or fallback ' + detail);
    assert.equal(state.game.upscaleOffSeen, true, 'Off must complete a picture with the saved settings');
    assert.equal(state.game.upscaleRecoverySeen, true, 'A corrected request must draw after the bad enum');
    assert.equal(state.rendering.upscale.mode, 'Quality');
    assert.equal(state.rendering.upscale.heldLastPicture, false, 'The last picture must have completed ' + detail);
    assert(state.rendering.upscale.width > 0 && state.rendering.upscale.height > 0, 'Actual scene dimensions must be reported');
    assert(state.rendering.upscale.active.length > 0 && typeof state.rendering.upscale.reason === 'string', 'Actual technique and reason must be reported');
  } else if (r.id === 'pickup') {
    assert.equal(state.game.score, 0);
    assert.equal(state.game.remaining, 3);
    assert.equal(state.game.total, 3);
    assert.equal(state.game.allCollected, false);
    assert(state.hud.lines.some((l) => l.includes('Collected 0 / 3')), JSON.stringify(state.hud.lines));
  }
}

test('show-the-sounds requires the HUD and state to give the same reason on startup and after opening', () => {
  const check = (why, shown = why, heard = false) => assertRecipeFrame({
    camera: {}, stats: { draws: 1 }, game: { sound: { voices: [{ sound: 'alarm', heard, why }] } },
    hud: { hostOverlay: true, problemChannel: true, lines: ['help', `alarm  ${shown}`] },
  }, { id: 'show-the-sounds' }, true);
  check('The sound is starting');
  check('Its volume is 0');
  assert.throws(() => check('Its volume is 0', 'The sound is starting'), /Its volume is 0/);
  assert.throws(() => check(''), /must give a reason/);
  assert.throws(() => check('Its volume is 0', 'Its volume is 0', true));
});

test('music-with-danger requires settled mixer state and synchronizes the Windows test fixture without bypassing hardware speakers', (t) => {
  const frame = { camera: {}, stats: { draws: 1 }, hud: { hostOverlay: true, problemChannel: true, lines: ['a', 'b'] } };
  const check = (sound) => assertRecipeFrame({ ...frame, game: { sound } }, { id: 'music-with-danger' }, true);
  check({ playing: 2, music: 'strings', musicNext: '', problems: [] });
  // Reject snapshots both before the voices start and before the mixer confirms the handoff.
  assert.throws(() => check({ playing: 0, music: '', musicNext: 'strings', problems: [] }));
  assert.throws(() => check({ playing: 2, music: '', musicNext: 'strings', problems: [] }));
  assert.throws(() => check({ playing: 2, music: 'strings', musicNext: '', problems: ['missing'] }));

  const project = join(temporary(t, 'recipes-music-sync-'), 'game');
  createProject(project, { renderer: { repository: 'https://github.com/example/r.git', revision: 'a'.repeat(40) }, local: root });
  writeRecipeGame(project);
  const mainCpp = readFileSync(join(project, 'main.cpp'), 'utf8');
  assert(mainCpp.includes('std::make_unique<sound::Mixer>(c / "sounds", sound::Config{.volume = 0})'), 'music-with-danger must keep real hardware speakers');
  assert(!mainCpp.includes('sound::offline'), 'test fixture must not bypass the real hardware audio path');
  const syncBlock = /#ifndef __EMSCRIPTEN__\s+if \(mode == "music-with-danger"\) \{[\s\S]*?#endif/.exec(mainCpp);
  assert(syncBlock, 'Windows recipe fixture must synchronize music-with-danger');
  assert(syncBlock[0].includes('sounds->ready()') && syncBlock[0].includes('!st.musicNext.empty()'), 'sync must wait on real Mixer readiness and tune handoff');
  assert(syncBlock[0].includes('sounds->update(0.f)'), 'sync must poll Mixer without advancing logical game time');
  assert(syncBlock[0].includes('sounds->problems().empty()') && syncBlock[0].includes('!st.failed') && syncBlock[0].includes('sound::Status::failed'),
    'sync must stop immediately on mixer problems or load/device failures');
});

test('day-and-night reports shared and automatic light and exposes reduced coverage', () => {
  const recipe = { id: 'day-and-night' };
  const game = { sharedDaylight: true, surface: true, diffuseLimited: false };
  const frame = { camera: {}, stats: { draws: 1 }, hud: { hostOverlay: true, problemChannel: true, lines: ['a', 'b'] } };
  const check = changes => assertRecipeFrame({ ...frame, game: { ...game, ...changes } }, recipe, false);
  check({});
  check({ diffuseLimited: true });
  assert.throws(() => check({ sharedDaylight: false }), /Shared daylight/);
  assert.throws(() => check({ surface: false }), /Automatic daylight/);
  assert.throws(() => check({ diffuseLimited: undefined }), /coverage/);
});

test('upscaling recipe accepts a reported fallback and detects a missing off or recovery draw', () => {
  const state = { camera: {}, stats: { draws: 1 }, hud: { hostOverlay: true, problemChannel: true, lines: ['a', 'b'] },
    game: { upscaleEnabledSeen: true, upscaleOffSeen: true, upscaleRecoverySeen: true },
    rendering: { upscale: { mode: 'Quality', active: 'Temporal reconstruction', reason: 'Not built', width: 858, height: 483, heldLastPicture: false } } };
  const check = changes => assertRecipeFrame({ ...state, game: { ...state.game, ...changes } }, { id: 'upscaling' }, true);
  check({});
  check({ upscaleRedraws: 23, firstUpscaleWait: 'Compiling' });
  assert.throws(() => assertRecipeFrame({ ...state, rendering: { upscale: { ...state.rendering.upscale, heldLastPicture: true } } }, { id: 'upscaling' }, true), /last picture/);
  assert.throws(() => check({ upscaleEnabledSeen: false }), /Quality must complete/);
  assert.throws(() => check({ upscaleOffSeen: false }), /Off must complete/);
  assert.throws(() => check({ upscaleRecoverySeen: false }), /corrected request/);
  assert.throws(() => assertRecipeFrame({ ...state, rendering: { upscale: { ...state.rendering.upscale, width: 0 } } }, { id: 'upscaling' }, false), /dimensions/);
});

// Run in the browser. The script host waits for a new animation frame and
// submitted work on each step. An Off picture can still be preparing Quality.
async function stepUpscaling(frames, game = window.game, options = {}) {
  const timeoutMs = options.timeoutMs ?? 60000;
  const now = options.now ?? (() => performance.now());
  const started = now();
  const deadline = started + timeoutMs;
  let draws = 0;
  let lastState = null;
  const timeoutError = (tick, phase) => Error(
    'WebGPU upscaling did not settle within ' + timeoutMs + 'ms (elapsed '
    + Math.round(now() - started) + 'ms, tick ' + tick + ', ' + phase + ', draws ' + draws + ') '
    + JSON.stringify(lastState ? { game: lastState.game, upscale: lastState.rendering?.upscale } : {}),
  );
  const bounded = (work, tick, phase) => {
    const remaining = deadline - now();
    if (remaining <= 0) return Promise.reject(timeoutError(tick, phase));
    let timer;
    return Promise.race([
      Promise.resolve().then(work),
      new Promise((_, reject) => {
        timer = setTimeout(() => reject(timeoutError(tick, phase)), remaining);
      }),
    ]).finally(() => clearTimeout(timer));
  };
  for (let tick = 1; tick <= frames; ++tick) {
    for (;;) {
      if (await bounded(() => { ++draws; return game.step(1 / 60, 0, 0, 0, 0, true, false); }, tick, 'step') < 0)
        throw Error(game.error || 'WebGPU draw failed');
      const state = await bounded(() => game.snapshot(), tick, 'snapshot');
      lastState = state;
      if (state?.game?.upscaleTick !== tick)
        throw Error('Unexpected upscaling tick ' + JSON.stringify(state?.game));
      if (!state.game.upscalePending) break;
      if (now() >= deadline) throw timeoutError(tick, 'pending');
    }
  }
}

test('browser preparation outlasts >1422 redraws under one shared 60s deadline and bounds failures', async () => {
  // Eventually-ready after >1422 pending redraws and >10s simulated wall time.
  let clock = 0, draws = 0, tick = 0;
  const readyGame = {
    step() { ++draws; clock += 7; return 0; },
    snapshot() {
      const pending = draws >= 2 && draws <= 1451;
      return { game: { upscaleTick: pending ? tick + 1 : ++tick, upscalePending: pending } };
    },
  };
  await stepUpscaling(60, readyGame, { now: () => clock });
  assert.equal(draws, 1510);
  assert.equal(tick, 60);
  assert(clock > 10008 && clock < 60000);

  // Genuine timeout after 60s simulated wall time with no attempt cap (>1422 redraws).
  let stuckClock = 0, stuckDraws = 0;
  await assert.rejects(
    stepUpscaling(1, {
      step() { ++stuckDraws; stuckClock += 7; return 0; },
      snapshot: () => ({
        game: { upscaleTick: 1, upscalePending: true },
        rendering: { upscale: { reason: 'Still pending' } },
      }),
    }, { now: () => stuckClock }),
    /did not settle within 60000ms.*Still pending/,
  );
  assert(stuckDraws > 1422);
  assert(stuckClock >= 60000);

  // One shared 60s budget across all scripted frames (not reset per tick).
  let sharedClock = 0, sharedDraws = 0, sharedTick = 0;
  await assert.rejects(
    stepUpscaling(60, {
      step() { ++sharedDraws; sharedClock += 500; return 0; },
      snapshot() {
        const pending = (sharedTick === 0 && sharedDraws <= 70) || sharedTick === 1;
        return {
          game: { upscaleTick: pending ? sharedTick + 1 : ++sharedTick, upscalePending: pending },
          rendering: { upscale: { reason: 'Shared budget' } },
        };
      },
    }, { now: () => sharedClock }),
    /did not settle within 60000ms.*tick 2.*Shared budget/,
  );
  assert.equal(sharedTick, 1);
  assert.equal(sharedClock, 60000);

  // Tick mismatch, failed step (with and without game.error), and hung promises.
  await assert.rejects(
    stepUpscaling(1, { step: () => 0, snapshot: () => ({ game: { upscaleTick: 2, upscalePending: false } }) }, { now: () => 0 }),
    /Unexpected upscaling tick/,
  );
  await assert.rejects(
    stepUpscaling(1, { error: 'Device lost', step: () => -1, snapshot: () => assert.fail('unexpected snapshot') }, { now: () => 0 }),
    /Device lost/,
  );
  await assert.rejects(
    stepUpscaling(1, { step: () => -1, snapshot: () => assert.fail('unexpected snapshot') }, { now: () => 0 }),
    /WebGPU draw failed/,
  );
  await assert.rejects(
    stepUpscaling(1, { step: () => new Promise(() => {}), snapshot: () => ({ game: { upscaleTick: 1, upscalePending: false } }) }, { timeoutMs: 20 }),
    /did not settle within 20ms.*tick 1, step/,
  );
  await assert.rejects(
    stepUpscaling(1, { step: () => 0, snapshot: () => new Promise(() => {}) }, { timeoutMs: 20 }),
    /did not settle within 20ms.*tick 1, snapshot/,
  );
});

export async function playWebRecipes(project, allRecipes = loadRecipes()) {
  const { module, executable } = findBrowser(project, root);
  const server = await serveFolder(join(project, 'out/web/player'), 'recipes', 0);
  let browser;
  try {
    browser = await module.chromium.launch({
      args: launchArgs(false), headless: true,
      ...(process.env.RAYSYNAPSE_CHROMIUM_EXECUTABLE || process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH
        ? { executablePath: executable } : { channel: 'chromium' }),
    });
    for (const [index, recipe] of allRecipes.entries()) {
      const page = await browser.newPage({ viewport: { width: 1280, height: 720 }, deviceScaleFactor: 1 });
      const errors = [];
      page.on('console', message => { if (message.type() === 'error') errors.push(message.text()); });
      page.on('pageerror', error => errors.push(error.message));
      const frames = recipe.id === 'loading-state' ? 240 : recipe.id === 'upscaling' ? 60 : 10;
      const scripted = recipe.id === 'upscaling';
      const query = new URLSearchParams({ quality: 'high', recipe: recipe.id, ...(scripted ? { script: '1' } : { smoke: String(frames) }) });
      await page.goto('http://127.0.0.1:' + server.address().port + '/recipes/?' + query);
      const ready = scripted ? 'script' : 'done';
      await page.waitForFunction(wanted => ['failed', wanted].includes(window.game?.state), ready, { timeout: 60000 });
      const info = await page.evaluate(() => [window.game.state, window.game.error, window.game.adapter, window.game.support]);
      assert.equal(info[0], ready, recipe.id + ': ' + (info[1] || errors.join('\n')));
      assert.equal(detectSoftwareAdapter({ adapter: info[2], support: info[3] }), false, 'Hardware WebGPU is required for ' + recipe.id);
      if (scripted) await page.evaluate(stepUpscaling, frames);
      const state = await page.evaluate(() => window.game.snapshot());
      if (scripted) console.log('WebGPU upscaling', JSON.stringify({ game: state.game, upscale: state.rendering.upscale }));
      assert.equal(state.game.recipe, recipe.id);
      assertRecipeFrame(state, recipe, false);
      assert.deepEqual(errors, [], recipe.id);
      console.log('WebGPU', JSON.stringify(info[2]), recipe.id, frames, 'frames');
      await page.close();
      if (index + 1 === Math.ceil(allRecipes.length / 2)) console.log(playerReady);
    }
  } finally {
    if (browser) await browser.close();
    server.close();
  }
}

test('all recipes run on hardware Chromium with the same HUD, problem and state checks', async (t) => {
  const project = join(temporary(t, 'recipes-all-web-'), 'game');
  createProject(project, { renderer: { repository: 'https://github.com/example/r.git', revision: 'a'.repeat(40) }, local: root });
  const doc = await runDoctor(project, { root, pinned: false });
  const decision = hardwareSkipDecision(doc, 'web');
  if (decision.action === 'fail') assert.fail(decision.reason);
  if (decision.action === 'skip') return t.skip(decision.reason);
  writeRecipeGame(project);
  const run = spawnSync(process.execPath, [join(project, 'dev.mjs'), 'check', '--web', '--frames', '10', '--json'],
    { cwd: project, encoding: 'utf8', windowsHide: true });
  assert.equal(run.status, 0, run.stdout + '\n' + run.stderr);
  await playWebRecipes(project);
});

test('all recipes run on Windows RTX 4090 via ./dev check --json keeping host HUD, problem channel and state snapshot, with negative controls (I4, M9, m-h, m-i)', async (t) => {
  if (process.platform !== 'win32') {
    t.skip('Windows hardware recipe check runs on win32');
    return;
  }
  const work = temporary(t, 'recipes-all-hw-');
  const project = join(work, 'game');
  createProject(project, { renderer: { repository: 'https://github.com/example/r.git', revision: 'a'.repeat(40) }, local: root });
  const doc = await runDoctor(project, { root, pinned: false });
  const winDecision = hardwareSkipDecision(doc, 'windows');
  if (winDecision.action === 'fail') assert.fail(winDecision.reason);
  if (winDecision.action === 'skip') {
    t.skip(winDecision.reason);
    return;
  }
  writeRecipeGame(project);
  playWindowsRecipes(project);
});

export function playWindowsRecipes(project, allRecipes = loadRecipes()) {
  const recipes = new Map(allRecipes.map((r) => [r.id, r]));
  const runMode = (recipeId, expectOk = true, frames = 10) => {
    const r = spawnSync(process.execPath, [join(project, 'dev.mjs'), 'check', '--windows', '--frames', String(frames), '--json'], {
      cwd: project,
      env: { ...process.env, RS_RECIPE: recipeId },
      encoding: 'utf8',
      windowsHide: true,
    });
    const out = JSON.parse(r.stdout);
    if (expectOk) {
      assert.equal(r.status, 0, `${recipeId} check failed:\n${r.stdout}\n${r.stderr}`);
      assert.equal(out.ok, true, `${recipeId}: ${r.stdout}`);
      return JSON.parse(readFileSync(out.players.windows.state, 'utf8'));
    }
    return { status: r.status, out };
  };

  // Check every recipe with the same state assertions used by Chromium.
  const tested = new Set();
  for (const r of allRecipes) {
    const state = runMode(r.id, true, r.id === 'loading-state' ? 240 : r.id === 'upscaling' ? 60 : 10);
    assertRecipeFrame(state, r, true);
    if (r.id === 'upscaling') console.log('Windows upscaling', JSON.stringify({ game: state.game, upscale: state.rendering.upscale }));
    tested.add(r.id);
    if (tested.size === Math.ceil(allRecipes.length / 2)) console.log(playerReady);
  }
  assert.equal(tested.size, allRecipes.length, 'Every recipe in docs/recipes/ must be exercised on hardware');

  // Compare the documented state with a live starter capture, including nested fields.
  const agentsStateDoc = stateExample(readFileSync(join(root, 'docs/agent-json.md'), 'utf8'));
  const realPickupState = runMode('pickup', true);
  assert.deepEqual(diffStateKeys(agentsStateDoc, realPickupState), [], 'docs/agent-json.md state keys must match the Windows player at every nesting depth');
  // Negative control: dropping a nested key (rendering.fog) from the example must fail.
  const staleExample = structuredClone(agentsStateDoc);
  delete staleExample.rendering.fog;
  assert(diffStateKeys(staleExample, realPickupState).some((d) => d.includes('$.rendering')), 'G3-m4 negative control failed to catch missing rendering.fog');
  // Also prove spawned pickup copies report model name ("robot.pack") in real objects[], matching AGENTS.md
  assert(realPickupState.objects.filter((o) => o.name === 'robot.pack').length === 3, `Expected 3 spawned robot.pack copies: ${JSON.stringify(realPickupState.objects)}`);

  // Run pickup.md's exact documented ./dev shot script live on Windows and verify shots[*].game in stdout.
  const pickupScriptMatch = /--input\s+'([^']+)'/.exec(recipes.get('pickup').raw);
  assert(pickupScriptMatch, 'pickup.md must include a --input shot script');
  const shotRun = spawnSync(process.execPath, [join(project, 'dev.mjs'), 'shot', '--windows', '--input', pickupScriptMatch[1], '--json'], {
    cwd: project,
    env: { ...process.env, RS_RECIPE: 'pickup' },
    encoding: 'utf8',
    windowsHide: true,
  });
  assert.equal(shotRun.status, 0, `pickup shot failed:\n${shotRun.stdout}\n${shotRun.stderr}`);
  const shotOut = JSON.parse(shotRun.stdout);
  assert.equal(shotOut.ok, true);
  assert.deepEqual(shotOut.shots.map((s) => [s.name, s.game.score, s.game.remaining, s.game.allCollected]), [
    ['start', 0, 3, false],
    ['got1', 1, 2, false],
    ['got2', 2, 1, false],
    ['all', 3, 0, true],
  ]);

  // Negative control 1: pre-fix picture-on-screen without sync before setHud must fail with RS-RUN-EXCEPTION
  // naming the unsynced texture index and the Stage::sync fix (never blaming texture format).
  const negPic = runMode('neg-picture-no-sync', false);
  assert.equal(negPic.status, 1, 'Crashing picture-on-screen without sync must exit 1');
  assert.equal(negPic.out.ok, false);
  assert.equal(negPic.out.problems[0].code, 'RS-RUN-EXCEPTION');
  assert(negPic.out.problems[0].message.includes('HUD sprite references texture'), negPic.out.problems[0].message);
  assert(negPic.out.problems[0].message.includes('Stage::sync before setHud'), negPic.out.problems[0].message);
  assert(!negPic.out.problems[0].message.includes('8-bit UNORM'), negPic.out.problems[0].message);

  // Negative control 2: old text-and-counter replacing pipeline->setHud(...) must fail integrity check.
  const sOldHud = runMode('neg-old-hud', true);
  assert.throws(
    () => assertRecipeStateIntegrity(sOldHud, 'old broken text-and-counter'),
    /host::Overlay must stay active/,
    'Old text-and-counter recipe that wipes host::Overlay MUST fail integrity assertion',
  );
}

export function writeLoadingMainCpp(projectDir, baseMainText, placement = 'before-sync') {
  let mainText = baseMainText;
  mainText = mainText.replace(
    '#include <algorithm>\n#include <cmath>',
    `#include "r_loading_state.hpp"\n#include <algorithm>\n#include <cmath>\n#include <fstream>\n${LARGE_ZONE_PACK_CPP}`,
  );
  mainText = mainText.replace(
    '    std::unique_ptr<gpu::Pipeline> pipeline;',
    `    std::unique_ptr<gpu::Pipeline> pipeline;
    LevelLoader loader;
    text::Fonts loadFonts;
    text::Fonts::Id loadFont;
    gpu::Hud loadHud;
    bool loadStarted = false;
    int loadingFrames = 0, levelFrames = 0;
    std::filesystem::path zonePackPath;`,
  );
  // The constructor may hold more lines after raster::select (the level's spawn point), so match up to it.
  const constructorMarker = '          hud(content), sounds(content / "sounds", {.volume = host::quiet ? 0.f : 1.f}),\n          pipeline(std::make_unique<gpu::Pipeline>(world->stage.scene(), config, quality())) {\n        raster::select(*pipeline);\n';
  assert(mainText.includes(constructorMarker), 'Expected the MyGame constructor in template main.cpp');
  mainText = mainText.replace(
    constructorMarker,
    `          hud(content), sounds(content / "sounds", {.volume = 0}),
          pipeline(std::make_unique<gpu::Pipeline>(world->stage.scene(), config, quality())),
          loadFont(loadFonts.add(host::readFile(content / "fonts/NotoSans.ttf"))) {
        raster::select(*pipeline);
        zonePackPath = content / "models/slow_zone.pack";
        writeLargeZonePack(zonePackPath);
`,
  );
  mainText = mainText.replace('    void state(host::StateWriter& out) const override { out.json("sound", sounds.json()); }\n', '');
  const inspectMarker = '    void choose() override { controls.choose(*pipeline, problem); }';
  assert(mainText.includes(inspectMarker), 'Expected choose() in template main.cpp');
  mainText = mainText.replace(
    inspectMarker,
    `${inspectMarker}
    void state(host::StateWriter& out) const override {
        out.integer("loadingFrames", loadingFrames);
        out.integer("levelFrames", levelFrames);
    }`,
  );
  const busySnippet = `        if (!loadStarted) {
            loadStarted = true;
            loader.start(zonePackPath);
        }
        if (loader.busy(*pipeline, world->stage, loadHud, loadFonts, loadFont, problem)) {
            ++loadingFrames;
            return;
        }
        ++levelFrames;`;
  if (placement === 'before-sync') {
    const marker = '        pipeline->resize(width, height);\n        (void)world->stage.sync(*pipeline);';
    assert(mainText.includes(marker), 'Expected resize + stage.sync lines in template main.cpp');
    mainText = mainText.replace(marker, `        pipeline->resize(width, height);\n${busySnippet}\n        (void)world->stage.sync(*pipeline);`);
  } else if (placement === 'after-sync') {
    const marker = '        pipeline->setHud(hud.draw(';
    assert(mainText.includes(marker), 'Expected pipeline->setHud line in template main.cpp');
    mainText = mainText.replace(marker, `${busySnippet}\n${marker}`);
  } else {
    throw new Error(`Unknown loading-state placement: ${placement}`);
  }
  writeFileSync(join(projectDir, 'main.cpp'), mainText, 'utf8');
}

export function buildLoadingStateProject(projectDir, rendererRoot = root, placement = 'before-sync') {
  createProject(projectDir, {
    renderer: { repository: 'https://github.com/example/r.git', revision: 'a'.repeat(40) },
    local: rendererRoot,
  });
  const loadingRecipe = loadRecipes().find((r) => r.id === 'loading-state');
  const cppCode = loadingRecipe.blocks.find((b) => b.lang === 'cpp' || b.lang === 'c++').code;
  writeFileSync(join(projectDir, 'r_loading_state.hpp'), '#pragma once\n' + cppCode, 'utf8');

  const cmakePath = join(projectDir, 'CMakeLists.txt');
  const cmakeText = readFileSync(cmakePath, 'utf8').replace(
    'target_link_libraries(game PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::sound RaySynapse::input RaySynapse::save)',
    'target_link_libraries(game PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::sound RaySynapse::input RaySynapse::save RaySynapse::assets-stream)',
  );
  writeFileSync(cmakePath, cmakeText, 'utf8');

  const baseMainText = readFileSync(join(projectDir, 'main.cpp'), 'utf8');
  writeLoadingMainCpp(projectDir, baseMainText, placement);
  return baseMainText;
}

test('G3-I1/G3f-I1: loading-state works before AND after stage.sync while pack is loading at frame 0 on Windows and Chromium WebGPU', async (t) => {
  const work = temporary(t, 'recipes-loading-both-');
  const project = join(work, 'game');
  const baseMainText = buildLoadingStateProject(project, root, 'before-sync');

  const doc = await runDoctor(project, { root, pinned: false });
  const winDec = process.platform === 'win32'
    ? hardwareSkipDecision(doc, 'windows')
    : { action: 'skip', reason: 'Windows player runs on win32' };
  const webDec = hardwareSkipDecision(doc, 'web');
  if (winDec.action === 'fail') assert.fail(winDec.reason);
  if (webDec.action === 'fail') assert.fail(webDec.reason);

  const targets = [];
  if (winDec.action === 'run') targets.push('windows');
  if (webDec.action === 'run') targets.push('web');
  if (!targets.length) {
    t.skip([winDec.reason, webDec.reason].filter(Boolean).join('; '));
    return;
  }

  for (const placement of ['before-sync', 'after-sync']) {
    writeLoadingMainCpp(project, baseMainText, placement);
    for (const target of targets) {
      // Headless Windows runs HUD-only frames at ~0.3 ms/frame (~40 frames while 16 MiB decodes on worker);
      // WebGPU runs cooperative 4 MiB chunks via rAF (>= 5 loading frames including the spawn frame).
      const checkFrames = target === 'windows' ? 240 : 20;
      const waitFrames = target === 'windows' ? 200 : 15;
      const shotScript = JSON.stringify([
        { shot: 'loading' },
        { wait: true, frames: waitFrames },
        { shot: 'ready' },
      ]);
      const label = `loading-state (${placement}, ${target})`;
      const checkRun = spawnSync(process.execPath, [join(project, 'dev.mjs'), 'check', `--${target}`, '--frames', String(checkFrames), '--json'], {
        cwd: project,
        encoding: 'utf8',
        windowsHide: true,
      });
      assert.equal(checkRun.status, 0, `${label} check failed:\n${checkRun.stdout}\n${checkRun.stderr}`);
      const checkOut = JSON.parse(checkRun.stdout);
      assert.equal(checkOut.ok, true, `${label} check not ok: ${checkRun.stdout}`);
      const checkState = JSON.parse(readFileSync(checkOut.players[target].state, 'utf8'));
      assertRecipeStateIntegrity(checkState, label);
      assert(checkState.game.loadingFrames >= 1, `${label}: expected >= 1 loading frame, got ${checkState.game.loadingFrames}`);
      if (target === 'web') {
        assert(checkState.game.loadingFrames >= 5, `${label}: 16 MiB pack + spawn frame must take >= 5 loading frames, got ${checkState.game.loadingFrames}`);
      }
      assert(checkState.game.levelFrames >= 1, `${label}: expected >= 1 level frame after load, got ${checkState.game.levelFrames}`);
      assert(checkState.objects.some((o) => o.model === 'zone'), `${label}: loaded "zone" model missing from objects`);

      const shotOutDir = join(work, `shots-${placement}-${target}`);
      const shotRun = spawnSync(process.execPath, [
        join(project, 'dev.mjs'), 'shot', `--${target}`, '--input', shotScript, '--out', shotOutDir, '--json',
      ], {
        cwd: project,
        encoding: 'utf8',
        windowsHide: true,
      });
      assert.equal(shotRun.status, 0, `${label} shot failed:\n${shotRun.stdout}\n${shotRun.stderr}`);
      const shotOut = JSON.parse(shotRun.stdout);
      assert.equal(shotOut.ok, true, `${label} shot not ok: ${shotRun.stdout}`);
      const [loadingShot, readyShot] = shotOut.shots;
      assert.equal(loadingShot.name, 'loading');
      assert.equal(loadingShot.game.loadingFrames, 1, `${label}: frame 1 must be loading (got ${JSON.stringify(loadingShot.game)})`);
      assert.equal(loadingShot.game.levelFrames, 0, `${label}: frame 1 must not draw the level yet`);
      assert.equal(readyShot.name, 'ready');
      assert(readyShot.game.loadingFrames >= 1 && readyShot.game.levelFrames >= 1, `${label}: ready shot must transition from loading to level (${JSON.stringify(readyShot.game)})`);
      const readyState = JSON.parse(readFileSync(readyShot.state, 'utf8'));
      assert(readyState.objects.some((o) => o.model === 'zone'), `${label}: ready shot missing loaded "zone" object`);
      const diff = comparePngFiles(loadingShot.screenshot, readyShot.screenshot, { threshold: 2, maxPercent: 0 });
      assert(diff.differingPixels > 1000, `${label}: loading and ready PNGs should visually differ, got ${diff.differingPixels} differing pixels`);
    }
  }
});
