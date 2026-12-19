// Validate docs/recipes/ budgets, structure, game.json blocks, and compile every C++ and Slang
// recipe against engine/ + examples/starter/template/ on both Windows (MSVC) and Emscripten (WebGPU).
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';

import { readGame } from './import.mjs';
import { createProject } from './create.mjs';
import { activate, findEmscripten, findSlang, findVisualStudio, which } from '../../tools/toolchain.mjs';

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
  const enginePath = join(root, 'engine').replaceAll('\\', '/');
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
      '#include <engine/stage/stage.hpp>\nvoid broken(engine::stage::Stage& s) { s.nonExistentRecipeMethod(); }\n',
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
    .map((s) => `engine_stage_material(recipe_shaders NAME ${s.name} SOURCE ${s.file})`)
    .join('\n');
  const objBlock = cppFiles.length ? `
add_library(all_recipes OBJECT ${cppFiles.join(' ')})
target_compile_features(all_recipes PRIVATE cxx_std_23)
target_include_directories(all_recipes PRIVATE "${templatePath}")
target_link_libraries(all_recipes PRIVATE engine::device engine::stage engine::text engine::assets-stream)
` : '';

  const cmake = `cmake_minimum_required(VERSION 3.28)
project(RecipeCheck LANGUAGES CXX)
set(BUILD_TESTING OFF)
set(ENGINE_BUILD_DEVICE ON)
set(ENGINE_BUILD_ASSETS ON)
set(ENGINE_BUILD_ANIMATION ON)
set(ENGINE_BUILD_TEXT ON)
set(ENGINE_BUILD_MATERIALS ON)
add_subdirectory("${enginePath}" engine)
${objBlock}
add_executable(recipe_shaders stub_main.cpp)
target_compile_features(recipe_shaders PRIVATE cxx_std_23)
${stageCalls}
`;
  writeFileSync(join(projectDir, 'CMakeLists.txt'), cmake, 'utf8');
  return { cppFiles, slangShaders };
}

test('docs/recipes/ meets count (>= 24), <= 60 line budget, sections, index and game.json validation', (t) => {
  const recipes = loadRecipes();
  assert(recipes.length >= 24, `Expected >= 24 recipes (20 core + 4 merged features), got ${recipes.length}`);

  const indexMd = readFileSync(join(recipesDir, 'index.md'), 'utf8');
  let cppCount = 0;
  let jsonCount = 0;
  let slangCount = 0;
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
      }
    }
    // M3: assert per recipe that every recipe has at least one compiled C++ or Slang block.
    assert(recipeCompiled >= 1, `${r.file} has no compiled C++ or Slang block`);
  }
  assert(cppCount >= recipes.length, `Expected >= ${recipes.length} C++ recipe blocks, got ${cppCount}`);
  assert(jsonCount >= 1, 'Expected at least 1 game.json recipe block');
  assert(slangCount >= 1, 'Expected at least 1 Slang shader recipe block');

  // Negative control: invalid game.json key must be rejected by readGame().
  writeFileSync(join(jsonCheckDir, 'game.json'), JSON.stringify({ player: { model: 'robot.glb' }, notAValidKey: 1 }), 'utf8');
  assert.throws(() => readGame(jsonCheckDir));
});

test('all 24 recipes compile as separate TUs on Windows (MSVC) + Slang with negative controls', async (t) => {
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
  const cfg = spawnSync(cmake, cfgArgs, { env, encoding: 'utf8', windowsHide: true });
  assert.equal(cfg.status, 0, `Windows CMake configure failed:\n${cfg.stdout}\n${cfg.stderr}`);

  const build = spawnSync(cmake, ['--build', buildDir, '--target', 'all_recipes', '--parallel'], {
    env, encoding: 'utf8', windowsHide: true,
  });
  assert.equal(build.status, 0, `Windows recipe C++ compilation failed:\n${build.stdout}\n${build.stderr}`);

  if (slang && slangShaders.length) {
    const sh = spawnSync(cmake, ['--build', buildDir, '--target', 'recipe_shaders', '--parallel'], {
      env, encoding: 'utf8', windowsHide: true,
    });
    assert.equal(sh.status, 0, `Windows Slang recipe compilation failed:\n${sh.stdout}\n${sh.stderr}`);
  }

  // Negative control: broken C++ snippet MUST fail compilation under the exact same build.
  const negDir = join(work, 'neg-cpp');
  const negBuild = join(work, 'neg-cpp-build');
  writeRecipeProject(negDir, [], { brokenCpp: true });
  const negCfg = spawnSync(cmake, [
    '-S', negDir, '-B', negBuild, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
    ...(glm ? [`-DFETCHCONTENT_SOURCE_DIR_GLM=${glm.replaceAll('\\', '/')}`] : []),
    ...(slang ? [`-DSLANG_COMPILER=${slang.replaceAll('\\', '/')}`] : []),
  ], { env, encoding: 'utf8', windowsHide: true });
  assert.equal(negCfg.status, 0, negCfg.stderr);
  const negCompile = spawnSync(cmake, ['--build', negBuild, '--target', 'all_recipes'], {
    env, encoding: 'utf8', windowsHide: true,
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
    ], { env, encoding: 'utf8', windowsHide: true });
    assert.equal(nsCfg.status, 0, nsCfg.stderr);
    const nsBuild = spawnSync(cmake, ['--build', negSlangBuild, '--target', 'recipe_shaders'], {
      env, encoding: 'utf8', windowsHide: true,
    });
    assert.notEqual(nsBuild.status, 0, 'Negative control broken Slang recipe unexpectedly compiled!');
  }
});

test('all 24 recipes compile as separate TUs on Emscripten (WebGPU) + Slang with negative control', async (t) => {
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
  const cfg = spawnSync(cmake, cfgArgs, { env, encoding: 'utf8', windowsHide: true });
  assert.equal(cfg.status, 0, `Emscripten CMake configure failed:\n${cfg.stdout}\n${cfg.stderr}`);

  const build = spawnSync(cmake, ['--build', buildDir, '--target', 'all_recipes', '--parallel'], {
    env, encoding: 'utf8', windowsHide: true,
  });
  assert.equal(build.status, 0, `Emscripten recipe C++ compilation failed:\n${build.stdout}\n${build.stderr}`);

  if (slang && slangShaders.length) {
    const sh = spawnSync(cmake, ['--build', buildDir, '--target', 'recipe_shaders', '--parallel'], {
      env, encoding: 'utf8', windowsHide: true,
    });
    assert.equal(sh.status, 0, `Emscripten Slang WGSL recipe compilation failed:\n${sh.stdout}\n${sh.stderr}`);
  }

  // Negative control: broken C++ snippet MUST fail under Emscripten too.
  const negDir = join(work, 'neg-cpp');
  const negBuild = join(work, 'neg-cpp-build');
  writeRecipeProject(negDir, [], { brokenCpp: true });
  const negCfg = spawnSync(cmake, [
    '-S', negDir, '-B', negBuild, '-G', 'Ninja',
    `-DCMAKE_TOOLCHAIN_FILE=${toolchain}`,
    '-DCMAKE_BUILD_TYPE=Release',
    ...(glm ? [`-DFETCHCONTENT_SOURCE_DIR_GLM=${glm.replaceAll('\\', '/')}`] : []),
    ...(slang ? [`-DSLANG_COMPILER=${slang.replaceAll('\\', '/')}`] : []),
  ], { env, encoding: 'utf8', windowsHide: true });
  assert.equal(negCfg.status, 0, negCfg.stderr);
  const negCompile = spawnSync(cmake, ['--build', negBuild, '--target', 'all_recipes'], {
    env, encoding: 'utf8', windowsHide: true,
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

test('applying recipes to a starter game keeps host HUD, problem channel, state snapshot and local light count (I4, M9)', async (t) => {
  if (process.platform !== 'win32') {
    t.skip('Windows hardware recipe check runs on win32');
    return;
  }
  const studio = findVisualStudio(process.env);
  if (!studio) {
    t.skip('Visual Studio not found');
    return;
  }
  const recipes = new Map(loadRecipes().map((r) => [r.id, r]));
  const cppOf = (id) => recipes.get(id).blocks.find((b) => b.lang === 'cpp' || b.lang === 'c++').code;

  const work = temporary(t, 'recipes-int-');
  const project = join(work, 'game');
  createProject(project, { renderer: { repository: 'https://github.com/example/r.git', revision: 'a'.repeat(40) }, local: root });

  const mainPath = join(project, 'main.cpp');
  const origMain = readFileSync(mainPath, 'utf8');
  const runCheck = () => {
    const r = spawnSync(process.execPath, [join(project, 'dev.mjs'), 'check', '--windows', '--frames', '10', '--json'], {
      cwd: project, encoding: 'utf8', windowsHide: true,
    });
    assert.equal(r.status, 0, `check failed:\n${r.stdout}\n${r.stderr}`);
    const out = JSON.parse(r.stdout);
    assert.equal(out.ok, true, r.stdout);
    return JSON.parse(readFileSync(out.players.windows.state, 'utf8'));
  };

  // 1. text-and-counter + add-and-move-light applied as written
  writeFileSync(join(project, 'r_score.hpp'), '#pragma once\n' + cppOf('text-and-counter'));
  writeFileSync(join(project, 'r_light.hpp'), '#pragma once\n' + cppOf('add-and-move-light'));
  let main1 = origMain.replace('#include "raster.hpp"', '#include "raster.hpp"\n#include "r_score.hpp"\n#include "r_light.hpp"');
  main1 = main1.replace(
    'pipeline->setHud(hud.draw(',
    'updateLocalLights(*pipeline, position, time);\n        addScoreHud(hud, 42, position);\n        pipeline->setHud(hud.draw(',
  );
  writeFileSync(mainPath, main1);
  const s1 = runCheck();
  assertRecipeStateIntegrity(s1, 'text-and-counter + add-and-move-light');
  assert(s1.hud.lines.some((l) => l.includes('Score: 42')), `Expected Score: 42 in HUD lines: ${JSON.stringify(s1.hud.lines)}`);
  assert(s1.hud.lines.some((l) => /WASD/i.test(l)), `Expected starter help line in HUD lines: ${JSON.stringify(s1.hud.lines)}`);
  assert.equal(s1.lights.localCount, 2, 'M9: lights.localCount must report the 2 active local lights');

  // 2. second-camera-monitor applied as written preserves camera, stats, lights AND host HUD
  writeFileSync(join(project, 'r_monitor.hpp'), '#pragma once\n' + cppOf('second-camera-monitor'));
  let main2 = origMain.replace('#include "raster.hpp"', '#include "raster.hpp"\n#include "r_monitor.hpp"');
  main2 = main2.replace(
    /pipeline->setHud\(hud\.draw\([\s\S]*?observed\.draw\([^;]+;/,
    `(void)world->stage.sync(*pipeline);
        setupDualTargets(*pipeline, width, height);
        drawDualView(*pipeline, *world, observed, hud, shot, camera(384.f / 216.f), light, effects, width, height,
                     time, motionFilter, animation, problem, output.status(*pipeline, raster::level().autoExposure),
                     raster::cascades() ? raster::level().cascades : 0);`,
  );
  writeFileSync(mainPath, main2);
  const s2 = runCheck();
  assertRecipeStateIntegrity(s2, 'second-camera-monitor');

  // 3. Negative control (I4): the OLD text-and-counter recipe that replaced pipeline->setHud(...) MUST fail!
  writeFileSync(join(project, 'r_old_score.hpp'), `#pragma once
#include "host/world.hpp"
#include <engine/text/hud.hpp>
#include <string>
struct OldScoreHud {
    engine::text::Fonts fonts;
    engine::text::Fonts::Id font;
    engine::gpu::Hud hud;
    explicit OldScoreHud(const std::filesystem::path& c) : font(fonts.add(host::readFile(c / "fonts/NotoSans.ttf"))) {}
    void drawScore(engine::gpu::Pipeline& p, int score, unsigned w, unsigned h) {
        (void)fonts.beginFrame(); hud.clear();
        const engine::text::Style style{.size = 28.f * float(h) / 720.f, .width = float(w) - 64.f};
        engine::text::draw(hud, fonts, font, "Score: " + std::to_string(score), {30.f, 22.f}, style, {1, 1, 1, 1});
        p.setHud(hud);
    }
};
`);
  let mainNeg = origMain.replace('#include "raster.hpp"', '#include "raster.hpp"\n#include "r_old_score.hpp"');
  mainNeg = mainNeg.replace(
    /pipeline->setHud\(hud\.draw\([\s\S]*?\)\);/,
    'static OldScoreHud oldHud(content); oldHud.drawScore(*pipeline, 42, width, height);',
  );
  writeFileSync(mainPath, mainNeg);
  const sNeg = runCheck();
  assert.throws(
    () => assertRecipeStateIntegrity(sNeg, 'old broken text-and-counter'),
    /host::Overlay must stay active/,
    'Old text-and-counter recipe that wipes host::Overlay MUST fail integrity assertion',
  );
});
