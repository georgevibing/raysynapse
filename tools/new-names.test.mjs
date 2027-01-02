import { test } from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { cpSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { convert } from './new-names.mjs';

const root = resolve(import.meta.dirname, '..');
function game(t, files) {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-names-'));
  t.after(() => rmSync(folder, { recursive: true, force: true }));
  for (const [name, text] of Object.entries(files)) { mkdirSync(dirname(join(folder, name)), { recursive: true }); writeFileSync(join(folder, name), text); }
  return { folder, read: (name) => readFileSync(join(folder, name), 'utf8') };
}

test('a game gets the new names and keeps its other words', (t) => {
  const { folder, read } = game(t, {
    'main.cpp': '#include <engine/device/pipeline.hpp>\n#include "engine/stage/stage.hpp"\nusing namespace engine;\nnamespace cam = engine::camera;\nengine::gpu::Pipeline* p;\n#if ENGINE_VULKAN\n#endif\n// The engine of the car.\nauto hum = sounds.play("engine");\n',
    'CMakeLists.txt': 'set(ENGINE_BUILD_DEVICE ON)\nadd_subdirectory("${RAYSYNAPSE_ROOT}/engine" engine)\nadd_subdirectory(third_party/raysynapse/engine renderer)\ntarget_link_libraries(game PRIVATE engine::device engine::assets-stream)\nengine_stage_pipeline(game)\nadd_dependencies(game engine-forward-shaders)\n',
    'hud.hpp': 'inline void draw() {\n    using namespace engine;\n}\n',
    'shaders.cmake': 'set(library "${RAYSYNAPSE_ROOT}/engine")\nfile(GLOB tools "${RAYSYNAPSE_ROOT}/engine/animation/model*.mjs" "${RAYSYNAPSE_ROOT}/engine/assets/*.mjs")\n',
    'build.sh': 'cmake -S . -B out -DENGINE_VULKAN=ON\nnode renderer/engine/assets/compile.mjs a.glb a.pack\n',
    'level.mjs': "write('\\nengine_stage_fog(game)\\nengine::stage::Stage stage;\\n');\n",
    'material.json': '{"format": "engine.materials.v2"}\n',
  });
  const nothing = { both: [], unknown: [], version: [], folder: [] };
  const { changed, ...rest } = convert(folder);
  assert.deepEqual([changed.sort(), rest], [['CMakeLists.txt', 'build.sh', 'hud.hpp', 'level.mjs', 'main.cpp', 'shaders.cmake'], { look: nothing, unread: [], copies: [], own: false }]);
  assert.equal(read('level.mjs'), "write('\\nraysynapse_stage_fog(game)\\nraysynapse::stage::Stage stage;\\n');\n");
  assert.equal(read('hud.hpp'), 'inline void draw() {\n    using namespace raysynapse;\n}\n');
  assert.equal(read('shaders.cmake'), 'set(library "${RAYSYNAPSE_ROOT}/raysynapse")\nfile(GLOB tools "${RAYSYNAPSE_ROOT}/raysynapse/animation/model*.mjs" "${RAYSYNAPSE_ROOT}/raysynapse/assets/*.mjs")\n');
  assert.equal(read('main.cpp'), '#include <raysynapse/device/pipeline.hpp>\n#include "raysynapse/stage/stage.hpp"\nusing namespace raysynapse;\nnamespace cam = raysynapse::camera;\nraysynapse::gpu::Pipeline* p;\n#if RAYSYNAPSE_VULKAN\n#endif\n// The engine of the car.\nauto hum = sounds.play("engine");\n');
  assert.equal(read('CMakeLists.txt'), 'set(RAYSYNAPSE_BUILD_DEVICE ON)\nadd_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" raysynapse)\nadd_subdirectory(third_party/raysynapse/raysynapse renderer)\ntarget_link_libraries(game PRIVATE RaySynapse::device RaySynapse::assets-stream)\nraysynapse_stage_pipeline(game)\nadd_dependencies(game raysynapse-forward-shaders)\n');
  assert.equal(read('build.sh'), 'cmake -S . -B out -DRAYSYNAPSE_VULKAN=ON\nnode renderer/raysynapse/assets/compile.mjs a.glb a.pack\n');
  assert.equal(read('material.json'), '{"format": "engine.materials.v2"}\n');
  assert.deepEqual(convert(folder), { changed: [], look: nothing, unread: [], copies: [], own: false }, 'A second run changes nothing');
});

test('an engine of the game itself stays', (t) => {
  const { folder, read } = game(t, {
    'engine/CMakeLists.txt': 'add_library(engine-core core.cpp)\n',
    'engine/core.hpp': 'namespace engine {\nvoid tick();\n}\n',
    'main.cpp': '#include "engine/core.hpp"\n#include <engine/render/scene.hpp>\nusing namespace engine;\nint main() { engine::tick(); engine::render::Scene scene; }\n',
    'CMakeLists.txt': 'add_subdirectory(engine)\ntarget_link_libraries(game PRIVATE engine-core engine::render)\ntarget_compile_definitions(game PRIVATE ENGINE_MINE=1)\n',
  });
  const { own, look } = convert(folder);
  assert.ok(own);
  assert.equal(read('main.cpp'), '#include "engine/core.hpp"\n#include <raysynapse/render/scene.hpp>\nusing namespace engine;\nint main() { engine::tick(); raysynapse::render::Scene scene; }\n');
  assert.equal(read('CMakeLists.txt'), 'add_subdirectory(engine)\ntarget_link_libraries(game PRIVATE engine-core RaySynapse::render)\ntarget_compile_definitions(game PRIVATE ENGINE_MINE=1)\n');
  assert.deepEqual([look.both, look.unknown], [['main.cpp:3: using namespace engine;'], []]);
});

test('an engine with the names of the library stays too', (t) => {
  const { folder, read } = game(t, {
    'engine/CMakeLists.txt': 'add_library(engine-render render/scene.cpp)\nadd_library(engine::render ALIAS engine-render)\n',
    'engine/render/scene.hpp': 'namespace engine {\nnamespace render { struct Scene {}; }\nnamespace input { void poll(); }\n}\n',
    'engine/render/scene.cpp': '#include "engine/render/scene.hpp"\n',
    'main.cpp': '#include "engine/render/scene.hpp"\n#include <engine/device/pipeline.hpp>\nengine::render::Scene scene;\nengine::gpu::Pipeline* pipeline;\nvoid step() { engine::input::poll(); }\n',
    'CMakeLists.txt': 'add_subdirectory(engine)\ntarget_link_libraries(game PRIVATE engine-render engine::render engine::device)\n',
    'pack.sh': 'node "${RAYSYNAPSE_ROOT}/engine/render/scene.hpp"\n',
  });
  const { changed, look, own } = convert(folder);
  assert.deepEqual([changed.sort(), own], [['CMakeLists.txt', 'main.cpp', 'pack.sh'], true]);
  assert.equal(read('main.cpp'), '#include "engine/render/scene.hpp"\n#include <raysynapse/device/pipeline.hpp>\nengine::render::Scene scene;\nraysynapse::gpu::Pipeline* pipeline;\nvoid step() { engine::input::poll(); }\n');
  assert.equal(read('CMakeLists.txt'), 'add_subdirectory(engine)\ntarget_link_libraries(game PRIVATE engine-render engine::render RaySynapse::device)\n');
  assert.equal(read('pack.sh'), 'node "${RAYSYNAPSE_ROOT}/raysynapse/render/scene.hpp"\n');
  for (const line of ['main.cpp:1:', 'main.cpp:3:', 'main.cpp:5:', 'CMakeLists.txt:2:']) assert.ok(look.both.some((entry) => entry.startsWith(line)), line);
  assert.deepEqual(look.unknown, []);
});

test('what the tool cannot do is printed', (t) => {
  const latin = Buffer.from('// M\xfcller, 20\xb0\n#include <engine/stage/stage.hpp>\n', 'latin1');
  const { folder, read } = game(t, {
    'old.cpp': latin,
    'build/tool.cpp': '#include <engine/stage/stage.hpp>\n',
    'libs/engine/cmake/RaySynapseConfig.cmake.in': '', 'libs/engine/render/scene.hpp': 'namespace engine::render {}\n',
    'CMakeLists.txt': 'FetchContent_Declare(raysynapse\n  GIT_TAG v0.1.0-alpha.9\n  SOURCE_SUBDIR engine)\nadd_subdirectory("${engine}" engine)\nadd_subdirectory(libs/engine)\nset(ENGINE_NO_SUCH_OPTION ON)\n',
  });
  const { changed, look, unread, copies, own } = convert(folder);
  assert.deepEqual([changed, own, copies], [['CMakeLists.txt'], false, ['libs/engine/']]);
  assert.deepEqual(unread.sort(), ['build/: a build folder', 'old.cpp: not UTF-8']);
  assert.deepEqual(readFileSync(join(folder, 'old.cpp')), latin, 'Its bytes stay');
  assert.match(read('CMakeLists.txt'), /SOURCE_SUBDIR raysynapse\)[^]*\nadd_subdirectory\(libs\/raysynapse\)/);
  assert.deepEqual(look, { both: [], unknown: ['CMakeLists.txt:6: set(ENGINE_NO_SUCH_OPTION ON)'], version: ['CMakeLists.txt:2: GIT_TAG v0.1.0-alpha.9'], folder: ['CMakeLists.txt:4: add_subdirectory("${engine}" engine)'] });
  // Git knows which folders are builds.
  execFileSync('git', ['init', '-q'], { cwd: folder });
  assert.deepEqual(convert(folder, { dry: true }).changed, ['build/tool.cpp']);
});

test('the starter has only new names', (t) => {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-names-'));
  t.after(() => rmSync(folder, { recursive: true, force: true }));
  cpSync(join(root, 'examples/starter/template'), folder, { recursive: true });
  const { changed, look } = convert(folder, { dry: true });
  assert.deepEqual([changed, Object.values(look).flat()], [[], []]);
});
