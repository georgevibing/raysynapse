import assert from "node:assert/strict";
import {execFileSync} from "node:child_process";
import {existsSync, lstatSync, readFileSync, readdirSync} from "node:fs";
import {posix, resolve} from "node:path";
import {test} from "node:test";

const root = resolve(import.meta.dirname, "..");

// Include ignored local files such as *.pack and *.rig. A source archive has no index.
function engineFiles() {
  const files = new Set();
  if (existsSync(resolve(root, ".git"))) {
    const index = execFileSync("git", ["ls-files", "-z", "--", "engine/"], {cwd: root, encoding: "utf8"});
    for (const file of index.split("\0")) if (file) files.add(file);
  }
  function visit(dir) {
    for (const child of readdirSync(resolve(root, dir), {withFileTypes: true})) {
      const file = dir + "/" + child.name;
      if (child.isDirectory()) visit(file);
      else files.add(file);
    }
  }
  visit("engine");
  return [...files].sort();
}

const media = /\.(?:bin|pack|rig|mesh|model|scene|stage|glb|gltf|dae|obj|mtl|fbx|ply|stl|3ds|blend|usda?|usdc|usdz|abc|bmp|tiff?|tga|png|jpe?g|avif|gif|webp|svg|ico|exr|hdr|dds|ktx2?|basis|mp[34]|mov|webm|mkv|avi|wav|flac|ogg|opus|aac|m4a|zip|7z|tar|gz)$/i;
const diagnostic = /(?:^|\/)(?:samples?|tests?|fixtures?)\/|(?:^|[./_-])tests?\.\w+$/i;
const fixtures = new Set([
  "engine/assets/studio.mjs",
  "engine/assets/fidelity-controls.mjs",
  "engine/assets/fidelity-reference.mjs",
  "engine/animation/ribbon.mjs",
]);
const outside = /(?:^|\/)(?:examples|stages|scenes|website)\//i;
const demos = /\b(?:last[-_ ]?coal|night[-_ ]?line|the[-_ ]?visitor|quiet[-_ ]?array|model[-_ ]?viewer|demo\.(?:rig|pack|stage)|coal\.bin|studio\.pack|ribbon\.rig|brazier|moteVS|motePS|woodFire|sparksPerSecond|smokeTicks|flameGrid|integrateFire|fire-lights|pyro-render|log[AB]\d+|maxLogs)\b/i;
const recipes = /\b(?:fx\s*::\s*Log|struct\s+(?:Log|Sparks)|WOOD|logs(?=\s*\[)|(?:array\s*<\s*(?:glm::)?vec4\s*,\s*\d+\s*>\s*logs))\b/;

// Catches literal references and known leaks. New semantics need a manual review. Whoever finds a leak that passes here adds
// it below as an example that has to fail.
function violations(file, source) {
  if (media.test(file) || source.includes("\0")) return [file + " contains packaged content. Keep assets in the host."];
  if (file.endsWith(".md") || diagnostic.test(file) || fixtures.has(file)) return [];
  const problems = [];
  if (demos.test(file)) problems.push(file + " names a demo. Keep it in examples/.");
  const cmake = file.endsWith(".cmake") || file.endsWith("CMakeLists.txt");
  const code = cmake ? source.replace(/#.*/g, "") :
    source.replace(/\/\*[^]*?\*\/|\/\/[^\n]*/g, comment => comment.replace(/[^\n]/g, " "));
  function report(at, reason) {
    const line = code.slice(0, at).split("\n").length;
    problems.push(file + ":" + line + " " + reason + ". Move the recipe or dependency to its host.");
  }
  // Restrict CMake checks to library inputs. Optional test and studio targets can build fixtures.
  const refs = cmake
    ? /\b(?:add_library|add_subdirectory|target_sources|target_include_directories|target_link_libraries|include|engine_shader|configure_file)\s*\(([^)]*)\)/gi
    : /(?:#\s*include\s*<([^>]+)>|["'\x60]([^"'\x60\n]+)["'\x60])/g;
  for (const match of code.matchAll(refs)) {
    const paths = cmake ? match[1].split(/[\s"';]+/) : [match[1] ?? match[2]];
    // The headers that a test program finds first can be its own.
    if (cmake && /^target_include_directories/i.test(match[0]) && /-tests$/.test(paths[0])) continue;
    for (const path of paths) {
      const plain = path.replaceAll("\\", "/").replace(/^\$\{CMAKE_CURRENT_SOURCE_DIR\}\//, "");
      const name = posix.normalize(plain.split(/[?#]/)[0]);
      const local = posix.join(posix.dirname(file), name);
      const dir = cmake && /^add_subdirectory/i.test(match[0]);
      const target = dir ? name + "/" : name;
      // The standalone studio remains explicitly gated, even in a copied engine.
      if (dir && name === "sample" && /\bif\s*\(\s*ENGINE_BUILD_SAMPLE\s*\)\s*$/i.test(code.slice(0, match.index)))
        continue;
      if (outside.test(target) || diagnostic.test(target) || fixtures.has(local) || fixtures.has(name) ||
          (cmake && /^engine-(?:studio|animation-pack|meter|bake)(?:-|$)/.test(name)))
        report(match.index, "depends on " + name);
    }
  }
  if (!cmake) {
    for (const token of [demos, recipes]) {
      const match = token.exec(code);
      if (match) report(match.index, "contains a demo-specific token " + match[0]);
    }
  }
  return problems;
}

// Only these entry points accept a build-generated Slang include. The
// application supplies its source explicitly when staging that target.
// Reject paths, alternate names and use in any other translation unit.
function stagedInclude(file, ref) {
  const name = file.slice("engine/device/shaders/".length);
  if (!file.startsWith("engine/device/shaders/")) return false;
  if (name === "custom-resolve.slang") return ref === "resolve-user.slang";
  return ["field-step.slang", "field-graph.slang", "field-resolve.slang"].includes(name) &&
    ref === "field-user.slang";
}

test("only explicit shader staging can import application programs", () => {
  const root = "engine/device/shaders/";
  assert.ok(stagedInclude(root + "field-step.slang", "field-user.slang"));
  assert.ok(stagedInclude(root + "custom-resolve.slang", "resolve-user.slang"));
  assert.ok(!stagedInclude(root + "scene.slang", "resolve-user.slang"));
  assert.ok(!stagedInclude(root + "field-step.slang", "../field-user.slang"));
  assert.ok(!stagedInclude(root + "field-step.slang", "resolve-user.slang"));
  assert.ok(!stagedInclude("engine/test.cpp", "field-user.slang"));
});

test("engine sources have no application assets, recipes or runtime imports", () => {
  const problems = [];
  for (const file of engineFiles()) {
    const path = resolve(root, file);
    if (!lstatSync(path).isFile()) problems.push(file + " must be a regular file");
    else {
      const source = media.test(file) ? "" : readFileSync(path, "utf8");
      problems.push(...violations(file, source));
      // Consumers can copy the engine alone. Even an optional test may not
      // include a locally generated file from another checkout or tool.
      if (/\.(?:cpp|hpp|h|slang)$/.test(file)) {
        for (const [, ref] of source.matchAll(/^\s*#\s*include\s+"([^"]+)"/gm)) {
          if (stagedInclude(file, ref)) continue;
          const local = posix.join(posix.dirname(file), ref.replaceAll("\\", "/"));
          if (!local.startsWith("engine/") || !existsSync(resolve(root,local)) || !lstatSync(resolve(root,local)).isFile())
            problems.push(file + " needs a local header " + ref + ". Put generated probes outside engine/.");
        }
      }
    }
  }
  assert.equal(problems.length, 0, problems.join("\n"));
});

test("reject embedded content and reverse dependencies", () => {
  for (const [file, text] of [
    ["engine/sample/sphere.GLB", ""],
    ["engine/assets/world.pack", ""],
    ["engine/render/data.hpp", "DATA\0"],
    ["engine/render/shade.cpp", '#include "../render/card-tests.cpp"'],
    ["engine/render/draw.hpp", '#include "../../examples/city/model.hpp"'],
    ["engine/device/pose.cpp", "#include <engine/sample/lighting.hpp>"],
    ["engine/device/draw.slang", '#include "../fixtures/gizmo.slang"'],
    ["engine/assets/tool.mjs", 'import { mesh } from "./studio.mjs"'],
    ["engine/assets/tool.mjs", 'export * from "../animation/ribbon.mjs"'],
    ["engine/assets/tool.mjs", 'await import("../../stages/main.mjs")'],
    ["engine/CMakeLists.txt", "target_sources(engine-device PRIVATE\n  ../examples/city/mesh.cpp)"],
    ["engine/CMakeLists.txt", "add_subdirectory(sample)"],
    ["engine/CMakeLists.txt", "add_subdirectory(../examples)"],
    ["engine/CMakeLists.txt", "target_link_libraries(engine-runtime PRIVATE engine-studio)"],
    ["engine/CMakeLists.txt", "target_include_directories(engine-device BEFORE PRIVATE device/tests/stand-in)"],
    ["engine/device/pass.cpp", 'load("demo.stage");'],
    ["engine/render/runtime.hpp", "auto preset = fx::presets::woodFire();"],
    ["engine/render/fx.hpp", "struct Log {};"],
    ["engine/render/effect.hpp", "fx::Log source;"],
    ["engine/device/sim.hpp", "std::array<glm::vec4, 6> logs{};"],
    ["engine/device/field.slang", "float4 logs[ 6 ];"],
    ["engine/device/shaders/sim.slang", "float4 logA0, logB0;"],
    ["engine/device/pool.slang", "if (enabled(WOOD)) activate();"],
    ["engine/device/pass.cpp", 'auto program = "moteVS";'],
  ]) assert.ok(violations(file, text).length, file + " missed " + text);
});

test("allow neutral primitives, opt-in samples and isolated test inputs", () => {
  for (const [file, text] of [
    ["engine/animation/ribbon.mjs", 'const path = "ribbon.rig";'],
    ["engine/render/fx-tests.cpp", 'load("studio.pack");'],
    ["engine/sample/main.cpp", 'load("studio.pack");'],
    ["engine/assets/compile.mjs", 'console.log(await compileScene(input, output));'],
    ["engine/CMakeLists.txt", "if(ENGINE_BUILD_SAMPLE)\n  add_subdirectory(sample)\nendif()"],
    ["engine/CMakeLists.txt", "target_include_directories(engine-draws-tests BEFORE PRIVATE device/tests/stand-in)"],
    ["engine/render/fx.hpp", '#include "../render/scene.hpp"\nstruct Emitter {};'],
    ["engine/device/flow.slang", "float density = log(1.0);"],
    ["engine/editor/world.cpp", 'auto key = "scene";'],
    ["engine/assets/compile.mjs", 'const usage = "node compile.mjs source.glb scene.pack";'],
  ]) assert.deepEqual(violations(file, text), []);
});

test("the module guide lists every engine target once", () => {
  const aliases = engineFiles().filter(path => path.endsWith("/CMakeLists.txt"))
    .flatMap(file => [...readFileSync(resolve(root, file), "utf8").matchAll(/add_library\(\s*(engine::[\w-]+)\s+ALIAS\s+/gi)].map(match => match[1]));
  const guide = readFileSync(resolve(root, "engine/README.md"), "utf8");
  const documented = [...guide.matchAll(/^\| \[`(engine::[\w-]+)`\]/gm)].map(match => match[1]);
  assert.ok(aliases.includes("engine::render"));
  assert.deepEqual(documented.sort(), aliases.sort(), "Update the module table in engine/README.md");
});
